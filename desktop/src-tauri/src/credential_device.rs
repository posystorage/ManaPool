use crate::{accounts, firmware_update, hid_exchange_bound, lan, vault};
use serde_json::{json, Value};

type Reply = Result<Value, String>;

pub(crate) fn front_end_request(request: &Value) -> Result<(), String> {
    if matches!(
        request["op"].as_str(),
        Some("credential.transfer" | "credential.copy_static" | "credential.backup" | "credential.reclaim" | "credential.reclaim.commit")
    ) {
        return Err("USE_CREDENTIAL_MANAGER".into());
    }
    Ok(())
}

pub(crate) fn raw_rpc_bound(path: &str, request: &Value, expected: Option<&str>) -> Reply {
    firmware_update::guard(request)?;
    if let Some(address) = path.strip_prefix("lan://") {
        let (device, host) = address.split_once('@').ok_or("LAN_PATH")?;
        if expected.is_some_and(|id| id != device) {
            return Err("DEVICE_ID_MISMATCH".into());
        }
        lan::exchange(host, device, request)
    } else {
        hid_exchange_bound(path, request, expected)
    }
}

fn rpc(path: &str, request: Value) -> Reply {
    let expected = request.get("device_id").and_then(Value::as_str).map(str::to_owned);
    rpc_bound(path, request, expected.as_deref())
}

fn rpc_bound(path: &str, request: Value, expected: Option<&str>) -> Reply {
    let reply = raw_rpc_bound(path, &request, expected)?;
    if reply["ok"] != true {
        let code = reply["error"]
            .as_str()
            .filter(|code| {
                code.len() <= 80 && code.bytes().all(|b| b.is_ascii_uppercase() || b == b'_')
            })
            .unwrap_or("DEVICE_REQUEST_FAILED");
        return Err(code.into());
    }
    Ok(reply["result"].clone())
}

#[tauri::command]
pub(crate) async fn credential_pull_access(account: String, path: String, device_id: Option<String>) -> Reply {
    tauri::async_runtime::spawn_blocking(move || {
        let request = json!({"op":"credential.access","id":account});
        firmware_update::guard(&request)?;
        let _guard = vault::lock_account(&account)?;
        accounts::get(&account)?;
        let response = raw_rpc_bound(&path, &request, device_id.as_deref())?;
        if response["ok"] != true {
            return Err("DEVICE_ACCESS_UNAVAILABLE".into());
        }
        let result = &response["result"];
        let remote = &result["credentials"];
        if !remote["access_token"].as_str().is_some_and(|s| !s.is_empty())
            || remote.get("refresh_token").is_some()
        {
            return Err("DEVICE_ACCESS_SCHEMA".into());
        }
        let key = format!("account:{account}");
        let mut state = if vault::exists(&key)? {
            vault::get(&key)?
        } else {
            json!({"owner":"device","credentials":{},"device_id":result["device_id"]})
        };
        if state["owner"] != "device" {
            return Err("AUTH_NOT_OWNED_BY_DEVICE".into());
        }
        if result["id"] != account
            || device_id.as_deref().is_some_and(|expected| result["device_id"].as_str() != Some(expected))
            || !result["device_id"].as_str().is_some_and(|s| !s.is_empty())
            || result["device_id"] != state["device_id"]
        {
            return Err("ACCESS_DEVICE_OR_ACCOUNT_MISMATCH".into());
        }
        for field in ["access_token", "expires_at", "account_id", "project_id", "model_id"] {
            if let Some(value) = remote.get(field) {
                state["credentials"][field] = value.clone();
            }
        }
        vault::put(&key, &state)?;
        Ok(json!({"owner":"device","expires_at":state["credentials"]["expires_at"]}))
    })
    .await
    .map_err(|_| "ACCESS_PULL_TASK")?
}

fn field<'a>(record: &'a Value, name: &str) -> Result<&'a str, String> {
    record[name]
        .as_str()
        .filter(|s| !s.is_empty())
        .ok_or_else(|| "CREDENTIAL_PROTOCOL".into())
}

fn revision(record: &Value, key: &str) -> Result<u64, String> {
    record[key]
        .as_u64()
        .filter(|n| *n < i32::MAX as u64)
        .ok_or_else(|| "CREDENTIAL_REVISION".into())
}

fn verify_binding(account: &str, state: &Value, packet: &Value) -> Result<(), String> {
    if packet["id"] != account
        || field(packet, "device_id")? != field(state, "device_id")?
        || field(packet, "transfer_id")? != field(state, "transfer_id")?
    {
        return Err("CREDENTIAL_BINDING_MISMATCH".into());
    }
    Ok(())
}

fn backup_tag(record: &Value) -> Option<&str> {
    record["backup_tag"].as_str().filter(|tag| {
        tag.len() == 64 && tag.bytes().all(|b| b.is_ascii_hexdigit())
    })
}

// Only reuse a fully verified local snapshot. The device tag covers the
// sealed payload's contents, while backup_digest covers our normalized copy.
fn known_backup(state: &Value) -> Option<&str> {
    if state["owner"] != "device" || !state["device_delete_intent"].is_null()
        || !state["frozen_revision"].is_null() || revision(state, "backup_revision").ok()? == 0
    {
        return None;
    }
    let tag = backup_tag(state)?;
    let digest = crate::engine::digest(state["credentials"].to_string().as_bytes());
    (state["backup_digest"] == digest).then_some(tag)
}

