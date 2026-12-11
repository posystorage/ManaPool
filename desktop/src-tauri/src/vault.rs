#[path = "vault_persistence.rs"]
mod persistence;
use serde_json::{json, Value};
#[path = "vault_lock.rs"]
mod vault_lock;
pub(crate) use vault_lock::AccountGuard;
pub(crate) struct StorageGuard {
    _lock: std::fs::File,
}

pub(crate) fn lock_account(id: &str) -> Result<AccountGuard, String> {
    if !valid_id(id) {
        return Err("ACCOUNT".into());
    }
    vault_lock::account(id).map_err(|_| "AUTH_BUSY".into())
}

pub(crate) fn lock_compatibility() -> Result<std::fs::File, String> {
    vault_lock::compatibility().map_err(|_| "AUTH_BUSY".into())
}

pub(crate) fn lock_registry() -> Result<std::fs::File, String> {
    vault_lock::registry().map_err(|_| "ACCOUNT_STORE_BUSY".into())
}

pub(crate) fn lock_storage() -> Result<StorageGuard, String> {
    let lock = vault_lock::storage().map_err(|_| "AUTH_BUSY")?;
    Ok(StorageGuard { _lock: lock })
}
type Draft=(String,Value,std::time::Instant,std::sync::Arc<std::sync::atomic::AtomicBool>);
static DRAFTS:std::sync::LazyLock<std::sync::Mutex<std::collections::HashMap<String,Draft>>>=std::sync::LazyLock::new(||std::sync::Mutex::new(std::collections::HashMap::new()));
pub fn discard_draft(account:&str){if let Ok(mut drafts)=DRAFTS.lock(){if let Some((_,_,_,cancelled))=drafts.remove(account){cancelled.store(true,std::sync::atomic::Ordering::Release);}}}
#[tauri::command]
pub fn credential_import_cancel(account:String){discard_draft(&account);}
pub fn valid_id(id: &str) -> bool {
    crate::accounts::valid_id(id)
}
pub fn exists(id: &str) -> Result<bool, String> {
    match entry(id)?.get_password() {
        Ok(_) => Ok(true),
        Err(keyring::Error::NoEntry) => Ok(false),
        Err(_) => Err("VAULT_LOCKED".into()),
    }
}
pub fn version(id: &str) -> Result<String, String> {
    match entry(id)?.get_password() {
        Ok(raw) => Ok(crate::engine::digest(raw.as_bytes())),
        Err(keyring::Error::NoEntry) => Ok("absent".into()),
        Err(_) => Err("VAULT_LOCKED".into()),
    }
}
fn entry(id: &str) -> Result<keyring::Entry, String> {
    if id.len() > 120 || id.is_empty() { return Err("VAULT_ID".into()); }
    keyring::Entry::new("AI Monitor", id).map_err(|_| "VAULT_UNAVAILABLE".into())
}
pub fn put(id: &str, value: &Value) -> Result<(), String> {
    lock_storage()?.put(id, value)
}
pub fn get(id: &str) -> Result<Value, String> {
    persistence::get(&persistence::Native,id)
}

impl StorageGuard {
    fn put(&self, id: &str, value: &Value) -> Result<(), String> {
        self.put_with_store(&persistence::Native, id, value)
    }

    pub(crate) fn read_atomic_setting<T: serde::de::DeserializeOwned + serde::Serialize>(
        &self,
        legacy_key: &str,
        key: &str,
        migrate: impl FnOnce(Value) -> Result<T, String>,
    ) -> Result<Option<T>, String> {
        persistence::migrate_atomic(&persistence::Native, &persistence::NativeAtomic, legacy_key, key, migrate)
    }

    pub(crate) fn put_atomic_setting(&self, key: &str, value: &impl serde::Serialize) -> Result<(), String> {
        persistence::put_atomic(&persistence::NativeAtomic, key, value)
    }

    fn put_with_store(&self, store: &impl persistence::Store, id: &str, value: &Value) -> Result<(), String> {
        persistence::archive_change(store, id, value)?;
        persistence::put(store, id, value)
    }

    pub(crate) fn remove(&self, id: &str) -> Result<(), String> {
        if id.starts_with("account:") || id.starts_with("import:") {
            persistence::remove_history(&persistence::Native, id)?;
            persistence::remove_quarantine(&persistence::Native, id)?;
        }
        persistence::remove(&persistence::Native, id)
    }

    // Older static transfers used the rotating-token state machine. Preserve
    // their device receipt while restoring independent ownership.
    pub(crate) fn account_transfer_state(&self, key: &str) -> Result<Value, String> {
        self.account_transfer_state_with_store(&persistence::Native, key)
    }

    fn account_transfer_state_with_store(&self, store: &impl persistence::Store, key: &str) -> Result<Value, String> {
        let mut record = persistence::get(store, key)?;
        if migrate_static_transfer(&mut record) {
            self.put_with_store(store, key, &record)?;
        }
        Ok(record)
    }
}

pub(crate) fn static_payload(credentials: &Value) -> Result<Value, String> {
    let has = |field: &str| credentials[field].as_str().is_some_and(|s| !s.trim().is_empty());
    if has("refresh_token") || !(has("api_key") || has("access_token")) {
        return Err("AUTH_REQUIRED".into());
    }
    let mut payload = credentials.clone();
    payload.as_object_mut().ok_or("CREDENTIAL_SCHEMA")?.remove("refresh_token");
    Ok(payload)
}

fn migrate_static_transfer(record: &mut Value) -> bool {
    if !matches!(record["owner"].as_str(), Some("desktop" | "transfer_pending")) {
        return false;
    }
    let Ok(payload) = static_payload(&record["credentials"]) else {
        return false;
    };
    let Some(device) = record["device_id"].as_str().filter(|s| !s.is_empty()).map(str::to_owned) else {
        return false;
    };
    let Some(transfer) = record["transfer_id"].as_str().filter(|s| !s.is_empty()).map(str::to_owned) else {
        return false;
    };
    let digest = crate::engine::digest(payload.to_string().as_bytes());
    let previous = record["transfer_revision"].clone();
    if !record["static_copies"].is_object() {
        record["static_copies"] = json!({});
    }
    let copies = record["static_copies"].as_object_mut().unwrap();
    copies.entry(device).or_insert_with(|| json!({
        "digest": digest, "transfer_id": transfer, "base_revision": previous,
    }));
    record["owner"] = json!("desktop");
    let fields = record.as_object_mut().unwrap();
    for key in ["device_id", "transfer_id", "transfer_revision", "transfer_path"] {
        fields.remove(key);
    }
    true
}

