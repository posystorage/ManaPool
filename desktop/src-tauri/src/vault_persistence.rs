use base64::Engine;
use serde_json::{json, Value};

pub(super) trait Store {
    fn read(&self, key: &str) -> Result<Option<String>, String>;
    fn write(&self, key: &str, value: &str) -> Result<(), String>;
    fn delete(&self, key: &str) -> Result<(), String>;
}

pub(super) struct Native;
impl Store for Native {
    fn read(&self, key: &str) -> Result<Option<String>, String> {
        match super::entry(key)?.get_password() {
            Ok(value) => Ok(Some(value)),
            Err(keyring::Error::NoEntry) => Ok(None),
            Err(_) => Err("VAULT_LOCKED".into()),
        }
    }
    fn write(&self, key: &str, value: &str) -> Result<(), String> {
        super::entry(key)?
            .set_password(value)
            .map_err(|_| "VAULT_WRITE".into())
    }
    fn delete(&self, key: &str) -> Result<(), String> {
        match super::entry(key)?.delete_credential() {
            Ok(()) | Err(keyring::Error::NoEntry) => Ok(()),
            Err(_) => Err("VAULT_DELETE".into()),
        }
    }
}

pub(super) struct NativeAtomic;
impl Store for NativeAtomic {
    fn read(&self, key: &str) -> Result<Option<String>, String> {
        match super::entry(key)?.get_secret() {
            Ok(bytes) => String::from_utf8(bytes).map(Some).map_err(|_| "VAULT_FORMAT".into()),
            Err(keyring::Error::NoEntry) => Ok(None),
            Err(_) => Err("VAULT_LOCKED".into()),
        }
    }

    fn write(&self, key: &str, value: &str) -> Result<(), String> {
        super::entry(key)?
            .set_secret(value.as_bytes())
            .map_err(|_| "VAULT_WRITE".into())
    }

    fn delete(&self, key: &str) -> Result<(), String> {
        Native.delete(key)
    }
}

pub(super) fn put_atomic(
    store: &impl Store, key: &str, value: &impl serde::Serialize,
) -> Result<(), String> {
    let encoded = serde_json::to_string(value).map_err(|_| "VAULT_FORMAT")?;
    // Windows Credential Manager allows 2,560 bytes per generic credential.
    // NativeAtomic passes UTF-8 directly to the credential store.
    if encoded.len() > 2560 {
        return Err("VAULT_LIMIT".into());
    }
    store.write(key, &encoded)?;
    if store.read(key)?.as_deref() != Some(encoded.as_str()) {
        return Err("VAULT_COMMIT_VERIFY".into());
    }
    Ok(())
}

pub(super) fn migrate_atomic<T: serde::de::DeserializeOwned + serde::Serialize>(
    legacy: &impl Store,
    current: &impl Store,
    legacy_key: &str,
    key: &str,
    migrate: impl FnOnce(Value) -> Result<T, String>,
) -> Result<Option<T>, String> {
    let record = if let Some(raw) = current.read(key)? {
        Some(serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?)
    } else if legacy.read(legacy_key)?.is_some() {
        let record = migrate(get(legacy, legacy_key)?)?;
        put_atomic(current, key, &record)?;
        Some(record)
    } else {
        None
    };
    // Publish the new record before deletion. The legacy manifest stays
    // readable until all generations have been deleted, so cleanup can resume.
    remove(legacy, legacy_key)?;
    Ok(record)
}

