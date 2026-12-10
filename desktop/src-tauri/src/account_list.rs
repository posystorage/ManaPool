use serde_json::{json, Value};
use std::collections::HashSet;

// All consumers, including credential recovery, need one complete list.
// Assemble it locally so individual HID and LAN replies stay within 32,000 bytes.
pub fn exchange(
    request: &Value,
    mut send: impl FnMut(&Value) -> Result<Value, String>,
) -> Result<Value, String> {
    if request["op"] != "account.list" || request.as_object().map(|obj| obj.len()) != Some(1) {
        return send(request);
    }
    for attempt in 0..3 {
        let mut accounts = Vec::new();
        let mut ids = HashSet::new();
        let mut snapshot = None;
        loop {
            let offset = accounts.len();
            let mut page = json!({"op":"account.list", "offset":offset, "limit":8});
            if let Some((revision, _, _)) = snapshot {
                page["revision"] = json!(revision);
            }
            let mut reply = send(&page)?;
            if reply["ok"] != true {
                if offset > 0 && reply["error"] == "REVISION_CONFLICT" && attempt < 2 {
                    break;
                }
                return Ok(reply);
            }
            let invalid = "ACCOUNT_LIST_SCHEMA";
            let result = reply
                .get_mut("result")
                .and_then(Value::as_object_mut)
                .ok_or(invalid)?;
            if offset == 0
                && result.get("next_offset").is_none()
                && result.get("revision").is_none()
                && result.get("offset").is_none()
                && result.get("total").is_none()
                && result.get("accounts").is_some_and(Value::is_array)
            {
                // Previous firmware ignores offset/limit and returns the complete registry.
                return Ok(reply);
            }
            let revision = result
                .get("revision")
                .and_then(Value::as_u64)
                .ok_or(invalid)?;
            let total = result.get("total").and_then(Value::as_u64).ok_or(invalid)?;
            let limit = result
                .get("max_enabled")
                .and_then(Value::as_u64)
                .ok_or(invalid)?;
            let rows = result
                .get_mut("accounts")
                .and_then(Value::as_array_mut)
                .ok_or(invalid)?;
            if revision > u32::MAX.into()
                || !(1..=256).contains(&limit)
                || total > limit
                || rows.len() > 8
                || snapshot.is_some_and(|s| s != (revision, total, limit))
            {
                return Err(invalid.into());
            }
            for row in rows.drain(..) {
                let id = row["id"].as_str().ok_or(invalid)?;
                if !crate::accounts::valid_id(id) || !ids.insert(id.to_owned()) {
                    return Err(invalid.into());
                }
                accounts.push(row);
            }
            if result.get("offset").and_then(Value::as_u64) != Some(offset as u64)
                || accounts.len() as u64 > total
            {
                return Err(invalid.into());
            }
            if accounts.len() as u64 == total {
                if !result.get("next_offset").is_some_and(Value::is_null) {
                    return Err(invalid.into());
                }
                reply["result"] = json!({"accounts":accounts, "max_enabled":limit});
                return Ok(reply);
            }
            if accounts.len() == offset
                || result.get("next_offset").and_then(Value::as_u64) != Some(accounts.len() as u64)
            {
                return Err(invalid.into());
            }
            snapshot = Some((revision, total, limit));
        }
    }
    Err("REVISION_CONFLICT".into())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_all_32_long_accounts_after_concurrent_edit() {
        let rows: Vec<_> = (0..32)
            .map(|i| {
                json!({
                    "id": format!("slot{i}"), "account_name": "\\".repeat(192),
                    "remark": "\"".repeat(192), "device_display_name": "\\".repeat(192)
                })
            })
            .collect();
        assert!(serde_json::to_vec(&rows).unwrap().len() > 32000);
        let mut offsets = Vec::new();
        let mut revision = 1;
        let list = exchange(&json!({"op":"account.list"}), |q| {
            let offset = q["offset"].as_u64().unwrap() as usize;
            offsets.push(offset);
            if offset == 8 && revision == 1 {
                revision = 2;
                return Ok(json!({"ok":false,"error":"REVISION_CONFLICT"}));
            }
            if offset > 0 { assert_eq!(q["revision"], revision); }
            let end = offset + q["limit"].as_u64().unwrap() as usize;
            let next = (end < rows.len()).then_some(end);
            let reply = json!({"ok":true,"result":{"accounts":&rows[offset..end],
                "offset":offset,"revision":revision,"total":32,"max_enabled":32,"next_offset":next}});
            assert!(serde_json::to_vec(&reply).unwrap().len() < 32000);
            Ok(reply)
        }).unwrap();
        assert_eq!(offsets, [0, 8, 0, 8, 16, 24]);
        assert_eq!(list["result"]["accounts"], json!(rows));
    }

    #[test]
    fn accepts_legacy_complete_reply_and_rejects_partial_modern_reply() {
        let req = json!({"op":"account.list"});
        let old = json!({"ok":true,"result":{"max_enabled":16,"accounts":[{"id":"a"}]}});
        assert_eq!(exchange(&req, |_| Ok(old.clone())).unwrap(), old);
        let short = json!({"ok":true,"result":{"max_enabled":32,"accounts":[{"id":"a"}],
            "total":32,"offset":0,"revision":11,"next_offset":null}});
        assert_eq!(
            exchange(&req, |_| Ok(short.clone())).unwrap_err(),
            "ACCOUNT_LIST_SCHEMA"
        );
    }

    /// Used by sync.e2e.mjs to put the real pager and firmware dispatcher
    /// between the browser and an isolated host FAT fixture.
    #[test]
    #[ignore = "Requires the native firmware management fixture"]
    fn browser_sync_bridge() {
        use std::io::{self, BufRead, BufReader, Write};
        use std::process::{Command, Stdio};
        let mut child = Command::new(std::env::var_os("AQM_SYNC_FIRMWARE_HOST").unwrap())
            .arg("--sync-device")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .unwrap();
        let mut input = child.stdin.take().unwrap();
        let mut output = BufReader::new(child.stdout.take().unwrap());
        for line in io::stdin().lock().lines() {
            let request: Value = serde_json::from_str(&line.unwrap()).unwrap();
            let reply = exchange(&request, |page| {
                writeln!(input, "{page}").unwrap();
                input.flush().unwrap();
                let mut response = String::new();
                output.read_line(&mut response).unwrap();
                assert!(response.len() <= 32002);
                serde_json::from_str(&response).map_err(|err| err.to_string())
            })
            .unwrap();
            println!("AQM_REPLY {reply}");
            io::stdout().flush().unwrap();
        }
        drop(input);
        assert!(child.wait().unwrap().success());
    }
}