fn snapshot(account: &str, state: &Value, remote: &Value, reclaim: bool) -> Reply {
    verify_binding(account, state, remote)?;
    if remote["frozen"] != reclaim {
        return Err("CREDENTIAL_FREEZE_STATE".into());
    }
    let rev = revision(remote, "revision")?;
    let mut credentials = remote["credentials"].clone();
    if rev == 0
        || !credentials.is_object()
        || credentials.to_string().len() > 4096
        || field(&credentials, "refresh_token")?.trim().is_empty()
    {
        return Err("CREDENTIAL_SNAPSHOT_INVALID".into());
    }
    let object = credentials.as_object_mut().unwrap();
    for key in [
        "_transfer_id",
        "_aqm_refresh_state",
        "_aqm_frozen_revision",
        "refresh_owner",
    ] {
        object.remove(key);
    }
    // Routing/identity belongs to the original authorization. A rotating token must
    // never silently acquire a different client or token destination.
    for key in [
        "client_id",
        "client_secret",
        "token_url",
        "token_endpoint",
        "base_url",
        "account_id",
        "provider", "auth_method", "profile_arn", "runtime_region", "idc_region",
        "registration_expires_at", "product", "uid", "enterprise_id", "tenant_id", "domain",
    ] {
        if credentials.get(key) != state["credentials"].get(key) {
            return Err("CREDENTIAL_BINDING_CHANGED".into());
        }
    }
    let digest = crate::engine::digest(credentials.to_string().as_bytes());
    if let Some(prior) = state["backup_revision"].as_u64() {
        if rev < prior || (rev == prior && state["backup_digest"] != digest) {
            return Err("CREDENTIAL_VERSION_CONFLICT".into());
        }
    }
    let mut next = state.clone();
    next["owner"] = json!(if reclaim { "reclaim_pending" } else { "device" });
    next["credentials"] = credentials;
    next["backup_revision"] = json!(rev);
    next["backup_digest"] = json!(digest);
    if let Some(tag) = backup_tag(remote).filter(|_| !reclaim) {
        next["backup_tag"] = json!(tag);
    } else {
        next.as_object_mut().unwrap().remove("backup_tag");
    }
    if reclaim {
        next["frozen_revision"] = json!(rev);
    }
    Ok(next)
}

fn finish_reclaim(account: &str, state: &Value, ack: &Value) -> Reply {
    verify_binding(account, state, ack)?;
    let rev = revision(state, "frozen_revision")?;
    if ack["reclaimed"] != true
        || ack["frozen"] != false
        || revision(ack, "frozen_revision")? != rev
        || revision(ack, "revision")? <= rev
    {
        return Err("RECLAIM_CONFIRMATION_MISMATCH".into());
    }
    let mut next = state.clone();
    next["owner"] = json!("desktop");
    let object = next.as_object_mut().ok_or("CREDENTIAL_SCHEMA")?;
    for key in [
        "frozen_revision",
        "device_id",
        "transfer_id",
        "transfer_revision",
        "transfer_path",
        "device_delete_intent",
        "device_delete_revision",
    ] {
        object.remove(key);
    }
    Ok(next)
}

fn metadata(account: &str, path: &str) -> Reply {
    rpc(
        path,
        json!({"op":"record.get","id":account,"kind":"credentials"}),
    )
}

fn require_capability(hello: &Value) -> Result<(), String> {
    if hello["capabilities"]["credential_backup"] != true
        || hello["capabilities"]["credential_reclaim"] != true
    {
        return Err("FIRMWARE_CREDENTIAL_BACKUP_REQUIRED".into());
    }
    Ok(())
}

fn offer(path: &str, request: Value) -> Reply {
    for wait_ms in [500, 1000, 2000] {
        match rpc(path, request.clone()) {
            Err(error) if error == "QUERY_BUSY" => {
                std::thread::sleep(std::time::Duration::from_millis(wait_ms));
            }
            answer => return answer,
        }
    }
    rpc(path, request)
}

fn confirm_offer(path: &str, account: &str, device: &str, operation: &str,
                 attempt: &Value, credentials: &Value) -> Reply {
    let epoch = field(attempt, "transfer_id")?;
    let base = revision(attempt, "base_revision")?;
    let reply = offer(path, json!({"op":operation,"id":account,"device_id":device,
        "revision":base,"transfer_id":epoch,"value":credentials}));
    let matches = |packet: &Value| packet["device_id"] == device && packet["transfer_id"] == epoch &&
        revision(packet, "revision").is_ok_and(|current| current > base);
    let error = match reply {
        Ok(packet) if packet["id"] == account && matches(&packet) => return Ok(packet),
        Ok(_) => "TRANSFER_CONFIRMATION_MISMATCH".into(),
        Err(error) if error == "QUERY_BUSY" => return Err(error),
        Err(error) => error,
    };
    if let Ok(packet) = metadata(account, path) {
        let refresh = operation == "credential.transfer";
        if matches(&packet) && packet["reclaimed"] != true && packet["frozen"] != true &&
            packet["has_refresh_token"] == refresh
        {
            return Ok(packet);
        }
    }
    Err(error)
}

pub(crate) fn delivery_payload(provider: &str, credentials: &Value, access_only: bool) -> Reply {
    let mut payload = credentials.clone();
    let fields = payload.as_object_mut().ok_or("CREDENTIAL_SCHEMA")?;
    fields.remove("refresh_owner");
    if access_only {
        if !fields.get("access_token").and_then(Value::as_str).is_some_and(|s| !s.is_empty()) {
            return Err("AUTH_ACCESS_ONLY_UNAVAILABLE".into());
        }
        for field in ["refresh_token", "refresh_owner", "client_secret", "client_secret_expires_at",
            "registration_expires_at", "client_registration_expires_at", "api_key", "cookie"] {
            fields.remove(field);
        }
    }
    // Pre-upgrade ZCode records stored a second copy of the same quota JWT.
    if provider == "zcode" && fields.contains_key("access_token") && fields.get("zcode_jwt_token") == fields.get("access_token") {
        fields.remove("zcode_jwt_token");
        fields.insert("auth_method".into(), json!("zcode-jwt"));
    }
    if fields.len() > 32 || fields.iter().any(|(key, value)| {
        key.len() > 64 || key.contains('\0') || key.starts_with('_') ||
            match value {
                Value::Bool(_) | Value::Number(_) => false,
                Value::String(s) => s.len() > 3072 || s.contains('\0'),
                _ => true,
            }
    }) || payload.to_string().len() > 4096 {
        return Err("DEVICE_CREDENTIAL_BOUNDS".into());
    }
    Ok(payload)
}