pub fn credentials(id: &str) -> Result<Value, String> {
    if !valid_id(id) {
        return Err("ACCOUNT".into());
    }
    crate::accounts::get(id)?;
    let mut v = get(&format!("account:{id}"))?;
    migrate_static_transfer(&mut v);
    exposed_credentials(&v)
}
fn exposed_credentials(v:&Value)->Result<Value,String>{
    let mut c = v["credentials"].clone();
    if v["owner"] != "desktop" {
        if !c.is_object() { return Err("AUTH_ACCESS_TOKEN_UNAVAILABLE_PULL_FROM_DEVICE".into()); }
        c.as_object_mut().unwrap().remove("refresh_token");
        c["refresh_owner"] = json!("device");
    }
    Ok(c)
}
fn credential_update(value:&Value,existing:Option<Value>,explicit_authorization:bool)->Result<Value,String>{
    if !value.is_object() || value.to_string().len() > 4096 {
        return Err("CREDENTIAL_SCHEMA".into());
    }
    let previous_identities=existing.as_ref().map(refresh_identities).unwrap_or_default();
    let static_copies = existing.as_ref().filter(|record| &record["credentials"] == value)
        .and_then(|record| record.get("static_copies")).cloned();
    if let Some(mut record)=existing {
        if !explicit_authorization && record["owner"]!="desktop" {
            if value.get("refresh_token").is_some() || value["access_token"]!=record["credentials"]["access_token"] || value["expires_at"]!=record["credentials"]["expires_at"] {
                return Err("AUTH_REFRESH_OWNED_BY_DEVICE".into());
            }
            let mut updated=value.clone();updated.as_object_mut().unwrap().remove("refresh_owner");
            // Pending handoff retains its recovery RT until the device confirms.
            if let Some(rt)=record["credentials"].get("refresh_token"){updated["refresh_token"]=rt.clone();}
            record["credentials"]=updated;
            return Ok(record);
        }
    }
    let mut result=json!({"owner":"desktop","credentials":value,"refresh_identities":previous_identities});
    if let Some(copies) = static_copies {
        result["static_copies"] = copies;
    }
    remember_refresh_identity(&mut result);
    Ok(result)
}
pub fn save_credentials(id: &str, value: &Value) -> Result<(), String> {
    if !valid_id(id){return Err("CREDENTIAL_SCHEMA".into());}
    let key=format!("account:{id}");
    let existing=if exists(&key)?{Some(get(&key)?)}else{None};
    put(&key,&credential_update(value,existing,false)?)
}
// Only an explicit new login or user credential import may replace refresh ownership.
pub fn save_authorization(id:&str,value:&Value)->Result<(),String>{
    save_authorization_inner(id,value,false)
}
// A completed browser login is independently issued; imported material is not.
pub fn save_browser_authorization(id:&str,value:&Value)->Result<(),String>{
    save_authorization_inner(id,value,true)
}
fn save_authorization_inner(id:&str,value:&Value,browser:bool)->Result<(),String>{
    if !valid_id(id){return Err("CREDENTIAL_SCHEMA".into());}
    let storage = lock_storage()?;
    ensure_refresh_owner(&crate::accounts::get(id)?,value,browser)?;
    let key=format!("account:{id}");
    let existing=if exists(&key)? {
        match get(&key) {
            Ok(record)=>Some(record),
            Err(error) if error=="VAULT_CHUNK" || error=="VAULT_INTEGRITY" => {
                let replacement=credential_update(value,None,true)?;
                return persistence::replace_corrupt(&persistence::Native,&key,&replacement);
            }
            Err(error)=>return Err(error),
        }
    }else{None};
    storage.put(&key,&credential_update(value,existing,true)?)
}
#[tauri::command]
pub async fn credential_import(account: String, credentials: Value, query: crate::engine::Query) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let metadata = crate::accounts::get(&account)?;
        probe_inner(metadata, ImportSource::Replacement(credentials), query, true, None)
    })
        .await.map_err(|_| "IMPORT_TASK")?
}

#[cfg(test)]
pub(crate) fn import_locked(account: String, credentials: Value) -> Result<(), String> {
    let _account = lock_account(&account)?;
    let record = crate::accounts::get(&account)?;
    let credentials=normalize_import(&record.provider, credentials)?;
    save_authorization(&account, &credentials)
}
enum ImportSource {
    Credentials(Value),
    Replacement(Value),
    Recovery(String),
}

pub fn probe(account:crate::accounts::Account, credentials:Value, query:crate::engine::Query, commit:bool,cancelled:Option<&std::sync::atomic::AtomicBool>)->Result<Value,String>{
    probe_inner(account,ImportSource::Credentials(credentials),query,commit,cancelled)
}

fn lock_recovery(fingerprint: &str) -> Result<std::fs::File, String> {
    if !recovery_key_valid(fingerprint) {
        return Err("IMPORT_RECOVERY_KEY".into());
    }
    vault_lock::recovery(fingerprint).map_err(|_| "AUTH_BUSY".into())
}

fn recovery_fingerprint(canonical: &str, legacy: &str) -> Result<String, String> {
    if canonical != legacy
        && !exists(&format!("import:{canonical}"))?
        && exists(&format!("import:{legacy}"))?
    {
        return Ok(legacy.into());
    }
    Ok(canonical.into())
}