fn generation() -> String {
    format!("{:016x}", rand::random::<u64>())
}
fn descriptor(value: &Value) -> Option<Value> {
    if value["vault_version"] == 1 {
        Some(value.clone())
    } else if value["vault_version"] == 2 {
        value.get("current").cloned()
    } else {
        None
    }
}
fn previous(value: &Value) -> Option<Value> {
    if value["vault_version"] == 2 {
        value.get("previous").filter(|x| !x.is_null()).cloned()
    } else {
        None
    }
}
fn read_generation(s: &impl Store, id: &str, d: &Value) -> Result<Value, String> {
    let g = d["generation"]
        .as_str()
        .filter(|s| s.len() == 16 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        .ok_or("VAULT_FORMAT")?;
    let count = d["count"]
        .as_u64()
        .filter(|n| *n > 0 && *n <= 32)
        .ok_or("VAULT_FORMAT")?;
    let mut encoded = String::new();
    for i in 0..count {
        encoded.push_str(&s.read(&format!("{id}:{g}:{i}"))?.ok_or("VAULT_CHUNK")?);
    }
    let bytes = base64::engine::general_purpose::STANDARD
        .decode(encoded)
        .map_err(|_| "VAULT_FORMAT")?;
    if d["sha256"] != crate::engine::digest(&bytes) {
        return Err("VAULT_INTEGRITY".into());
    }
    serde_json::from_slice(&bytes).map_err(|_| "VAULT_FORMAT".into())
}
fn delete_generation(s: &impl Store, id: &str, d: &Value) -> Result<(), String> {
    let g = d["generation"]
        .as_str()
        .filter(|s| s.len() == 16 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        .ok_or("VAULT_FORMAT")?;
    let count = d["count"]
        .as_u64()
        .filter(|n| *n > 0 && *n <= 32)
        .ok_or("VAULT_FORMAT")?;
    for i in 0..count {
        s.delete(&format!("{id}:{g}:{i}"))?;
    }
    Ok(())
}
fn reconcile_pending(s: &impl Store, id: &str) -> Result<(), String> {
    let key = format!("{id}:pending");
    let Some(raw) = s.read(&key)? else {
        return Ok(());
    };
    let pending: Value = serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?;
    let manifest = s
        .read(id)?
        .map(|v| serde_json::from_str::<Value>(&v).map_err(|_| "VAULT_FORMAT".to_owned()))
        .transpose()?;
    let referenced = manifest.as_ref().is_some_and(|m| {
        descriptor(m).as_ref() == Some(&pending) || previous(m).as_ref() == Some(&pending)
    });
    if !referenced {
        delete_generation(s, id, &pending)?;
    }
    s.delete(&key)
}
pub(super) fn get(s: &impl Store, id: &str) -> Result<Value, String> {
    let raw = s.read(id)?.ok_or("VAULT_NOT_FOUND_OR_LOCKED")?;
    let manifest: Value = serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?;
    match manifest["vault_version"].as_u64() {
        Some(1) | Some(2) => read_generation(s, id, &descriptor(&manifest).ok_or("VAULT_FORMAT")?),
        None => Ok(manifest),
        _ => Err("VAULT_FORMAT".into()),
    }
}
pub(super) fn put(s: &impl Store, id: &str, value: &Value) -> Result<(), String> {
    put_inner(s, id, value, false)
}
fn put_inner(s: &impl Store, id: &str, value: &Value, replace_corrupt: bool) -> Result<(), String> {
    reconcile_pending(s, id)?;
    let bytes = value.to_string();
    if bytes.len() > 16384 {
        return Err("VAULT_LIMIT".into());
    }
    let old_raw = s.read(id)?;
    let old: Option<Value> = old_raw
        .as_deref()
        .map(serde_json::from_str)
        .transpose()
        .map_err(|_| "VAULT_FORMAT")?;
    // Never overwrite an unreadable generation or silently fall back to stale credentials.
    if let Some(ref m) = old {
        if !replace_corrupt {
            if let Some(d) = descriptor(m) {
                read_generation(s, id, &d)?;
            }
            if let Some(d) = m.get("retired").filter(|v| !v.is_null()) {
                delete_generation(s, id, d)?;
            }
        }
    }
    let encoded = base64::engine::general_purpose::STANDARD.encode(bytes.as_bytes());
    let g = generation();
    let chunks: Vec<_> = encoded.as_bytes().chunks(800).collect();
    let d = json!({"vault_version":1,"generation":g,"count":chunks.len(),"sha256":crate::engine::digest(bytes.as_bytes())});
    s.write(&format!("{id}:pending"), &d.to_string())?;
    for (i, chunk) in chunks.iter().enumerate() {
        let key = format!("{id}:{g}:{i}");
        let text = std::str::from_utf8(chunk).map_err(|_| "VAULT_FORMAT")?;
        s.write(&key, text)?;
        if s.read(&key)?.as_deref() != Some(text) {
            return Err("VAULT_VERIFY".into());
        }
    }
    if read_generation(s, id, &d)? != *value {
        return Err("VAULT_VERIFY".into());
    }
    let manifest = json!({"vault_version":2,"current":d,"previous":if replace_corrupt {None} else {old.as_ref().and_then(descriptor)},"retired":if replace_corrupt {None} else {old.as_ref().and_then(previous)}}).to_string();
    s.write(id, &manifest)?;
    if s.read(id)?.as_deref() != Some(manifest.as_str()) || get(s, id)? != *value {
        return Err("VAULT_COMMIT_VERIFY".into());
    }
    s.delete(&format!("{id}:pending"))?;
    Ok(())
}
pub(super) fn remove(s: &impl Store, id: &str) -> Result<(), String> {
    reconcile_pending(s, id)?;
    let Some(raw) = s.read(id)? else {
        return Ok(());
    };
    let manifest: Value = serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?;
    if let Some(d) = descriptor(&manifest) {
        delete_generation(s, id, &d)?;
    }
    if let Some(d) = previous(&manifest) {
        delete_generation(s, id, &d)?;
    }
    if let Some(d) = manifest.get("retired").filter(|v| !v.is_null()) {
        delete_generation(s, id, d)?;
    }
    s.delete(id)
}
// Recovery is deliberately explicit: a previous RT may have been rotated or revoked.
pub(super) fn inspect_previous(s: &impl Store, id: &str) -> Result<Option<Value>, String> {
    let raw = s.read(id)?.ok_or("VAULT_NOT_FOUND_OR_LOCKED")?;
    let manifest: Value = serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?;
    previous(&manifest)
        .map(|d| read_generation(s, id, &d))
        .transpose()
}
fn quarantine_index(id: &str) -> String {
    format!("quarantine:{}", &crate::engine::digest(id.as_bytes())[..32])
}
fn quarantined(s: &impl Store, id: &str) -> Result<Vec<Value>, String> {
    let key = quarantine_index(id);
    if s.read(&key)?.is_none() {
        return Ok(Vec::new());
    }
    serde_json::from_value(get(s, &key)?).map_err(|_| "VAULT_QUARANTINE_FORMAT".into())
}
pub(super) fn replace_corrupt(s: &impl Store, id: &str, value: &Value) -> Result<(), String> {
    reconcile_pending(s, id)?;
    let raw = s.read(id)?.ok_or("VAULT_NOT_FOUND_OR_LOCKED")?;
    let old: Value = serde_json::from_str(&raw).map_err(|_| "VAULT_FORMAT")?;
    let current = descriptor(&old).ok_or("VAULT_FORMAT")?;
    match read_generation(s, id, &current) {
        Err(e) if e == "VAULT_CHUNK" || e == "VAULT_INTEGRITY" => (),
        Err(e) => return Err(e),
        Ok(_) => return Err("VAULT_NOT_CORRUPT".into()),
    }
    let mut entries = quarantined(s, id)?;
    if !entries.contains(&old) {
        entries.push(old);
    }
    put(s, &quarantine_index(id), &json!(entries))?;
    archive(s, id, value)?;
    put_inner(s, id, value, true)
}
pub(super) fn remove_quarantine(s: &impl Store, id: &str) -> Result<(), String> {
    for m in quarantined(s, id)? {
        if let Some(d) = descriptor(&m) {
            delete_generation(s, id, &d)?;
        }
        if let Some(d) = previous(&m) {
            delete_generation(s, id, &d)?;
        }
        if let Some(d) = m.get("retired").filter(|d| !d.is_null()) {
            delete_generation(s, id, d)?;
        }
    }
    remove(s, &quarantine_index(id))
}
pub(super) fn quarantine_count(s: &impl Store, id: &str) -> Result<usize, String> {
    Ok(quarantined(s, id)?.len())
}
// Keep the latest RT and five distinct earlier RTs.
const HISTORY_LIMIT: usize = 6;
fn history_index(id: &str) -> String {
    format!("history:{}", &crate::engine::digest(id.as_bytes())[..32])
}
fn history_item(index: &str, g: &str) -> String {
    format!("{index}:{g}")
}
fn history_list(s: &impl Store, id: &str) -> Result<Vec<Value>, String> {
    let index = history_index(id);
    if s.read(&index)?.is_none() {
        return Ok(Vec::new());
    }
    let v = get(s, &index)?;
    serde_json::from_value(v).map_err(|_| "VAULT_HISTORY_FORMAT".into())
}
fn now() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}
pub(super) fn archive(s: &impl Store, id: &str, record: &Value) -> Result<(), String> {
    let credentials = &record["credentials"];
    let Some(token) = credentials["refresh_token"]
        .as_str()
        .filter(|v| !v.trim().is_empty())
    else {
        return Ok(());
    };
    let fingerprint = crate::engine::digest(token.as_bytes());
    let index = history_index(id);
    let mut list = history_list(s, id)?;
    let pending: Vec<Value> = list
        .iter()
        .filter(|v| v["pending"] == true || v["pending_delete"] == true)
        .cloned()
        .collect();
    if !pending.is_empty() {
        for entry in &pending {
            let g = entry["id"].as_str().ok_or("VAULT_HISTORY_FORMAT")?;
            remove(s, &history_item(&index, g))?;
        }
        list.retain(|v| v["pending"] != true && v["pending_delete"] != true);
        put(s, &index, &json!(list))?;
    }
    // A repeated commit must preserve the latest binding with the token, not just its hash.
    if let Some(last) = list.last() {
        if last["fingerprint"] == fingerprint {
            let key = history_item(&index, last["id"].as_str().ok_or("VAULT_HISTORY_FORMAT")?);
            if get(s, &key)?["credentials"] == *credentials
                && get(s, &key)?["owner"] == record["owner"]
            {
                return Ok(());
            }
        }
    }
    let item = generation();
    let key = history_item(&index, &item);
    let snapshot = json!({"credentials":credentials,"owner":record["owner"],"saved_at":now()});
    let mut staged = list.clone();
    staged.push(json!({"id":item,"fingerprint":fingerprint,"saved_at":snapshot["saved_at"],"owner":record["owner"],"pending":true}));
    put(s, &index, &json!(staged))?;
    if let Err(error) = put(s, &key, &snapshot) {
        return Err(error);
    }
    let mut removed = Vec::new();
    list.retain(|x| {
        if x["fingerprint"] == fingerprint {
            removed.push(x.clone());
            false
        } else {
            true
        }
    });
    list.push(json!({"id":item,"fingerprint":fingerprint,"saved_at":snapshot["saved_at"],"owner":record["owner"]}));
    while list.len() > HISTORY_LIMIT {
        removed.push(list.remove(0));
    }
    // Keep retired item IDs journaled until their credential entries are gone.
    let mut retiring = list.clone();
    for old in &removed {
        let mut old = old.clone();
        old["pending_delete"] = json!(true);
        retiring.push(old);
    }
    put(s, &index, &json!(retiring))?;
    for item in &removed {
        let g = item["id"].as_str().ok_or("VAULT_HISTORY_FORMAT")?;
        remove(s, &history_item(&index, g))?;
    }
    put(s, &index, &json!(list))?;
    Ok(())
}
pub(super) fn archive_change(s: &impl Store, id: &str, value: &Value) -> Result<(), String> {
    if !id.starts_with("account:") && !id.starts_with("import:") {
        return Ok(());
    }
    if s.read(id)?.is_some() {
        let old = get(s, id)?;
        archive(s, id, &old)?;
    }
    archive(s, id, value)
}
pub(super) fn history_contains(s: &impl Store, id: &str, identity: &str) -> Result<bool, String> {
    Ok(history_list(s, id)?
        .iter()
        .any(|entry| entry["fingerprint"] == identity))
}
pub(super) fn account_history(s: &impl Store, id: &str, record: &Value) -> Result<Value, String> {
    let history = history_metadata(s, id)?;
    // Legacy and imported records can predate the independent protected history.
    // Seed the still-readable current RT without changing its ownership or active generation.
    if history.as_array().is_some_and(Vec::is_empty)
        && super::refresh_identity(&record["credentials"]).is_some()
    {
        archive(s, id, record)?;
        return history_metadata(s, id);
    }
    Ok(history)
}

pub(super) fn history_metadata(s: &impl Store, id: &str) -> Result<Value, String> {
    let list = history_list(s, id)?;
    Ok(json!(list
        .iter()
        .rev()
        .filter(|v| v["pending"] != true && v["pending_delete"] != true)
        .map(|v| json!({"version":v["id"],"saved_at":v["saved_at"],"owner":v["owner"]}))
        .collect::<Vec<_>>()))
}
pub(super) fn copy_history(s: &impl Store, from: &str, to: &str) -> Result<(), String> {
    let index = history_index(from);
    for item in history_list(s, from)? {
        if item["pending"] == true || item["pending_delete"] == true {
            continue;
        }
        let g = item["id"].as_str().ok_or("VAULT_HISTORY_FORMAT")?;
        let snapshot = get(s, &history_item(&index, g))?;
        archive(s, to, &snapshot)?;
    }
    Ok(())
}
pub(super) fn remove_history(s: &impl Store, id: &str) -> Result<(), String> {
    let index = history_index(id);
    for item in history_list(s, id)? {
        let g = item["id"].as_str().ok_or("VAULT_HISTORY_FORMAT")?;
        remove(s, &history_item(&index, g))?;
    }
    remove(s, &index)
}
#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::{Cell, RefCell};
    use std::collections::HashMap;
    #[cfg(windows)]
    #[test]
    #[ignore = "Writes and removes randomly named synthetic Windows Credential Manager entries"]
    fn native_six_rotations_are_readable_and_removed() -> Result<(), String> {
        let id = format!("account:test-rt-{:032x}", rand::random::<u128>());
        let index = history_index(&id);
        if Native.read(&id)?.is_some() || Native.read(&index)?.is_some() {
            return Err("TEST_ID_COLLISION".into());
        }
        let exercise = (|| -> Result<(), String> {
            for version in 0..8 {
                let state = json!({"owner":"device","credentials":{
                    "refresh_token":format!("fixture-{version}"),"padding":"x".repeat(1650)
                }});
                super::super::put(&id, &state)?;
            }
            let entries = history_list(&Native, &id)?;
            if entries.len() != 6 {
                return Err("TEST_HISTORY_COUNT".into());
            }
            for (i, item) in entries.iter().enumerate() {
                let key = history_item(&index, item["id"].as_str().ok_or("TEST_HISTORY_ID")?);
                let stored = get(&Native, &key)?;
                if stored["credentials"]["refresh_token"] != format!("fixture-{}", i + 2) {
                    return Err("TEST_HISTORY_CONTENT".into());
                }
            }
            Ok(())
        })();
        super::super::lock_storage()?.remove(&id)?;
        if Native.read(&id)?.is_some() || Native.read(&index)?.is_some() {
            return Err("TEST_CLEANUP_FAILED".into());
        }
        exercise
    }
    #[derive(Default)]
    struct Memory {
        values: RefCell<HashMap<String, String>>,
        fail_write: Cell<bool>,
        fail_delete_after: Cell<Option<usize>>,
    }
    #[test]
    fn first_status_read_backs_up_legacy_rt_without_republishing_the_owner() {
        let store = Memory::default();
        let id = "account:legacy-fixture";
        let original =
            json!({"owner":"transfer_pending","credentials":{"refresh_token":"fixture"}});
        store.write(id, &original.to_string()).unwrap();
        let first = account_history(&store, id, &original).unwrap();
        let second = account_history(&store, id, &original).unwrap();
        assert_eq!(first.as_array().unwrap().len(), 1);
        assert_eq!(first, second);
        assert_eq!(store.read(id).unwrap(), Some(original.to_string()));
    }
    impl Store for Memory {
        fn read(&self, k: &str) -> Result<Option<String>, String> {
            Ok(self.values.borrow().get(k).cloned())
        }
        fn write(&self, k: &str, v: &str) -> Result<(), String> {
            if self.fail_write.get() {
                return Err("VAULT_WRITE".into());
            }
            self.values.borrow_mut().insert(k.into(), v.into());
            Ok(())
        }
        fn delete(&self, k: &str) -> Result<(), String> {
            if let Some(remaining) = self.fail_delete_after.get() {
                if remaining == 0 {
                    return Err("VAULT_DELETE".into());
                }
                self.fail_delete_after.set(Some(remaining - 1));
            }
            self.values.borrow_mut().remove(k);
            Ok(())
        }
    }

    #[test]
    fn migration_resumes_partial_proxy_cleanup_without_recovering_a_previous_password() {
        let legacy = Memory::default();
        let current = Memory::default();
        let old_key = "settings:proxy-fixture";
        let key = "settings:proxy-fixture-atomic";
        let account = json!({"credentials":{"access_token":"account-fixture"}});
        put(&legacy, "account:other", &account).unwrap();
        let account_entries = legacy.values.borrow().clone();

        for password in ["retired-fixture", "previous-fixture"] {
            put(&legacy, old_key, &json!({"password":password})).unwrap();
        }
        let host = ["a".repeat(63), "b".repeat(63), "c".repeat(63), "d".repeat(61)].join(".");
        let username = "\"\\".repeat(127) + "\"";
        let password = "\\\"".repeat(127) + "\\";
        let settings = json!({"host":host,"username":username,"password":password});
        put(&legacy, old_key, &settings).unwrap();
        let pending = "deadcafedeadcafe";
        let pending_key = format!("{old_key}:pending");
        legacy.write(&pending_key, &json!({"generation":pending,"count":1}).to_string()).unwrap();
        legacy.write(&format!("{old_key}:{pending}:0"), "pending-fixture").unwrap();
        let migrate = |settings| Ok(json!({"revision":"migrated-fixture","settings":settings}));

        current.fail_write.set(true);
        assert_eq!(
            migrate_atomic(&legacy, &current, old_key, key, migrate).unwrap_err(),
            "VAULT_WRITE",
        );
        assert_eq!(get(&legacy, old_key).unwrap(), settings);
        assert!(legacy.read(&pending_key).unwrap().is_some());
        assert!(current.values.borrow().is_empty());

        current.fail_write.set(false);
        legacy.fail_delete_after.set(Some(3));
        assert_eq!(
            migrate_atomic(&legacy, &current, old_key, key, migrate).unwrap_err(),
            "VAULT_DELETE",
        );
        assert_eq!(get(&legacy, old_key).unwrap_err(), "VAULT_CHUNK");
        let encoded = current.read(key).unwrap().unwrap();
        let committed: Value = serde_json::from_str(&encoded).unwrap();
        assert_eq!(committed["settings"], settings);

        legacy.fail_delete_after.set(None);
        let recovered: Option<Value> = migrate_atomic(&legacy, &current, old_key, key, |_| {
            panic!("migration already committed the current settings");
        }).unwrap();
        assert_eq!(recovered, Some(committed));
        assert_eq!(*legacy.values.borrow(), account_entries);
        assert_eq!(get(&legacy, "account:other").unwrap(), account);

        put_atomic(&current, key, &json!({"revision":"cleared-fixture","settings":{"username":"","password":null}})).unwrap();
        assert_eq!(current.values.borrow().len(), 1);
        let replacement: Value = serde_json::from_str(&current.read(key).unwrap().unwrap()).unwrap();
        assert_eq!(replacement["settings"]["password"], Value::Null);
    }

    #[test]
    fn migration_cleans_pending_chunks_without_an_existing_manifest() {
        let legacy = Memory::default();
        let current = Memory::default();
        let old_key = "settings:proxy-fixture";
        let key = "settings:proxy-fixture-atomic";
        let pending = "deadcafedeadcafe";
        legacy.write(&format!("{old_key}:pending"), &json!({"generation":pending,"count":1}).to_string()).unwrap();
        legacy.write(&format!("{old_key}:{pending}:0"), "pending-fixture").unwrap();
        let record: Option<Value> = migrate_atomic(&legacy, &current, old_key, key, |_| {
            panic!("an uncommitted generation is not a proxy configuration");
        }).unwrap();
        assert!(record.is_none());
        assert!(legacy.values.borrow().is_empty());
        assert!(current.values.borrow().is_empty());
    }
    #[test]
    fn generations_are_verified_preserved_and_never_implicitly_replayed() {
        let s = Memory::default();
        let id = "account:test";
        put(&s, id, &json!({"credentials":{"refresh_token":"old"}})).unwrap();
        put(&s, id, &json!({"credentials":{"refresh_token":"new"}})).unwrap();
        assert_eq!(
            inspect_previous(&s, id).unwrap().unwrap()["credentials"]["refresh_token"],
            "old"
        );
        let manifest: Value = serde_json::from_str(&s.read(id).unwrap().unwrap()).unwrap();
        let g = manifest["current"]["generation"].as_str().unwrap();
        s.delete(&format!("{id}:{g}:0")).unwrap();
        assert_eq!(get(&s, id).unwrap_err(), "VAULT_CHUNK");
        assert_eq!(
            put(&s, id, &json!({"credentials":{"refresh_token":"later"}})).unwrap_err(),
            "VAULT_CHUNK"
        );
        assert_eq!(
            inspect_previous(&s, id).unwrap().unwrap()["credentials"]["refresh_token"],
            "old"
        );
    }
    #[test]
    fn legacy_round_trip_and_failed_write_keep_previous_generation() {
        let s = Memory::default();
        let id = "account:test";
        s.write(
            id,
            &json!({"credentials":{"refresh_token":"legacy"}}).to_string(),
        )
        .unwrap();
        assert_eq!(
            get(&s, id).unwrap()["credentials"]["refresh_token"],
            "legacy"
        );
        put(&s, id, &json!({"credentials":{"refresh_token":"first"}})).unwrap();
        s.fail_write.set(true);
        assert!(put(&s, id, &json!({"credentials":{"refresh_token":"second"}})).is_err());
        assert_eq!(
            get(&s, id).unwrap()["credentials"]["refresh_token"],
            "first"
        );
    }
    #[test]
    fn explicit_reauthorization_quarantines_missing_generation_before_replacing() {
        let s = Memory::default();
        let id = "account:test";
        let old = json!({"owner":"desktop","credentials":{"refresh_token":"old"}});
        let new = json!({"owner":"desktop","credentials":{"refresh_token":"new"}});
        put(&s, id, &old).unwrap();
        assert_eq!(
            replace_corrupt(&s, id, &new).unwrap_err(),
            "VAULT_NOT_CORRUPT"
        );
        let m: Value = serde_json::from_str(&s.read(id).unwrap().unwrap()).unwrap();
        let g = m["current"]["generation"].as_str().unwrap();
        s.delete(&format!("{id}:{g}:0")).unwrap();
        replace_corrupt(&s, id, &new).unwrap();
        assert_eq!(get(&s, id).unwrap(), new);
        assert_eq!(quarantine_count(&s, id).unwrap(), 1);
        remove_history(&s, id).unwrap();
        remove_quarantine(&s, id).unwrap();
        remove(&s, id).unwrap();
        assert!(s.values.borrow().is_empty());
    }
    #[test]
    fn history_archives_old_and_new_bindings_outside_main_size_limit_and_deletes() {
        let s = Memory::default();
        let id = "account:test";
        let record = |i| json!({"owner":"desktop","credentials":{"refresh_token":format!("rt-{i}"),"client_id":format!("client-{i}"),"padding":"x".repeat(3900)}});
        put(&s, id, &record(0)).unwrap();
        for i in 1..=6 {
            archive_change(&s, id, &record(i)).unwrap();
            put(&s, id, &record(i)).unwrap();
        }
        let list = history_list(&s, id).unwrap();
        assert_eq!(list.len(), 6);
        assert!(history_contains(&s, id, &crate::engine::digest(b"rt-1")).unwrap());
        assert!(!history_contains(&s, id, &crate::engine::digest(b"rt-0")).unwrap());
        let index = history_index(id);
        for (i, item) in list.iter().enumerate() {
            let key = history_item(&index, item["id"].as_str().unwrap());
            let snapshot = get(&s, &key).unwrap();
            assert_eq!(
                snapshot["credentials"]["refresh_token"],
                format!("rt-{}", i + 1)
            );
            assert_eq!(
                snapshot["credentials"]["client_id"],
                format!("client-{}", i + 1)
            );
        }
        assert!(!history_metadata(&s, id)
            .unwrap()
            .to_string()
            .contains("rt-"));
        remove_history(&s, id).unwrap();
        remove(&s, id).unwrap();
        assert!(s.values.borrow().is_empty());
    }
}