pub(crate) fn approval_version(state: &Value) -> String {
    // Only compare approvals within this process. Never expose a stable credential fingerprint.
    static NONCE: std::sync::LazyLock<u128> = std::sync::LazyLock::new(rand::random);
    let material = format!("{:032x}:{}:{}:{}", *NONCE, state["owner"], state["device_id"], state["credentials"]);
    crate::engine::digest(material.as_bytes())
}

fn copy_static(account: &str, path: &str, key: &str, mut state: Value, remote: &Value, payload: &Value) -> Reply {
    let device = field(remote, "device_id")?;
    let current = revision(remote, "revision")?;
    if remote["has_refresh_token"] == true || remote["frozen"] == true {
        return Err("DEVICE_REFRESH_TOKEN_PROTECTED".into());
    }
    let credentials = vault::static_payload(payload)?;
    let digest = crate::engine::digest(credentials.to_string().as_bytes());
    let previous = &state["static_copies"][device];
    if current > 0 && previous["digest"] == digest && previous["transfer_id"].is_string() &&
        previous["transfer_id"] == remote["transfer_id"] && remote["reclaimed"] != true
    {
        return Ok(json!({"owner":"desktop","revision":current,"changed":false}));
    }
    let attempt = if previous["digest"] == digest && previous["base_revision"] == current {
        previous.clone()
    } else {
        json!({"digest":digest,"transfer_id":format!("{:032x}", rand::random::<u128>()),"base_revision":current})
    };
    if state["static_copies"][device] != attempt {
        if !state["static_copies"].is_object() {
            state["static_copies"] = json!({});
        }
        state["static_copies"][device] = attempt.clone();
        vault::put(key, &state)?;
    }
    let response = confirm_offer(path, account, device, "credential.copy_static", &attempt, &credentials)?;
    let rev = revision(&response, "revision")?;
    Ok(json!({"owner":"desktop","revision":rev,"changed":true}))
}

fn transfer(account: &str, path: &str, expected_device: Option<&str>, access_only: bool, expected_version: Option<&str>) -> Reply {
    let provider = accounts::get(account)?.provider;
    if !accounts::device_provider(&provider) {
        return Err("PROVIDER_DESKTOP_ONLY".into());
    }
    let key = format!("account:{account}");
    let hello = rpc(path, json!({"op":"hello"}))?;
    if hello["protocol"] != 3 {
        return Err("FIRMWARE_SYNC_PROTOCOL_REQUIRED".into());
    }
    if provider == "openai-usage" && hello["capabilities"]["openai_org_usage"] != true {
        return Err("请先升级至支持 OpenAI 组织查询的固件".into());
    }
    if crate::provider_auth::supported(&provider) && hello["capabilities"]["extended_providers"] != true {
        return Err("请先升级至支持扩展平台的固件".into());
    }
    let old = metadata(account, path)?;
    let device = field(&old, "device_id")?;
    if hello["device_id"] != device || expected_device.is_some_and(|expected| expected != device) {
        return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
    }
    if !vault::exists(&key)? {
        if expected_version.is_some_and(|v| v != "absent") { return Err("AUTH_CREDENTIALS_CHANGED".into()); }
        let rev = revision(&old, "revision")?;
        if rev > 0 && old["frozen"] != true && old["reclaimed"] != true {
            return Ok(json!({"revision":rev,"changed":false}));
        }
        return Err("AUTH_REQUIRED".into());
    }
    let mut state = vault::lock_storage()?.account_transfer_state(&key)?;
    if expected_version != Some(approval_version(&state).as_str()) {
        return Err("AUTH_CREDENTIALS_CHANGED".into());
    }
    if access_only && state["owner"] != "desktop" {
        return Err("DEVICE_REFRESH_TOKEN_PROTECTED".into());
    }
    if !matches!(state["owner"].as_str(), Some("desktop" | "device" | "transfer_pending")) {
        return Err("AUTH_NOT_OWNED_BY_DESKTOP".into());
    }
    let oauth = state["credentials"]["refresh_token"]
        .as_str()
        .is_some_and(|s| !s.trim().is_empty());
    if state["owner"] == "device" {
        let stored_device = field(&state, "device_id")?;
        let rev = revision(&old, "revision")?;
        if stored_device != device || rev == 0 || old["reclaimed"] == true || old["frozen"] == true ||
            (vault::device_refresh_bound(&state) && old["transfer_id"] != state["transfer_id"])
        {
            return Err("CREDENTIAL_BINDING_MISMATCH".into());
        }
        return Ok(json!({"owner":"device","revision":rev,"changed":false}));
    }
    if crate::provider_auth::supported(&provider) {
        crate::provider_auth::device_hosts(&provider, &state["credentials"])?;
    }
    let payload = delivery_payload(&provider, &state["credentials"], access_only)?;
    if (!oauth || access_only) && state["owner"] == "desktop" {
        return copy_static(account, path, &key, state, &old, &payload);
    }
    require_capability(&hello)?;
    let previous = (state["owner"] == "desktop").then(|| state.clone());
    if state["owner"] == "desktop" {
        if oauth && old["has_refresh_token"] == true {
            return Err("DEVICE_REFRESH_TOKEN_PROTECTED".into());
        }
        state["owner"] = json!("transfer_pending");
        state["transfer_id"] = json!(format!("{:032x}", rand::random::<u128>()));
        state["transfer_revision"] = json!(revision(&old, "revision")?);
        state["device_id"] = json!(device);
        let object = state.as_object_mut().unwrap();
        for key in ["backup_revision", "backup_digest", "backup_tag", "device_delete_intent", "device_delete_revision"] {
            object.remove(key);
        }
        vault::put(&key, &state)?;
    }
    if field(&state, "device_id")? != device {
        return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
    }
    let epoch = field(&state, "transfer_id")?;
    let based_on = revision(&state, "transfer_revision")?;
    let attempt = json!({"transfer_id":epoch,"base_revision":based_on});
    let response = if old["transfer_id"] == epoch && old["has_refresh_token"] == true &&
        old["frozen"] != true && old["reclaimed"] != true && revision(&old, "revision")? > based_on
    {
        Ok(old)
    } else {
        confirm_offer(path, account, device, "credential.transfer", &attempt, &payload)
    };
    let mut ack = match response {
        Ok(packet) => packet,
        Err(error) => {
            if error == "QUERY_BUSY" {
                if let Some(previous) = previous {
                    vault::put(&key, &previous)?;
                }
            }
            return Err(error);
        }
    };
    let next = vault::completed_transfer_record(&state)?;
    vault::put(&key, &next)?;
    ack["owner"] = next["owner"].clone();
    ack["changed"] = json!(true);
    Ok(ack)
}