fn lock_import_recovery(canonical: &str, legacy: &str) -> Result<(String, std::fs::File), String> {
    loop {
        let fingerprint = {
            let _storage = lock_storage()?;
            recovery_fingerprint(canonical, legacy)?
        };
        let recovery = lock_recovery(&fingerprint)?;
        let _storage = lock_storage()?;
        // The legacy entry may have been consumed or discarded while waiting
        // for its lock. Resolve the same source again before using the entry.
        if fingerprint == recovery_fingerprint(canonical, legacy)? {
            return Ok((fingerprint, recovery));
        }
    }
}

fn probe_inner(
    requested_account: crate::accounts::Account,
    source: ImportSource,
    mut query: crate::engine::Query,
    commit: bool,
    cancelled: Option<&std::sync::atomic::AtomicBool>,
) -> Result<Value, String> {
    let is_cancelled=||cancelled.is_some_and(|c|c.load(std::sync::atomic::Ordering::Acquire));
    if is_cancelled(){return Err("IMPORT_CANCELLED".into());}
    if !valid_id(&requested_account.id) {
        return Err("ACCOUNT_SCHEMA".into());
    }
    let _account = lock_account(&requested_account.id)?;
    let mut account = crate::accounts::prepare_draft(requested_account.clone())?;
    crate::engine::restrict_provider_query(&account.provider, &mut query);
    let replacing = matches!(&source, ImportSource::Replacement(_));
    if replacing {
        account = crate::accounts::get(&account.id)?;
        if account.provider != requested_account.provider { return Err("ACCOUNT_PROVIDER_IMMUTABLE".into()); }
    } else if crate::accounts::get(&account.id).is_ok() {return Err("ACCOUNT_ALREADY_EXISTS".into());}
    if query.replay.is_some(){return Err("IMPORT_REQUIRES_REAL_QUERY".into());}
    let (fingerprint, _recovery, normalized) = match source {
        ImportSource::Credentials(credentials) | ImportSource::Replacement(credentials) => {
            // Keep pre-upgrade recovery entries reachable by their original
            // input so the latest rotated credentials can still be recovered.
            let legacy = crate::engine::digest(format!("{}\0{}", account.provider, credentials).as_bytes());
            let canonical = import_fingerprint(&account.provider, &credentials);
            let normalized = normalize_import(&account.provider, credentials)?;
            // Static replacements cannot rotate a token. Do not persist an unverified
            // key, even as a recoverable import, or disturb a separate wizard draft.
            if replacing && refresh_identity(&normalized).is_none() {
                crate::provider_auth::bind_query(&account.provider, &normalized, &mut query, true)?;
                query.credentials = normalized.clone();
                if normalized.get("api_key").is_some() && !crate::engine::is_builtin_api_key_query(&account.provider, &query) {
                    return Err("IMPORT_REQUIRES_BUILTIN".into());
                }
                let (mut report, _) = crate::engine::execute(query)?;
                verify_replacement(&report)?;
                save_authorization(&account.id, &normalized)?;
                crate::accounts::decorate(&mut report, &account);
                return Ok(json!({"account":account,"report":report}));
            }
            let (fingerprint, recovery) = lock_import_recovery(&canonical, &legacy)?;
            (fingerprint, recovery, normalized)
        }
        ImportSource::Recovery(fingerprint) => {
            let recovery = lock_recovery(&fingerprint)?;
            let record = get(&format!("import:{fingerprint}"))?;
            if !recovery_account_matches(&record, &account) {
                return Err("IMPORT_RECOVERY_ACCOUNT".into());
            }
            let normalized = normalize_import(&account.provider, record["credentials"].clone())?;
            (fingerprint, recovery, normalized)
        }
    };
    if is_cancelled(){return Err("IMPORT_CANCELLED".into());}
    // A refresh token may rotate even if the following quota request fails.
    // Recover by the original import fingerprint, never by account display name.
    // Cancellation discards only the in-memory session; reimporting the same
    // source resumes its durable, OS-vault-protected latest credentials.
    let recovery_key=format!("import:{fingerprint}");
    let recovered = {
        let storage = lock_storage()?;
        ensure_refresh_owner(&account, &normalized, false)?;
        let recovered = if exists(&recovery_key)? {
            recover_import_credentials(&get(&recovery_key)?["credentials"], &normalized)?
        } else {
            normalized
        };
        ensure_refresh_owner(&account, &recovered, false)?;
        crate::provider_auth::bind_query(&account.provider, &recovered, &mut query, true)?;
        register_import(&storage, &recovery_key, &account, &recovered, &query.hosts)?;
        recovered
    };
    let token={
        let mut drafts=DRAFTS.lock().map_err(|_|"AUTH_BUSY")?;
        drafts.retain(|_,(_,_,at,_)|at.elapsed()<std::time::Duration::from_secs(600));
        if drafts.len()>=100&&!drafts.contains_key(&account.id){return Err("IMPORT_DRAFT_LIMIT".into());}
        if !drafts.get(&account.id).is_some_and(|(digest,_,_,_)|digest==&fingerprint){
            drafts.insert(account.id.clone(),(fingerprint.clone(),recovered.clone(),std::time::Instant::now(),std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false))));
        }
        let (_,c,_,token)=drafts.get_mut(&account.id).unwrap();
        // The durable record may be newer than memory when a refresh succeeded
        // but the subsequent query returned an engine error.
        *c=recovered;query.credentials=c.clone();token.clone()
    };
    let (mut report,updated)=crate::engine::execute_owned(query,Some(recovery_key.clone()))?;
    if is_cancelled()||token.load(std::sync::atomic::Ordering::Acquire){return Err("IMPORT_CANCELLED".into());}
    DRAFTS.lock().map_err(|_|"AUTH_BUSY")?.insert(account.id.clone(),(fingerprint,updated.clone(),std::time::Instant::now(),token.clone()));
    if commit {
        if replacing { verify_replacement(&report)?; }
        if report["ok"]!=true || report["data"].is_null(){return Err("IMPORT_QUERY_FAILED".into());}
        let storage = lock_storage()?;
        if is_cancelled() || token.load(std::sync::atomic::Ordering::Acquire) {
            return Err("IMPORT_CANCELLED".into());
        }
        ensure_refresh_owner(&account,&updated,false)?;
        let key = format!("account:{}", account.id);
        let previous = if replacing && exists(&key)? { Some(get(&key)?) } else { None };
        let mut saved = credential_update(&updated, previous, replacing)?;
        let mut identities = refresh_identities(&saved);
        for identity in refresh_identities(&get(&recovery_key)?) {
            if !identities.contains(&identity) { identities.push(identity); }
        }
        saved["refresh_identities"] = json!(identities);
        remember_refresh_identity(&mut saved);
        if !replacing { persistence::copy_history(&persistence::Native, &recovery_key, &key)?; }
        storage.put(&key, &saved)?;
        if !replacing {
            account = match crate::accounts::save_with_storage(requested_account, &storage) {
                Ok(saved) => saved,
                Err(error) => {
                    let _ = storage.remove(&key);
                    return Err(error);
                }
            };
        }
        discard_draft(&account.id);
        let _ = storage.remove(&recovery_key);
        if let Ok(mut index) = pending_keys() {
            index.retain(|key| key != &recovery_key);
            let _ = storage.put("import-pending", &json!(index));
        }
    }
    crate::accounts::decorate(&mut report, &account);
    Ok(json!({"account":account,"report":report}))
}
fn verify_replacement(report: &Value) -> Result<(), String> {
    if report["ok"] != true || !report["data"].is_object() || report["data"]["valid"] == false {
        return Err("IMPORT_QUERY_FAILED".into());
    }
    Ok(())
}

