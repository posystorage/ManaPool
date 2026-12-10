use serde::{Deserialize, Serialize};
use std::{
    fs,
    io::Write,
    path::{Path, PathBuf},
};

pub fn valid_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 48
        && id
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}
pub fn valid_provider(p: &str) -> bool {
    device_provider(p) || p == "openai-usage" || crate::provider_auth::supported(p)
}
pub fn device_provider(p: &str) -> bool {
    matches!(p, "deepseek" | "codex" | "claude" | "antigravity" | "newapi" | "sub2api" | "kimi-code" | "kimi-api" | "glm-coding-plan")
}
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct Account {
    pub id: String,
    pub provider: String,
    pub account_name: String,
    #[serde(default)]
    pub remark: String,
    #[serde(default = "enabled")]
    pub enabled: bool,
    #[serde(default = "enabled")]
    pub deploy_enabled: bool,
    #[serde(default)]
    pub hide_name_on_device: bool,
}
fn enabled() -> bool {
    true
}
impl Account {
    pub fn validate(&self) -> Result<(), String> {
        if !valid_id(&self.id)
            || !valid_provider(&self.provider)
            || self.account_name.trim().is_empty()
            || self.account_name.len() > 192
            || self.remark.len() > 192
            || self
                .account_name
                .chars()
                .chain(self.remark.chars())
                .any(char::is_control)
        {
            return Err("ACCOUNT_SCHEMA".into());
        }
        Ok(())
    }
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Registry {
    schema: u32,
    accounts: Vec<Account>,
}

fn file() -> Result<PathBuf, String> {
    let directory = crate::app_data::directory().ok_or("ACCOUNT_STORE_NOT_READY")?;
    let path = directory.join("accounts.v2.json");
    migrate_registry(directory, &path)?;
    Ok(path)
}

fn migrate_registry(directory: &Path, path: &Path) -> Result<(), String> {
    if path.exists() || path.with_extension("bak").exists() {
        return Ok(());
    }
    let old = directory.join("accounts.json");
    let backup = old.with_extension("bak");
    let records = if old.exists() || backup.exists() {
        decode_legacy(&old).or_else(|_| decode_legacy(&backup))
            .map_err(|_| "ACCOUNT_STORE_CORRUPT_PRESERVED")?
    } else {
        Vec::new()
    };
    write_at(path, &records)
}

fn read_registry_bytes(path: &Path) -> Result<Vec<u8>, String> {
    let bytes = fs::read(path).map_err(|_| "ACCOUNT_READ")?;
    if bytes.len() > 1024 * 1024 {
        return Err("ACCOUNT_LIMIT".into());
    }
    Ok(bytes)
}

fn decode_legacy(path: &Path) -> Result<Vec<Account>, String> {
    let bytes = read_registry_bytes(path)?;
    let records = serde_json::from_slice(&bytes).map_err(|_| "ACCOUNT_FORMAT")?;
    validate_registry(records)
}

fn decode(path: &Path) -> Result<Vec<Account>, String> {
    let bytes = read_registry_bytes(path)?;
    let registry: Registry = serde_json::from_slice(&bytes).map_err(|_| "ACCOUNT_FORMAT")?;
    if registry.schema != 2 { return Err("ACCOUNT_FORMAT".into()); }
    validate_registry(registry.accounts)
}

fn validate_registry(records: Vec<Account>) -> Result<Vec<Account>, String> {
    let mut ids = std::collections::HashSet::new();
    for a in &records {
        a.validate()?;
        if !ids.insert(&a.id) {
            return Err("ACCOUNT_DUPLICATE".into());
        }
    }
    if records.len() > 256 {
        return Err("ACCOUNT_LIMIT".into());
    }
    Ok(records)
}
fn load_at(path: &Path) -> Result<Vec<Account>, String> {
    let backup = path.with_extension("bak");
    if !path.exists() && !backup.exists() {
        return Ok(Vec::new());
    }
    decode(path)
        .or_else(|_| decode(&backup))
        .map_err(|_| "ACCOUNT_STORE_CORRUPT_PRESERVED".into())
}
fn write_at(path: &Path, records: &[Account]) -> Result<(), String> {
    fs::create_dir_all(path.parent().ok_or("ACCOUNT_PATH")?).map_err(|_| "ACCOUNT_DIRECTORY")?;
    let temporary = path.with_extension("tmp");
    let backup = path.with_extension("bak");
    let bytes = serde_json::to_vec_pretty(&serde_json::json!({"schema":2, "accounts":records})).map_err(|_| "ACCOUNT_FORMAT")?;
    let mut f = fs::File::create(&temporary).map_err(|_| "ACCOUNT_WRITE")?;
    f.write_all(&bytes)
        .and_then(|_| f.sync_all())
        .map_err(|_| "ACCOUNT_WRITE")?;
    drop(f);
    decode(&temporary)?;
    if path.exists() {
        if decode(path).is_ok() {
            fs::copy(path, &backup).map_err(|_| "ACCOUNT_BACKUP")?;
        }
        fs::remove_file(path).map_err(|_| "ACCOUNT_REPLACE")?;
    }
    if fs::rename(&temporary, path).is_err() {
        if backup.exists() {
            let _ = fs::copy(&backup, path);
        }
        return Err("ACCOUNT_REPLACE".into());
    }
    Ok(())
}
pub fn get(id: &str) -> Result<Account, String> {
    list()?
        .into_iter()
        .find(|a| a.id == id)
        .ok_or("ACCOUNT_NOT_FOUND".into())
}
fn upsert(records: &mut Vec<Account>, account: Account) -> Result<(), String> {
    account.validate()?;
    if let Some(old) = records.iter_mut().find(|a| a.id == account.id) {
        if old.provider != account.provider {
            return Err("ACCOUNT_PROVIDER_IMMUTABLE".into());
        }
        *old = account;
    } else {
        if records.len() >= 256 {
            return Err("ACCOUNT_LIMIT".into());
        }
        records.push(account);
    }
    Ok(())
}
fn prepare_account(records: &[Account], mut account: Account) -> Result<Account, String> {
    if !device_provider(&account.provider) { account.deploy_enabled=false; }
    if account.account_name.chars().any(char::is_control) {
        return Err("ACCOUNT_SCHEMA".into());
    }
    if account.account_name.trim().is_empty() {
        if let Some(old) = records.iter().find(|old| old.id == account.id) {
            account.account_name = old.account_name.clone();
        } else {
            let mut ordinal = 1;
            loop {
                let name = format!("{} #{}", account.provider, ordinal);
                if !records
                    .iter()
                    .any(|old| old.provider == account.provider && old.account_name == name)
                {
                    account.account_name = name;
                    break;
                }
                ordinal += 1;
            }
        }
    }
    account.validate()?;
    Ok(account)
}
#[tauri::command]
pub async fn account_list() -> Result<Vec<Account>, String> {
    tauri::async_runtime::spawn_blocking(|| {
        let _compatibility = crate::vault::lock_compatibility()?;
        list()
    }).await.map_err(|_| "ACCOUNT_TASK")?
}
#[tauri::command]
pub async fn account_save(account: Account) -> Result<Account, String> {
    tauri::async_runtime::spawn_blocking(move || save_locked(account))
        .await.map_err(|_| "ACCOUNT_TASK")?
}
fn save_locked(account: Account) -> Result<Account, String> {
    if !valid_id(&account.id) {
        return Err("ACCOUNT_SCHEMA".into());
    }
    let _account = crate::vault::lock_account(&account.id)?;
    let storage = crate::vault::lock_storage()?;
    save_with_storage(account, &storage)
}
pub fn prepare_draft(account: Account) -> Result<Account,String> {
    prepare_account(&list()?,account)
}
pub(crate) fn list() -> Result<Vec<Account>, String> {
    let _registry = crate::vault::lock_registry()?;
    load_at(&file()?)
}
pub(crate) fn save_with_storage(account: Account, _storage: &crate::vault::StorageGuard) -> Result<Account, String> {
    let _registry = crate::vault::lock_registry()?;
    let path = file()?;
    let mut records = load_at(&path)?;
    let account = prepare_account(&records, account)?;
    upsert(&mut records, account.clone())?;
    write_at(&path, &records)?;
    Ok(account)
}
#[tauri::command]
pub async fn account_delete(id: String) -> Result<(), String> {
    tauri::async_runtime::spawn_blocking(move || delete_locked(id))
        .await.map_err(|_| "ACCOUNT_TASK")?
}

fn delete_locked(id: String) -> Result<(), String> {
    if !valid_id(&id) {
        return Err("ACCOUNT_NOT_FOUND".into());
    }
    let _account = crate::vault::lock_account(&id)?;
    let storage = crate::vault::lock_storage()?;
    let _registry = crate::vault::lock_registry()?;
    let path = file()?;
    let mut records = load_at(&path)?;
    if !records.iter().any(|a| a.id == id) {
        return Err("ACCOUNT_NOT_FOUND".into());
    }
    // Clear the credential before removing the library entry, never the reverse.
    storage.remove(&format!("account:{id}"))?;
    records.retain(|a| a.id != id);
    write_at(&path, &records)?;
    // A recovery copy must not restore a deleted identity row on the next startup.
    fs::copy(&path, path.with_extension("bak")).map_err(|_| "ACCOUNT_BACKUP_AFTER_DELETE")?;
    Ok(())
}
pub fn decorate(report: &mut serde_json::Value, a: &Account) {
    let metadata = serde_json::json!({"id":a.id,"provider":a.provider,"provider_name":a.provider,"account_name":a.account_name,"remark":a.remark,"enabled":a.enabled,"deploy_enabled":a.deploy_enabled});
    if let Some(data) = report
        .get_mut("data")
        .and_then(serde_json::Value::as_object_mut)
    {
        for (key, value) in [
            ("account_name", a.account_name.as_str()),
            ("remark", a.remark.as_str()),
            ("provider_name", a.provider.as_str()),
            ("name", a.account_name.as_str()),
        ] {
            data.insert(key.into(), serde_json::json!(value));
        }
        data.insert("account".into(), metadata.clone());
    }
    report["account"] = metadata;
}
#[cfg(test)]
mod tests {
    use super::*;
    fn account(id: &str) -> Account {
        Account {
            id: id.into(),
            provider: "codex".into(),
            account_name: "user@example.com".into(),
            remark: "工作号".into(),
            enabled: true,
            deploy_enabled: true,
            hide_name_on_device: false,
        }
    }
    #[test]
    fn legacy_registry_deploys_by_default_and_new_providers_roundtrip(){
        let a:Account=serde_json::from_value(serde_json::json!({"id":"a","provider":"newapi","account_name":"test"})).unwrap();assert!(a.deploy_enabled&&a.enabled);a.validate().unwrap();
        let b:Account=serde_json::from_value(serde_json::json!({"id":"b","provider":"sub2api","account_name":"test","deploy_enabled":false})).unwrap();assert!(!b.deploy_enabled&&b.enabled);b.validate().unwrap();
    }
    #[test]
    fn device_name_privacy_defaults_and_persists_per_account() {
        let dir = std::env::temp_dir()
            .join(format!("aqm-accounts-privacy-{:016x}", rand::random::<u64>()));
        fs::create_dir_all(&dir).unwrap();
        let path = dir.join("accounts.json");
        fs::write(&path, br#"[{"id":"a","provider":"codex","account_name":"user@example.com"}]"#).unwrap();
        let path = dir.join("accounts.v2.json");
        migrate_registry(&dir, &path).unwrap();
        migrate_registry(&dir, &path).unwrap();
        let mut records = load_at(&path).unwrap();
        assert!(!records[0].hide_name_on_device);
        records[0].hide_name_on_device = true;
        let mut other = account("b");
        other.account_name = "other@example.com".into();
        upsert(&mut records, other).unwrap();
        write_at(&path, &records).unwrap();
        let mut records = load_at(&path).unwrap();
        assert!(records[0].hide_name_on_device);
        assert!(!records[1].hide_name_on_device);
        assert_eq!(records[0].account_name, "user@example.com");
        let mut updated = records[0].clone();
        updated.remark = "updated".into();
        let updated = prepare_account(&records, updated).unwrap();
        upsert(&mut records, updated).unwrap();
        write_at(&path, &records).unwrap();
        assert!(load_at(&path).unwrap()[0].hide_name_on_device);
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn same_provider_accounts_are_independent_and_provider_immutable() {
        let mut records = vec![];
        upsert(&mut records, account("acc_one")).unwrap();
        upsert(&mut records, account("acc_two")).unwrap();
        let mut renamed = records[0].clone();
        renamed.remark = "新备注".into();
        upsert(&mut records, renamed).unwrap();
        assert_eq!(records[1].remark, "工作号");
        assert_eq!(records.len(), 2);
        let mut invalid = records[0].clone();
        invalid.provider = "claude".into();
        assert!(upsert(&mut records, invalid).is_err());
        assert!(!valid_id("../secret"));
        let mut report = serde_json::json!({"data":{"name":"script spoof","metrics":[]}});
        decorate(&mut report, &records[0]);
        assert_eq!(report["data"]["name"], "user@example.com");
        assert_eq!(report["data"]["remark"], "新备注");
        assert_eq!(
            report["data"]["account"]["account_name"],
            "user@example.com"
        );
    }
    #[test]
    fn registry_roundtrip_backup_and_corruption() {
        let dir =
            std::env::temp_dir().join(format!("aqm-accounts-test-{:016x}", rand::random::<u64>()));
        fs::create_dir_all(&dir).unwrap();
        let path = dir.join("accounts.json");
        write_at(&path, &[account("a")]).unwrap();
        write_at(&path, &[account("a"), account("b")]).unwrap();
        assert_eq!(load_at(&path).unwrap().len(), 2);
        fs::write(&path, b"broken").unwrap();
        assert_eq!(load_at(&path).unwrap().len(), 1);
        fs::write(path.with_extension("bak"), b"broken").unwrap();
        assert!(load_at(&path).is_err());
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn unnamed_accounts_get_stable_distinct_names_without_erasing_edits() {
        let mut records = vec![];
        let mut unnamed = account("acc_one");
        unnamed.account_name.clear();
        let first = prepare_account(&records, unnamed.clone()).unwrap();
        assert_eq!(first.account_name, "codex #1");
        assert_eq!(first.id, "acc_one");
        upsert(&mut records, first).unwrap();
        unnamed.id = "acc_two".into();
        unnamed.account_name = "   ".into();
        let second = prepare_account(&records, unnamed.clone()).unwrap();
        assert_eq!(second.account_name, "codex #2");
        upsert(&mut records, second).unwrap();
        let mut named = records[0].clone();
        named.account_name = "work@example.com".into();
        upsert(&mut records, named).unwrap();
        unnamed.id = "acc_one".into();
        let renamed = prepare_account(&records, unnamed).unwrap();
        assert_eq!(renamed.account_name, "work@example.com");
        let mut invalid = account("bad/id");
        invalid.account_name.clear();
        assert!(prepare_account(&records, invalid).is_err());
    }
    #[test]
    #[ignore = "Uses isolated synthetic accounts and actual OS credential store"]
    fn native_two_accounts_keep_credentials_isolated() {
        let suffix = format!("{:016x}", rand::random::<u64>());
        let dir = std::env::temp_dir().join(format!("aqm-native-accounts-{suffix}"));
        crate::app_data::configure(dir.clone());
        let first = account(&format!("acc_test_a_{suffix}"));
        let mut second = account(&format!("acc_test_b_{suffix}"));
        second.account_name = "second@example.com".into();
        save_locked(first.clone()).unwrap();
        save_locked(second.clone()).unwrap();
        crate::vault::import_locked(
            first.id.clone(),
            serde_json::json!({"access_token":"synthetic-a"}),
        )
        .unwrap();
        crate::vault::import_locked(
            second.id.clone(),
            serde_json::json!({"access_token":"synthetic-b"}),
        )
        .unwrap();
        let result = (|| -> Result<(), String> {
            let mut renamed = first.clone();
            renamed.remark = "重命名不会改密钥".into();
            save_locked(renamed)?;
            assert_eq!(
                crate::vault::credentials(&first.id)?["access_token"],
                "synthetic-a"
            );
            assert_eq!(
                crate::vault::credentials(&second.id)?["access_token"],
                "synthetic-b"
            );
            delete_locked(first.id.clone())?;
            assert!(get(&first.id).is_err());
            assert_eq!(
                crate::vault::credentials(&second.id)?["access_token"],
                "synthetic-b"
            );
            assert!(!crate::vault::exists(&format!("account:{}", first.id))?);
            assert_eq!(decode(&file()?.with_extension("bak"))?.len(), 1);
            Ok(())
        })();
        let storage = crate::vault::lock_storage().unwrap();
        let _ = storage.remove(&format!("account:{}", first.id));
        let _ = storage.remove(&format!("account:{}", second.id));
        drop(storage);
        fs::remove_dir_all(&dir).unwrap();
        result.unwrap();
    }
}