fn sync(account: &str, path: &str, reclaim: bool) -> Reply {
    accounts::get(account)?;
    let key = format!("account:{account}");
    let mut state = vault::get(&key)?;
    if !matches!(
        state["owner"].as_str(),
        Some("device" | "transfer_pending" | "reclaim_pending")
    ) {
        return Err("AUTH_NOT_OWNED_BY_DEVICE".into());
    }
    if !vault::device_refresh_bound(&state) {
        return Err("CREDENTIAL_HANDOFF_UNBOUND".into());
    }
    let epoch = field(&state, "transfer_id")?.to_owned();
    let device = field(&state, "device_id")?.to_owned();
    let hello = rpc(path, json!({"op":"hello"}))?;
    require_capability(&hello)?;
    if device != field(&hello, "device_id")? {
        return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
    }
    if state["device_delete_intent"] == device {
        if reconcile_delete_intent(account, &device, &mut state,
            |expected| rpc_bound(path, json!({"op":"account.list"}), Some(expected)),
            |next| vault::put(&key, next))? {
            return if reclaim {
                Err("ACCOUNT_NOT_FOUND".into())
            } else {
                Ok(json!({"owner":"device_removed"}))
            };
        }
    }
    if state["owner"] == "transfer_pending" {
        let info = match metadata(account, path) {
            Err(error) if error == "INVALID_RECORD" => return Err("TRANSFER_NOT_CONFIRMED".into()),
            result => result?,
        };
        if info["device_id"] != device {
            return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
        }
        require_received_offer(&info, &epoch)?;
    }
    synchronize_bound(
        account,
        state,
        reclaim,
        |q| rpc(path, q),
        |s| vault::put(&key, s),
    )
}

fn clear_delete_intent(state: &mut Value) -> Result<(), String> {
    let object = state.as_object_mut().ok_or("CREDENTIAL_PROTOCOL")?;
    object.remove("device_delete_intent");
    object.remove("device_delete_revision");
    Ok(())
}

fn reconcile_delete_intent(
    account: &str,
    device: &str,
    state: &mut Value,
    list_bound: impl FnOnce(&str) -> Reply,
    save: impl FnOnce(&Value) -> Result<(), String>,
) -> Result<bool, String> {
    let list = list_bound(device)?;
    let accounts = list["accounts"].as_array().ok_or("ACCOUNT_LIST")?;
    if let Some(item) = accounts.iter().find(|item| item["id"] == account) {
        // Legacy intents predate the account revision. Presence alone is not
        // enough to clear either form: the full backup must match the transfer.
        let current = revision(item, "revision")?;
        if current == 0 || (state.get("device_delete_revision").is_some()
            && current < revision(state, "device_delete_revision")?)
        {
            return Err("REVISION_CONFLICT".into());
        }
        return Ok(false);
    }
    let mut next = state.clone();
    next["owner"] = json!("device_removed");
    clear_delete_intent(&mut next)?;
    save(&next)?;
    *state = next;
    Ok(true)
}

fn require_received_offer(info: &Value, epoch: &str) -> Result<(), String> {
    if info["transfer_id"] != epoch {
        return Err("TRANSFER_NOT_CONFIRMED".into());
    }
    Ok(())
}