#[test]
fn only_successful_live_data_can_replace_saved_credentials() {
    for report in [json!({"ok":false}), json!({"ok":true}), json!({"ok":true,"data":{"valid":false}})] {
        assert_eq!(verify_replacement(&report).unwrap_err(), "IMPORT_QUERY_FAILED");
    }
    assert!(verify_replacement(&json!({"ok":true,"data":{"metrics":[{"tag":"used","value":0}]}})).is_ok());
}
fn pending_keys()->Result<Vec<String>,String>{
    if !exists("import-pending")?{return Ok(Vec::new());}
    serde_json::from_value(get("import-pending")?).map_err(|_|"IMPORT_RECOVERY_INDEX".into())
}
fn register_import(storage:&StorageGuard,key:&str,account:&crate::accounts::Account,credentials:&Value,hosts:&[String])->Result<(),String>{
    let mut keys=pending_keys()?;
    if !keys.iter().any(|k|k==key){if keys.len()>=100{return Err("IMPORT_RECOVERY_LIMIT".into());}keys.push(key.into());}
    let identities=if exists(key)? {refresh_identities(&get(key)?)}else{Vec::new()};
    let mut record=json!({"account":account,"credentials":credentials,"hosts":hosts,"refresh_identities":identities});
    remember_refresh_identity(&mut record);
    storage.put(key,&record)?;
    storage.put("import-pending",&json!(keys))
}
pub fn commit_import_credentials(key:&str,credentials:&Value)->Result<(),String>{
    let mut record=get(key)?;
    if record["account"].is_null(){return Err("IMPORT_RECOVERY_RECORD".into());}
    update_import_credentials(&mut record,credentials);put(key,&record)
}
fn update_import_credentials(record:&mut Value,credentials:&Value){
    remember_refresh_identity(record);
    record["credentials"]=credentials.clone();remember_refresh_identity(record);
}
#[tauri::command]
pub fn credential_import_pending()->Result<Value,String>{
    let _compatibility = lock_compatibility()?;
    let _storage = lock_storage()?;
    let mut result=Vec::new();
    for key in pending_keys()? {
        if let Ok(record)=get(&key){
            if record["account"]["id"].as_str().is_some_and(|id|crate::accounts::get(id).is_err()){
                result.push(pending_import_view(&key,&record));
            }
        }
    }
    Ok(json!(result))
}
fn pending_import_view(key:&str,record:&Value)->Value{
    let base=record["credentials"]["base_url"].as_str().and_then(|s|reqwest::Url::parse(s).ok()).filter(|u|u.scheme()=="https").map(|u|u.origin().ascii_serialization());
    json!({"key":key.trim_start_matches("import:"),"account":record["account"],"hosts":record["hosts"],"base_url":base})
}
fn recovery_key_valid(key:&str)->bool{key.len()==64&&key.bytes().all(|b|b.is_ascii_hexdigit())}
fn recovery_account_matches(record:&Value,account:&crate::accounts::Account)->bool{record["account"]["id"]==account.id&&record["account"]["provider"]==account.provider}
#[tauri::command]
pub async fn credential_import_discard(key: String) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || discard_import(key))
        .await.map_err(|_| "IMPORT_TASK")?
}

fn discard_import(key: String) -> Result<(), String> {
    let _compatibility = lock_compatibility()?;
    let _recovery = lock_recovery(&key)?;
    let storage = lock_storage()?;
    let key = format!("import:{key}");
    storage.remove(&key)?;
    let mut keys = pending_keys()?;
    keys.retain(|k| k != &key);
    storage.put("import-pending", &json!(keys))
}
#[tauri::command]
pub async fn credential_import_resume(key:String,account:crate::accounts::Account,query:crate::engine::Query,commit:Option<bool>)->Result<Value,String>{
    tauri::async_runtime::spawn_blocking(move || {
        probe_inner(account, ImportSource::Recovery(key), query, commit.unwrap_or(false), None)
    }).await.map_err(|_|"IMPORT_TASK")?
}
#[tauri::command]
pub async fn credential_import_probe(account:crate::accounts::Account,credentials:Value,query:crate::engine::Query,commit:Option<bool>)->Result<Value,String>{
    tauri::async_runtime::spawn_blocking(move || {
        probe(account, credentials, query, commit.unwrap_or(false), None)
    }).await.map_err(|_|"IMPORT_TASK")?
}
pub fn validate_import(provider: &str, c: &Value) -> Result<(), String> {
    let nonempty = |key: &str| c[key].as_str().is_some_and(|s| !s.trim().is_empty());
    let valid = if matches!(provider, "deepseek" | "newapi" | "sub2api" | "kimi-code" | "kimi-api" | "glm-coding-plan" | "openai-usage") {
        nonempty("api_key") && c.get("access_token").is_none() && c.get("refresh_token").is_none()
    } else {
        crate::accounts::valid_provider(provider) && (nonempty("access_token") || nonempty("refresh_token")) && c.get("api_key").is_none()
    };
    if !valid { return Err("AUTH_METHOD_MISMATCH".into()); }
    Ok(())
}
#[tauri::command]
pub async fn credential_status(account: String) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || credential_status_locked(&account))
        .await.map_err(|_| "AUTH_STATUS_TASK")?
}
fn credential_status_locked(account: &str) -> Result<Value, String> {
    credential_status_with_store(account, &persistence::Native)
}

fn credential_status_with_store(account: &str, store: &impl persistence::Store) -> Result<Value, String> {
    if !valid_id(account) {
        return Err("ACCOUNT_NOT_FOUND".into());
    }
    let _account = lock_account(account)?;
    let metadata = crate::accounts::get(account)?;
    let storage = lock_storage()?;
    let key = format!("account:{account}");
    if store.read(&key)?.is_none() {
        let history=persistence::history_metadata(store,&key)?;
        let count=history.as_array().map_or(0,Vec::len);
        let quarantine_count=persistence::quarantine_count(store,&key)?;
        return Ok(json!({"state":"missing","approval_version":"absent","has_refresh_token":false,"has_access_token":false,"has_api_key":false,"refresh_history":history,"backup_count":count,"backup_revision":null,"quarantine_count":quarantine_count}));
    }
    let v = storage.account_transfer_state_with_store(store, &key)?;
    let history=persistence::account_history(store,&key,&v)?;
    let backup_count=history.as_array().map_or(0,Vec::len);
    let quarantine_count=persistence::quarantine_count(store,&key)?;
    let provider = metadata.provider.as_str();
    let hosts = crate::provider_auth::supported(provider)
        .then(|| crate::provider_auth::device_hosts(provider, &v["credentials"]));
    let status_error = |access| {
        if !matches!(v["owner"].as_str(), Some("desktop" | "transfer_pending")) { return None; }
        if matches!(&hosts, Some(Err(_))) { return Some("DEVICE_PROVIDER_BINDING".to_owned()); }
        crate::credential_device::delivery_payload(provider, &v["credentials"], access).err()
    };
    Ok(
        json!({"approval_version":crate::credential_device::approval_version(&v),
               "device_hosts":hosts.as_ref().and_then(|h|h.as_ref().ok()),
               "delivery_error":status_error(false), "access_error":status_error(true),
               "owner":v["owner"],"device_id":v["device_id"],"device_refresh_bound":device_refresh_bound(&v),"refresh_owner":if v["owner"]=="desktop" {"desktop"}else{"device"},"expires_at":v["credentials"]["expires_at"],"has_refresh_token":v["owner"]=="desktop" && v["credentials"]["refresh_token"].is_string(),"has_backup_refresh_token":v["owner"]!="desktop" && v["credentials"]["refresh_token"].is_string(),"has_access_token":v["credentials"]["access_token"].is_string(),"has_api_key":v["credentials"]["api_key"].is_string(),"refresh_history":history,"backup_count":backup_count,"backup_revision":v["backup_revision"],"quarantine_count":quarantine_count}),
    )
}
#[tauri::command]
pub async fn credential_options(account: String, options: Value) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || options_locked(account, options))
        .await.map_err(|_| "AUTH_OPTIONS_TASK")?
}