fn synchronize_bound(
    account: &str,
    mut state: Value,
    reclaim: bool,
    mut send: impl FnMut(Value) -> Reply,
    mut save: impl FnMut(&Value) -> Result<(), String>,
) -> Reply {
    let epoch = field(&state, "transfer_id")?.to_owned();
    let device = field(&state, "device_id")?.to_owned();
    if !reclaim && state["owner"] == "reclaim_pending" {
        return Err("RECLAIM_PENDING".into());
    }
    if reclaim && state["owner"] != "reclaim_pending" && state["backup_revision"].is_u64() {
        // Freeze itself advances the record revision. Detect rollback or a fork at
        // the current revision before that increment can mask it.
        let current = send(
            json!({"op":"credential.backup","id":account,"device_id":device,"transfer_id":epoch}),
        )?;
        snapshot(account, &state, &current, false)?;
    }
    let prior_owner_state = if reclaim && state["owner"] != "reclaim_pending" {
        let prior = state.clone();
        state["owner"] = json!("reclaim_pending");
        save(&state)?;
        Some(prior)
    } else {
        None
    };
    // A persisted frozen revision means commit may already have succeeded while
    // its acknowledgement was lost. Repeat only that commit, never the freeze.
    if !reclaim || state["frozen_revision"].is_null() {
        let op = if reclaim {
            "credential.reclaim"
        } else {
            "credential.backup"
        };
        let mut request = json!({"op":op,"id":account,"device_id":device,"transfer_id":epoch});
        if !reclaim && state["owner"] == "device" {
            // Older firmware ignores these fields and returns a full snapshot.
            request["check_backup"] = json!(true);
            if let Some(tag) = known_backup(&state) {
                request["known_tag"] = json!(tag);
                request["known_revision"] = state["backup_revision"].clone();
            }
        }
        let expected_tag = request.get("known_tag").cloned();
        let packet = match send(request) {
            Ok(packet) => packet,
            Err(error) => {
                // This response is produced before the firmware writes the freeze.
                // Keep a previously uncertain transaction pending for reconciliation.
                if error == "QUERY_BUSY" {
                    if let Some(prior) = prior_owner_state {
                        save(&prior)?;
                    }
                }
                return Err(error);
            }
        };
        if packet["unchanged"] == true {
            verify_binding(account, &state, &packet)?;
            if expected_tag.as_ref() != Some(&packet["backup_tag"])
                || packet["frozen"] != false || packet.get("credentials").is_some()
                || revision(&packet, "revision")? != revision(&state, "backup_revision")?
            {
                return Err("CREDENTIAL_VERSION_CONFLICT".into());
            }
            return Ok(json!({"owner":"device","backup_revision":state["backup_revision"]}));
        }
        let mut next = snapshot(account, &state, &packet, reclaim)?;
        if !reclaim && state["device_delete_intent"] == device {
            // Persist the verified replacement and clear the intent atomically.
            clear_delete_intent(&mut next)?;
        }
        if next != state {
            save(&next)?;
        }
        state = next;
    }
    if reclaim {
        let ack = send(
            json!({"op":"credential.reclaim.commit","id":account,"device_id":device,
            "transfer_id":epoch,"revision":revision(&state,"frozen_revision")?}),
        )?;
        let next = finish_reclaim(account, &state, &ack)?;
        save(&next)?;
        state = next;
    }
    Ok(json!({"owner":state["owner"],"backup_revision":state["backup_revision"]}))
}

fn delete_with_intent(
    prior: &Value,
    device: &str,
    account_revision: u64,
    send: impl FnOnce() -> Reply,
    mut save: impl FnMut(&Value) -> Result<(), String>,
) -> Reply {
    let mut pending = prior.clone();
    pending["device_delete_intent"] = json!(device);
    pending["device_delete_revision"] = json!(account_revision);
    save(&pending)?;
    if let Err(error) = send() {
        // Only explicit pre-write refusals undo this attempt. A lost reply
        // must be reconciled, and an earlier unresolved intent must survive.
        if matches!(error.as_str(), "QUERY_BUSY" | "REVISION_CONFLICT" | "DEVICE_ID_MISMATCH") {
            save(prior)?;
        }
        return Err(error);
    }
    pending["owner"] = json!("device_removed");
    clear_delete_intent(&mut pending)?;
    save(&pending)?;
    Ok(json!({"deleted":true}))
}

fn delete_device(
    account: &str,
    path: &str,
    reclaim: bool,
    expected_device: &str,
    account_revision: u64,
) -> Reply {
    if !accounts::valid_id(account) {
        return Err("ACCOUNT".into());
    }
    let key = format!("account:{account}");
    let hello = rpc(path, json!({"op":"hello"}))?;
    let device = field(&hello, "device_id")?;
    if device != expected_device {
        return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
    }
    let registered = vault::exists(&key)?;
    let mut state = if registered {
        vault::get(&key)?
    } else {
        Value::Null
    };
    let list = rpc_bound(path, json!({"op":"account.list"}), Some(device))?;
    let target = list["accounts"]
        .as_array()
        .ok_or("ACCOUNT_LIST")?
        .iter()
        .find(|item| item["id"] == account);
    if let Some(target) = target {
        if revision(target, "revision")? != account_revision {
            return Err("REVISION_CONFLICT".into());
        }
        let mut meta = metadata(account, path)?;
        if meta["device_id"] != device {
            return Err("TRANSFER_DEVICE_ID_MISMATCH".into());
        }
        if reclaim {
            if state["owner"] != "desktop" || meta["reclaimed"] != true {
                sync(account, path, true)?;
            }
            meta = metadata(account, path)?;
            if meta["device_id"] != device
                || meta["reclaimed"] != true
                || meta["has_refresh_token"] != false
            {
                return Err("RECLAIM_CONFIRMATION_MISMATCH".into());
            }
        }
        let credential_revision = revision(&meta, "revision")?;
        let send = || rpc(path, json!({"op":"account.delete","id":account,"device_id":device,
            "revision":account_revision,"credential_revision":credential_revision}));
        if !reclaim && registered
            && state["device_id"] == device
            && matches!(
                state["owner"].as_str(),
                Some("device" | "transfer_pending" | "reclaim_pending")
            )
        {
            if state["transfer_id"] != meta["transfer_id"] {
                return Err("CREDENTIAL_BINDING_MISMATCH".into());
            }
            return delete_with_intent(&state, device, account_revision, send, |next| vault::put(&key, next));
        }
        send()?;
    } else if state["device_delete_intent"] != device {
        return Err("ACCOUNT_NOT_FOUND".into());
    }
    if !reclaim && state["device_delete_intent"] == device {
        state["owner"] = json!("device_removed");
        clear_delete_intent(&mut state)?;
        vault::put(&key, &state)?;
    }
    Ok(json!({"deleted":true}))
}

async fn run(
    account: String,
    path: String,
    operation: impl FnOnce(&str, &str) -> Reply + Send + 'static,
) -> Reply {
    tauri::async_runtime::spawn_blocking(move || {
        let _guard = vault::lock_account(&account)?;
        operation(&account, &path)
    })
    .await
    .map_err(|_| "CREDENTIAL_TASK".to_string())?
}

#[tauri::command]
pub async fn credential_transfer(account: String, path: String, device_id: Option<String>,
                                 access_only: Option<bool>, approval_version: Option<String>) -> Reply {
    run(account, path, move |a, p| transfer(a, p, device_id.as_deref(),
        access_only.unwrap_or(false), approval_version.as_deref())).await
}

#[test]
fn access_only_keeps_renewal_material_off_device_and_on_desktop() {
    let full = json!({"provider":"kiro","access_token":"fixture","refresh_token":"fixture",
        "client_secret":"fixture","profile_arn":"fixture","auth_method":"idc"});
    let limited = delivery_payload("kiro", &full, true).unwrap();
    assert_eq!(limited["access_token"], full["access_token"]);
    assert_eq!(limited["profile_arn"], full["profile_arn"]);
    assert!(limited.get("refresh_token").is_none() && limited.get("client_secret").is_none());
    assert_eq!(delivery_payload("kiro", &full, false).unwrap(), full);
    assert!(delivery_payload("kiro", &json!({"access_token":"x".repeat(3073)}), true).is_err());
    assert!(delivery_payload("kiro", &json!({"refresh_token":"fixture"}), true).is_err());
    let original = json!({"owner":"desktop","credentials":full});
    assert_eq!(approval_version(&original), approval_version(&original));
    let mut changed = original.clone();
    changed["credentials"]["access_token"] = json!("fixture-new");
    assert_ne!(approval_version(&original), approval_version(&changed));
}
#[tauri::command]
pub async fn credential_sync_backup(account: String, path: String) -> Reply {
    run(account, path, |a, p| sync(a, p, false)).await
}
#[tauri::command]
pub async fn credential_reclaim(account: String, path: String) -> Reply {
    run(account, path, |a, p| sync(a, p, true)).await
}
#[tauri::command]
pub async fn credential_delete_device(
    account: String,
    path: String,
    reclaim: bool,
    device_id: String,
    account_revision: u64,
) -> Reply {
    run(account, path, move |a, p| {
        delete_device(a, p, reclaim, &device_id, account_revision)
    })
    .await
}

#[cfg(test)]
mod tests {
    use super::*;

    fn device_state() -> Value {
        json!({"owner":"device","transfer_id":"lease-one","device_id":"board-one",
            "credentials":{"client_id":"fixture","refresh_token":"previous"}})
    }
    fn packet(rev: u64, frozen: bool, token: &str) -> Value {
        json!({"id":"fixture","transfer_id":"lease-one","device_id":"board-one","revision":rev,
            "frozen":frozen,"credentials":{"client_id":"fixture","refresh_token":token}})
    }
    fn committed() -> Value {
        json!({"id":"fixture","transfer_id":"lease-one","device_id":"board-one","revision":9,
            "frozen_revision":8,"frozen":false,"reclaimed":true})
    }

    #[test]
    fn refused_delete_restores_prior_state_but_a_lost_reply_stays_pending() {
        let mut prior = device_state();
        for error in ["QUERY_BUSY", "REVISION_CONFLICT", "DEVICE_ID_MISMATCH", "DEVICE_TIMEOUT"] {
            let mut writes = Vec::new();
            let result = delete_with_intent(&prior, "board-one", 5, || Err(error.into()),
                |s| { writes.push(s.clone()); Ok(()) });
            assert_eq!(result.unwrap_err(), error);
            assert_eq!(writes[0]["device_delete_intent"], "board-one");
            assert_eq!(writes[0]["device_delete_revision"], 5);
            if error == "DEVICE_TIMEOUT" {
                assert_eq!(writes.len(), 1);
                prior = writes.pop().unwrap();
            } else {
                assert_eq!(writes[1], prior);
            }
        }
        let mut durable = prior.clone();
        delete_with_intent(&prior, "board-one", 6, || Err("QUERY_BUSY".into()),
            |s| { durable = s.clone(); Ok(()) }).unwrap_err();
        assert_eq!(durable, prior);
        delete_with_intent(&prior, "board-one", 6, || Ok(json!({})),
            |s| { durable = s.clone(); Ok(()) }).unwrap();
        assert_eq!(durable["owner"], "device_removed");
        assert!(durable.get("device_delete_revision").is_none());
        assert!(durable.get("device_delete_intent").is_none());
    }