fn options_locked(account: String, options: Value) -> Result<(), String> {
    let _account = lock_account(&account)?;
    crate::accounts::get(&account)?;
    let mut record=get(&format!("account:{account}"))?;
    let mut c = record["credentials"].clone();
    if !c.is_object(){return Err("CREDENTIAL_SCHEMA".into());}
    for (k, v) in options.as_object().ok_or("OPTIONS")? {
        if !matches!(
            k.as_str(),
            "currency" | "account_id" | "window" | "project_id" | "model_id"
        ) || !v.is_string()
            || v.as_str().unwrap().len() > 200
        {
            return Err("OPTIONS".into());
        }
        c[k] = v.clone();
    }
    c.as_object_mut().unwrap().remove("refresh_owner");
    record["credentials"]=c;
    put(&format!("account:{account}"),&record)
}
pub fn normalize_import(provider:&str, mut c:Value)->Result<Value,String>{
    if crate::provider_auth::supported(provider){return crate::provider_auth::normalize(provider,c);}
    validate_import(provider,&c)?;
    if c["refresh_token"].as_str().is_some_and(|s| !s.is_empty()) {
        if c["client_id"].as_str().is_none_or(|s| s.is_empty()) {
            let id=match provider {"codex"=>"app_EMoamEEZ73f0CkXaXp7hrann","claude"=>"9d1c250a-e61b-44d9-88ed-5944d1962f5e","antigravity"=>return Err("GOOGLE_REFRESH_CLIENT_REQUIRED".into()),_=>return Err("AUTH_METHOD_MISMATCH".into())};
            c["client_id"]=json!(id);
        }
        if c["token_url"].as_str().is_none_or(|s| s.is_empty()) {
            c["token_url"]=json!(match provider {"codex"=>"https://auth.openai.com/oauth/token","claude"=>"https://platform.claude.com/v1/oauth/token","antigravity"=>"https://oauth2.googleapis.com/token",_=>return Err("AUTH_METHOD_MISMATCH".into())});
        }
    }
    Ok(c)
}
fn import_fingerprint(provider:&str, credentials:&Value)->String {
    if let Some(identity)=refresh_identity(credentials){return crate::engine::digest(format!("{provider}\0refresh\0{identity}").as_bytes());}
    crate::engine::digest(format!("{provider}\0{credentials}").as_bytes())
}
fn refresh_identity(credentials:&Value)->Option<String>{
    credentials["refresh_token"].as_str().filter(|token|!token.trim().is_empty()).map(|token|crate::engine::digest(token.as_bytes()))
}
fn recover_import_credentials(latest:&Value,input:&Value)->Result<Value,String>{
    // Changing these fields could route the latest protected token to another
    // identity/client. Service settings are deliberately separate from them.
    for field in ["account_id","project_id","client_id","client_secret","token_url","token_endpoint","region","runtime_region","auth_region","idc_region","login_host","login_region","store_region","ai_region","auth_method","profile_arn","uid","enterprise_id","tenant_id","domain","issuer","start_url","provider","product","device_id"] {
        if input.get(field).is_some() && input.get(field)!=latest.get(field){return Err("IMPORT_REFRESH_BINDING_CHANGED".into());}
    }
    let mut result=latest.clone();
    for field in ["base_url","data_source"] {if let Some(value)=input.get(field){result[field]=value.clone();}}
    Ok(result)
}
fn refresh_identities(record:&Value)->Vec<String>{
    let mut identities:Vec<String>=record["refresh_identities"].as_array().into_iter().flatten().filter_map(|v|v.as_str().map(str::to_owned)).collect();
    if let Some(identity)=refresh_identity(&record["credentials"]){if !identities.contains(&identity){identities.push(identity);}}
    // Keep the original export identity and a bounded recent rotation window.
    // Never grow OS credential-store records on every automatic refresh.
    if identities.len()>16{identities.drain(1..identities.len()-15);}
    identities
}
fn remember_refresh_identity(record:&mut Value){record["refresh_identities"]=json!(refresh_identities(record));}
pub(crate) fn device_refresh_bound(record: &Value) -> bool {
    let owns_handoff = match record["owner"].as_str() {
        Some("device" | "reclaim_pending") => true,
        Some("transfer_pending") => refresh_identity(&record["credentials"]).is_some(),
        _ => false,
    };
    owns_handoff
        && record["device_id"].as_str().is_some_and(|id| !id.is_empty())
        && record["transfer_id"]
            .as_str()
            .is_some_and(|id| !id.is_empty() && id.len() <= 64)
}
pub(crate) fn completed_transfer_record(state:&Value)->Result<Value,String>{
    let retained=state["credentials"].clone();
    let oauth=refresh_identity(&retained).is_some();
    if !retained.is_object() { return Err("CREDENTIAL_SCHEMA".into()); }
    Ok(json!({"owner":if oauth{"device"}else{"desktop"},"credentials":retained,
        "transfer_id":state["transfer_id"],"device_id":state["device_id"],"refresh_identities":refresh_identities(state)}))
}
fn refresh_conflict(account:&crate::accounts::Account,identity:&str,owner_id:&str,provider:&str,record:&Value)->bool{
    account.id!=owner_id && account.provider==provider && refresh_identities(record).iter().any(|value|value==identity)
}
// Import and authorization callers hold storage across this check and the following write.
// A pending owner must be resumed through its original draft, never forked by
// editing an account route, display name, access token, or source configuration.
fn same_account_owned_conflict(record:&Value,identity:&str,history_match:bool)->bool{
    matches!(record["owner"].as_str(),Some("device"|"transfer_pending"|"reclaim_pending")) &&
        (history_match || refresh_identities(record).iter().any(|value|value==identity))
}
fn ensure_refresh_owner(account:&crate::accounts::Account,credentials:&Value,browser:bool)->Result<(),String>{
    let Some(identity)=refresh_identity(credentials) else{return Ok(());};
    for owner in crate::accounts::list()? {
        if owner.provider!=account.provider{continue;}
        let key=format!("account:{}",owner.id);
        if !exists(&key)? { continue; }
        let history_match=persistence::history_contains(&persistence::Native,&key,&identity)?;
        let record=match get(&key){
            Ok(record)=>record,
            Err(error) if owner.id==account.id && (error=="VAULT_CHUNK" || error=="VAULT_INTEGRITY")=>{
                let previous=match persistence::inspect_previous(&persistence::Native,&key){
                    Ok(value)=>value,
                    Err(e) if e=="VAULT_CHUNK" || e=="VAULT_INTEGRITY"=>None,
                    Err(e)=>return Err(e),
                };
                if history_match || previous.as_ref().is_some_and(|r|refresh_identities(r).contains(&identity)) {
                    return Err("AUTH_REFRESH_OWNED_BY_DEVICE".into());
                }
                if browser {continue;} else {return Err("AUTH_OWNERSHIP_UNVERIFIABLE".into());}
            }
            Err(error)=>return Err(error),
        };
        if owner.id==account.id {
            if same_account_owned_conflict(&record,&identity,history_match){return Err("AUTH_REFRESH_OWNED_BY_DEVICE".into());}
        } else if history_match || refresh_conflict(account,&identity,&owner.id,&owner.provider,&record) {
            return Err("IMPORT_REFRESH_ALREADY_OWNED".into());
        }
    }
    for key in pending_keys()? {
        if !exists(&key)?{continue;}
        let record=get(&key)?;
        let owner=record["account"]["id"].as_str().ok_or("IMPORT_RECOVERY_RECORD")?;
        let provider=record["account"]["provider"].as_str().ok_or("IMPORT_RECOVERY_RECORD")?;
        let history_match=persistence::history_contains(&persistence::Native,&key,&identity)?;
        if account.id!=owner && account.provider==provider && (history_match || refresh_conflict(account,&identity,owner,provider,&record)) {return Err("IMPORT_REFRESH_PENDING_RECOVERY".into());}
    }
    Ok(())
}
#[cfg(test)]mod tests{use super::*;
 #[test]
 fn migrate_static_receipt_once_without_changing_oauth_owner() {
     let mut state = json!({"owner":"transfer_pending","device_id":"board-one",
         "transfer_id":"static-copy","transfer_revision":3,"credentials":{"api_key":"synthetic"},
         "refresh_identities":["old-fingerprint"]});
     assert!(migrate_static_transfer(&mut state));
     assert_eq!(state["owner"], "desktop");
     assert_eq!(state["credentials"]["api_key"], "synthetic");
     assert_eq!(state["refresh_identities"], json!(["old-fingerprint"]));
     assert_eq!(state["static_copies"]["board-one"]["transfer_id"], "static-copy");
     assert_eq!(state["static_copies"]["board-one"]["base_revision"], 3);
     assert!(!migrate_static_transfer(&mut state));
     let blank_rt = json!({"access_token":"fixture","refresh_token":" "});
     assert_eq!(static_payload(&blank_rt).unwrap(), json!({"access_token":"fixture"}));

     let mut oauth = json!({"owner":"transfer_pending","device_id":"board-one",
         "transfer_id":"oauth-handoff","transfer_revision":3,"credentials":{"refresh_token":"synthetic"}});
     let original = oauth.clone();
     assert!(!migrate_static_transfer(&mut oauth));
     assert_eq!(oauth, original);
 }
 #[test]fn device_owned_same_account_rejects_current_and_historical_refresh_identity(){
   let current=json!({"refresh_token":"synthetic-owned"});
   let old=json!({"refresh_token":"synthetic-old"});
   let other=json!({"refresh_token":"synthetic-independent"});
   let owned=refresh_identity(&current).unwrap();let older=refresh_identity(&old).unwrap();let independent=refresh_identity(&other).unwrap();
   for owner in ["device","transfer_pending","reclaim_pending"] {
     let record=json!({"owner":owner,"credentials":current,"refresh_identities":[older]});
     assert!(same_account_owned_conflict(&record,&owned,false));
     assert!(same_account_owned_conflict(&record,&older,false));
     assert!(same_account_owned_conflict(&record,&independent,true));
     assert!(!same_account_owned_conflict(&record,&independent,false));
   }
   let desktop=json!({"owner":"desktop","credentials":current});
   assert!(!same_account_owned_conflict(&desktop,&owned,true));
 }
 #[test]fn device_transfer_keeps_refresh_token_as_protected_backup(){
   let state=json!({"owner":"transfer_pending","credentials":{"refresh_token":"synthetic-transfer","access_token":"synthetic-access"},"transfer_id":"transfer","device_id":"device"});
   let result=completed_transfer_record(&state).unwrap();
   assert_eq!(result["owner"],"device");assert_eq!(result["credentials"]["refresh_token"],"synthetic-transfer");
   let exposed=exposed_credentials(&result).unwrap();assert!(exposed.get("refresh_token").is_none());assert_eq!(exposed["refresh_owner"],"device");
   assert!(refresh_identities(&result).contains(&refresh_identity(&state["credentials"]).unwrap()));
 }
 #[test]fn recovery_metadata_never_returns_tokens_and_rejects_other_account_or_provider(){
   let account=crate::accounts::Account{id:"acc_synthetic".into(),provider:"codex".into(),account_name:"Synthetic".into(),remark:String::new(),enabled:true,deploy_enabled:true,hide_name_on_device:false};
   let record=json!({"account":account,"hosts":["example.test"],"credentials":{"access_token":"secret-access","refresh_token":"secret-refresh","base_url":"https://secret-user:secret-password@example.test/private?token=secret-query"}});
   let view=pending_import_view("import:test",&record).to_string();assert!(!view.contains("secret"));assert!(!view.contains("credentials"));assert!(view.contains("https://example.test"));
   assert!(recovery_account_matches(&record,&account));let mut other=account.clone();other.provider="claude".into();assert!(!recovery_account_matches(&record,&other));other=account.clone();other.id="acc_other".into();assert!(!recovery_account_matches(&record,&other));
   assert!(recovery_key_valid(&"a".repeat(64)));assert!(!recovery_key_valid("../account:secret"));assert!(!recovery_key_valid(&"x".repeat(64)));
 }
 #[test]fn import_recovery_is_scoped_to_provider_and_original_source(){
   let source=json!({"refresh_token":"synthetic-original"});
   assert_eq!(import_fingerprint("codex",&source),import_fingerprint("codex",&source));
   assert_ne!(import_fingerprint("codex",&source),import_fingerprint("claude",&source));
   assert_ne!(import_fingerprint("codex",&source),import_fingerprint("codex",&json!({"refresh_token":"synthetic-rotated"})));
   assert_eq!(import_fingerprint("codex",&source),import_fingerprint("codex",&json!({"refresh_token":"synthetic-original","account_id":"different-route","base_url":"https://corrected.example","data_source":"claude","name":"Renamed"})));
 }
 #[test]fn refresh_recovery_keeps_rotation_and_applies_service_corrections(){
   let latest=json!({"refresh_token":"rotated-synthetic","access_token":"latest-access","client_id":"client","account_id":"identity-a","base_url":"https://old.example","data_source":"codex"});
   let retry=json!({"refresh_token":"original-synthetic","access_token":"stale-access","client_id":"client","account_id":"identity-a","base_url":"https://corrected.example","data_source":"claude"});
   let result=recover_import_credentials(&latest,&retry).unwrap();
   assert_eq!(result["refresh_token"],"rotated-synthetic");assert_eq!(result["access_token"],"latest-access");
   assert_eq!(result["base_url"],"https://corrected.example");assert_eq!(result["data_source"],"claude");
   let mut other=retry.clone();other["account_id"]=json!("identity-b");assert_eq!(recover_import_credentials(&latest,&other).unwrap_err(),"IMPORT_REFRESH_BINDING_CHANGED");
 }
 #[test]fn refresh_ownership_includes_original_and_rotated_tokens_across_routes(){
   let account=crate::accounts::Account{id:"acc_synthetic".into(),provider:"codex".into(),account_name:"Synthetic".into(),remark:String::new(),enabled:true,deploy_enabled:true,hide_name_on_device:false};
   let original=json!({"refresh_token":"original-synthetic"});
   let mut pending=json!({"credentials":original});remember_refresh_identity(&mut pending);
   pending["credentials"]=json!({"refresh_token":"rotated-synthetic","account_id":"route-a"});remember_refresh_identity(&mut pending);
   for token in ["original-synthetic","rotated-synthetic"] {
      let identity=refresh_identity(&json!({"refresh_token":token,"account_id":"route-b"})).unwrap();
      assert!(refresh_conflict(&account,&identity,"acc_other","codex",&pending));
      assert!(!refresh_conflict(&account,&identity,"acc_synthetic","codex",&pending));
      assert!(!refresh_conflict(&account,&identity,"acc_other","claude",&pending));
   }
   pending["owner"]=json!("desktop");
   let saved=credential_update(&json!({"refresh_token":"third-synthetic"}),Some(pending),false).unwrap();
   assert_eq!(refresh_identities(&saved).len(),3);
   assert!(!saved["refresh_identities"].to_string().contains("synthetic"));
 }
 #[test]fn refresh_aliases_remain_bounded_and_keep_the_original_export(){
   let mut record=json!({"credentials":{"refresh_token":"original-synthetic"}});remember_refresh_identity(&mut record);
   for n in 0..100 {record["credentials"]=json!({"refresh_token":format!("rotation-synthetic-{n}")});remember_refresh_identity(&mut record);}
   let aliases=refresh_identities(&record);assert_eq!(aliases.len(),16);
   assert_eq!(aliases.first(),refresh_identity(&json!({"refresh_token":"original-synthetic"})).as_ref());
   assert!(aliases.contains(&refresh_identity(&json!({"refresh_token":"rotation-synthetic-99"})).unwrap()));
   assert!(record.to_string().len()<2048);
 }
 #[test]fn refresh_saved_before_query_failure_is_authoritative_on_retry(){
   let old=json!({"refresh_token":"old-synthetic","access_token":"old-access","client_id":"client","base_url":"https://old.example"});
   let mut durable=json!({"credentials":old});
   // The engine persists refresh credentials before a later quota/network error;
   // the in-memory draft still contains the previous credentials at that point.
   update_import_credentials(&mut durable,&json!({"refresh_token":"new-synthetic","access_token":"new-access","client_id":"client","base_url":"https://old.example"}));
   let mut retry=old.clone();retry["base_url"]=json!("https://corrected.example");
   let recovered=recover_import_credentials(&durable["credentials"],&retry).unwrap();
   assert_eq!(recovered["refresh_token"],"new-synthetic");assert_eq!(recovered["access_token"],"new-access");
   assert_eq!(recovered["base_url"],"https://corrected.example");
   assert!(refresh_identities(&durable).contains(&refresh_identity(&old).unwrap()));
 }
 #[test]fn only_explicit_reauthorization_can_replace_device_refresh_ownership(){
   let device=json!({"owner":"device","device_id":"device-a","credentials":{"access_token":"old-at","expires_at":100,"client_id":"client"}});
   let metadata=json!({"access_token":"old-at","expires_at":100,"client_id":"client","project_id":"discovered","refresh_owner":"device"});
   let updated=credential_update(&metadata,Some(device.clone()),false).unwrap();assert_eq!(updated["owner"],"device");assert_eq!(updated["device_id"],"device-a");assert_eq!(updated["credentials"]["project_id"],"discovered");assert!(updated["credentials"].get("refresh_owner").is_none());
   let login=json!({"access_token":"new-at","refresh_token":"new-rt","expires_at":200});
   assert!(credential_update(&login,Some(device.clone()),false).is_err());
   assert!(credential_update(&json!({"access_token":"new-at","expires_at":100}),Some(device.clone()),false).is_err());
   let authenticated=credential_update(&login,Some(device),true).unwrap();assert_eq!(authenticated["owner"],"desktop");assert_eq!(authenticated["credentials"]["refresh_token"],"new-rt");assert!(authenticated.get("device_id").is_none());
   let pending=json!({"owner":"transfer_pending","transfer_id":"pending-id","credentials":{"access_token":"old-at","refresh_token":"recovery-rt","expires_at":100}});
   let retained=credential_update(&metadata,Some(pending.clone()),false).unwrap();assert_eq!(retained["credentials"]["refresh_token"],"recovery-rt");assert_eq!(retained["transfer_id"],"pending-id");
   assert_eq!(credential_update(&login,Some(pending),true).unwrap()["owner"],"desktop");
 }
 #[test] fn import_accepts_access_or_refresh_and_requires_google_client_provenance(){
 for p in ["codex","claude"] {
   let c=normalize_import(p,json!({"refresh_token":"RT"})).unwrap();assert!(c["client_id"].is_string());assert!(c["token_url"].is_string());assert!(c.get("access_token").is_none());
   assert!(normalize_import(p,json!({"access_token":"AT"})).is_ok());
   assert!(normalize_import(p,json!({"access_token":" ","refresh_token":""})).is_err());
 }
 assert_eq!(normalize_import("antigravity",json!({"refresh_token":"RT"})).unwrap_err(),"GOOGLE_REFRESH_CLIENT_REQUIRED");
 assert!(normalize_import("antigravity",json!({"refresh_token":"RT","client_id":"explicit-google-client","client_secret":"explicit-secret"})).is_ok());
 for p in ["newapi","sub2api"]{assert!(normalize_import(p,json!({"api_key":"KEY","base_url":"https://example.com"})).is_ok());assert!(normalize_import(p,json!({"refresh_token":"RT"})).is_err());}
 }
 #[test] fn provider_authentication_is_not_interchangeable(){
 assert!(validate_import("deepseek",&json!({"api_key":"test"})).is_ok());
 assert!(validate_import("deepseek",&json!({"access_token":"test"})).is_err());
 for p in ["codex","claude","antigravity"] {assert!(validate_import(p,&json!({"access_token":"test"})).is_ok());assert!(validate_import(p,&json!({"api_key":"test"})).is_err());}
 }
 #[test]#[ignore="Uses isolated synthetic entries in the actual OS credential store"]
 fn native_vault_large_round_trip() {
    let id = format!("test:{:016x}", rand::random::<u64>());
    let first = json!({"marker":"凭据测试","value":"X".repeat(3500)});
    put(&id, &first).unwrap();
    let result = get(&id);
    let second = json!({"marker":"replaced","value":"Y".repeat(3000)});
    put(&id, &second).unwrap();
    let next = get(&id);
    lock_storage().unwrap().remove(&id).unwrap();
    assert_eq!(result.unwrap(), first);
    assert_eq!(next.unwrap(), second);
 }
}