    #[test]
    fn pending_delete_needs_one_verified_backup_before_conditional_sync_resumes() {
        let tag = "a".repeat(64);
        let mut full = packet(7, false, "latest");
        full["backup_tag"] = json!(tag);
        for legacy in [false, true] {
            let mut state = snapshot("fixture", &device_state(), &full, false).unwrap();
            state["device_delete_intent"] = json!("board-one");
            if !legacy {
                state["device_delete_revision"] = json!(5);
                let result = reconcile_delete_intent("fixture", "board-one", &mut state,
                    |_| Ok(json!({"accounts":[{"id":"fixture","revision":4}]})), |_| panic!());
                assert_eq!(result.unwrap_err(), "REVISION_CONFLICT");
            }
            let removed = reconcile_delete_intent("fixture", "board-one", &mut state,
                |_| Ok(json!({"accounts":[{"id":"fixture","revision":6}]})), |_| panic!()).unwrap();
            assert!(!removed);
            let mut wrong = full.clone();
            wrong["transfer_id"] = json!("other");
            assert_eq!(synchronize_bound("fixture", state.clone(), false,
                |_| Ok(wrong.clone()), |_| panic!()).unwrap_err(), "CREDENTIAL_BINDING_MISMATCH");
            assert_eq!(synchronize_bound("fixture", state.clone(), false,
                |_| Ok(full.clone()), |_| Err("SAVE_FAILED".into())).unwrap_err(), "SAVE_FAILED");
            let mut durable = state.clone();
            synchronize_bound("fixture", state, false, |q| {
                assert_eq!(q["check_backup"], true);
                assert!(q.get("known_tag").is_none());
                Ok(full.clone())
            }, |s| { durable = s.clone(); Ok(()) }).unwrap();
            assert!(durable.get("device_delete_intent").is_none());
            assert!(durable.get("device_delete_revision").is_none());
            synchronize_bound("fixture", durable, false, |q| {
                assert_eq!(q["known_tag"], tag);
                assert_eq!(q["known_revision"], 7);
                Ok(json!({"id":"fixture","device_id":"board-one","transfer_id":"lease-one",
                    "frozen":false,"revision":7,"backup_tag":tag,"unchanged":true}))
            }, |_| panic!()).unwrap();
        }
    }

    #[test]
    fn delete_reconciliation_requires_the_same_device_on_the_list_handle() {
        for (actual_device, succeeds) in [("board-one", true), ("board-two", false)] {
            let mut state = device_state();
            state["device_delete_intent"] = json!("board-one");
            let original = state.clone();
            let mut saved = None;
            let mut sent = Vec::new();
            let result = reconcile_delete_intent(
                "fixture", "board-one", &mut state,
                |expected| {
                    let response = crate::bound_exchange(
                        &json!({"op":"account.list"}), Some(expected), |request| {
                            sent.push(request["op"].as_str().unwrap().to_owned());
                            if request["op"] == "hello" {
                                Ok(json!({"ok":true,"result":{"device_id":actual_device}}))
                            } else {
                                Ok(json!({"ok":true,"result":{"revision":1,"total":0,
                                    "max_enabled":16,"offset":0,"next_offset":null,"accounts":[]}}))
                            }
                        },
                    )?;
                    Ok(response["result"].clone())
                },
                |next| { saved = Some(next.clone()); Ok(()) },
            );
            if succeeds {
                assert_eq!(result.unwrap(), true);
                assert_eq!(state["owner"], "device_removed");
                assert!(state.get("device_delete_intent").is_none());
                assert_eq!(saved, Some(state));
                assert_eq!(sent, ["hello", "account.list"]);
            } else {
                assert_eq!(result.unwrap_err(), "DEVICE_ID_MISMATCH");
                assert_eq!(state, original);
                assert!(saved.is_none());
                assert_eq!(sent, ["hello"]);
            }
        }
    }

    #[test]
    fn receipt_requires_the_same_durably_recorded_transfer_id() {
        for metadata in [json!({"revision":0}), json!({"transfer_id":"other"})] {
            assert_eq!(
                require_received_offer(&metadata, "lease-one").unwrap_err(),
                "TRANSFER_NOT_CONFIRMED"
            );
        }
        assert!(require_received_offer(&json!({"transfer_id":"lease-one"}), "lease-one").is_ok());
        let access_only = json!({"owner":"device","device_id":"board-one","credentials":{"access_token":"fixture"}});
        assert!(!vault::device_refresh_bound(&access_only));
        let mut legacy_bound = access_only;
        legacy_bound["transfer_id"] = json!("lease-one");
        assert!(vault::device_refresh_bound(&legacy_bound));
    }

    #[test]
    fn first_freeze_query_busy_restores_owner_but_uncertain_retry_stays_pending() {
        let original = device_state();
        let mut durable = original.clone();
        for (error, owner) in [
            ("QUERY_BUSY", "device"),
            ("LOST_ACK", "reclaim_pending"),
            ("QUERY_BUSY", "reclaim_pending"),
        ] {
            let result = synchronize_bound(
                "fixture",
                durable.clone(),
                true,
                |q| {
                    assert_eq!(q["op"], "credential.reclaim");
                    Err(error.into())
                },
                |state| {
                    durable = state.clone();
                    Ok(())
                },
            );
            assert_eq!(result.unwrap_err(), error);
            let mut expected = original.clone();
            expected["owner"] = json!(owner);
            assert_eq!(durable, expected);
        }
    }

    #[test]
    fn lost_commit_ack_resumes_without_refreezing_or_enabling_desktop_early() {
        let mut durable = device_state();
        let attempt = synchronize_bound(
            "fixture",
            durable.clone(),
            true,
            |q| match q["op"].as_str().unwrap() {
                "credential.reclaim" => Ok(packet(8, true, "rotated")),
                "credential.reclaim.commit" => Err("LOST_ACK".into()),
                _ => panic!("unexpected request"),
            },
            |state| {
                durable = state.clone();
                Ok(())
            },
        );
        assert_eq!(attempt.unwrap_err(), "LOST_ACK");
        assert_eq!(durable["owner"], "reclaim_pending");
        assert_eq!(durable["credentials"]["refresh_token"], "rotated");
        let done = synchronize_bound(
            "fixture",
            durable.clone(),
            true,
            |q| {
                assert_eq!(q["op"], "credential.reclaim.commit");
                assert_eq!(q["revision"], 8);
                Ok(committed())
            },
            |state| {
                durable = state.clone();
                Ok(())
            },
        )
        .unwrap();
        assert_eq!(durable["owner"], "desktop");
        assert!(durable.get("transfer_id").is_none());
        assert_eq!(done, json!({"owner":"desktop","backup_revision":8}));
    }

    #[test]
    fn failed_verified_write_never_sends_commit() {
        let mut operations = Vec::new();
        let mut durable = device_state();
        let result = synchronize_bound(
            "fixture",
            durable.clone(),
            true,
            |q| {
                operations.push(q["op"].clone());
                Ok(packet(8, true, "rotated"))
            },
            |s| {
                if s["frozen_revision"].is_number() {
                    return Err("VAULT_VERIFY".into());
                }
                durable = s.clone();
                Ok(())
            },
        );
        assert_eq!(result.unwrap_err(), "VAULT_VERIFY");
        assert_eq!(operations, vec![json!("credential.reclaim")]);
        assert_eq!(durable["owner"], "reclaim_pending");
        assert!(durable.get("frozen_revision").is_none());
    }

    #[test]
    fn revision_or_binding_conflicts_cannot_change_desktop_state() {
        let old = snapshot(
            "fixture",
            &device_state(),
            &packet(7, false, "latest"),
            false,
        )
        .unwrap();
        for mut bad in [
            packet(6, false, "stale"),
            packet(7, false, "fork"),
            packet(8, false, "wrong-board"),
            packet(8, false, "wrong-client"),
            packet(8, false, "wrong-lease"),
        ] {
            match bad["credentials"]["refresh_token"].as_str().unwrap() {
                "wrong-board" => bad["device_id"] = json!("another"),
                "wrong-client" => bad["credentials"]["client_id"] = json!("another"),
                "wrong-lease" => bad["transfer_id"] = json!("another"),
                _ => (),
            }
            assert!(snapshot("fixture", &old, &bad, false).is_err());
        }
        assert!(synchronize_bound(
            "fixture",
            old.clone(),
            true,
            |q| {
                assert_eq!(q["op"], "credential.backup");
                Ok(packet(7, false, "fork"))
            },
            |_| panic!("must not freeze or save a fork")
        )
        .is_err());
        let mut bad_ack = committed();
        bad_ack["frozen_revision"] = json!(3);
        let frozen = snapshot("fixture", &old, &packet(8, true, "latest"), true).unwrap();
        assert!(finish_reclaim("fixture", &frozen, &bad_ack).is_err());
    }
    #[test]
    fn conditional_backup_requires_a_verified_copy_and_exact_binding() {
        let tag = "a".repeat(64);
        let mut full = packet(7, false, "latest");
        full["backup_tag"] = json!(tag);
        let mut durable = device_state();
        synchronize_bound("fixture", durable.clone(), false, |q| {
            assert_eq!(q["check_backup"], true);
            assert!(q.get("known_tag").is_none());
            Ok(full.clone())
        }, |s| { durable = s.clone(); Ok(()) }).unwrap();
        let unchanged = json!({"id":"fixture","transfer_id":"lease-one","device_id":"board-one",
            "frozen":false,"revision":7,"backup_tag":tag,"unchanged":true});
        let check = |state: &Value, reply: Value| {
            synchronize_bound("fixture", state.clone(), false, |q| {
                assert_eq!(q["known_tag"], tag);
                assert_eq!(q["known_revision"], 7);
                Ok(reply.clone())
            }, |_| panic!("unexpected write"))
        };
        let result = check(&durable, unchanged.clone()).unwrap();
        assert_eq!(result, json!({"owner":"device","backup_revision":7}));
        for (key, value) in [("id", json!("other")), ("device_id", json!("board-two")),
            ("transfer_id", json!("other")), ("frozen", json!(true)), ("revision", json!(6)),
            ("revision", json!(8)), ("backup_tag", json!("b".repeat(64))), ("credentials", json!({}))]
        {
            let mut invalid = unchanged.clone();
            invalid[key] = value;
            assert!(check(&durable, invalid).is_err(), "{key}");
        }
        for invalid in [packet(6, false, "latest"), packet(7, false, "fork")] {
            assert_eq!(check(&durable, invalid).unwrap_err(), "CREDENTIAL_VERSION_CONFLICT");
        }
        let mut damaged = durable.clone();
        damaged["credentials"]["refresh_token"] = json!("local-change");
        assert!(known_backup(&damaged).is_none());
        let mut pending = durable.clone();
        pending["owner"] = json!("transfer_pending");
        assert!(known_backup(&pending).is_none());
        let mut deletion = durable.clone();
        deletion["device_delete_intent"] = json!("board-one");
        assert!(known_backup(&deletion).is_none());
        // An old peer can always answer with the full payload.
        synchronize_bound("fixture", durable.clone(), false, |_| Ok(packet(7, false, "latest")),
            |s| { durable = s.clone(); Ok(()) }).unwrap();
        assert!(durable.get("backup_tag").is_none());
    }

    #[test]
    fn backup_is_idempotent_leaves_refresh_on_device_and_never_exposes_tokens() {
        let mut durable = device_state();
        let done = synchronize_bound(
            "fixture",
            durable.clone(),
            false,
            |_| Ok(packet(7, false, "latest")),
            |s| {
                durable = s.clone();
                Ok(())
            },
        )
        .unwrap();
        assert_eq!(done, json!({"owner":"device","backup_revision":7}));
        synchronize_bound(
            "fixture",
            durable,
            false,
            |_| Ok(packet(7, false, "latest")),
            |_| panic!("unchanged"),
        )
        .unwrap();
        for op in [
            "credential.transfer",
            "credential.backup",
            "credential.reclaim",
            "credential.reclaim.commit",
        ] {
            assert!(front_end_request(&json!({"op":op})).is_err());
        }
    }
}
