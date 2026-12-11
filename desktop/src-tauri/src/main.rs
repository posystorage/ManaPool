#![cfg_attr(all(not(debug_assertions), not(test)), windows_subsystem = "windows")]
mod accounts;
mod account_list;
mod app_data;
mod credential_device;
mod antigravity;
mod engine;
mod firmware_update;
mod hid;
mod lan;
mod oauth;
mod provider_auth;
mod provider_login;
mod protocol;
mod proxy;
mod rom_boot;
mod templates;
#[cfg(test)]
mod provider_tests;
#[cfg(test)]
mod new_provider_tests;
mod vault;
use serde_json::Value;
use std::{
    fs,
    sync::{
        atomic::{AtomicU32, Ordering},
        Mutex, MutexGuard,
    },
};
use tauri::Manager;
static NEXT: AtomicU32 = AtomicU32::new(1);
static BUS: Mutex<()> = Mutex::new(());
#[tauri::command]
fn open_project_repository() -> Result<(), String> {
    open::that("https://github.com/posystorage/ManaPool").map_err(|error| error.to_string())
}
#[tauri::command]
async fn devices() -> Result<Vec<hid::Device>, String> {
    tauri::async_runtime::spawn_blocking(hid::discover)
        .await
        .map_err(|_| "HID 枚举任务失败")?
}
#[tauri::command]
async fn device_request(path: String, request: Value, expected_device_id: Option<String>) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        credential_device::front_end_request(&request)?;
        firmware_update::guard(&request)?;
        hid_exchange_bound(&path, &request, expected_device_id.as_deref())
    })
    .await
    .map_err(|_| "HID_TASK_FAILED")?
}
fn hid_exchange(path: &str, request: &Value) -> Result<Value, String> {
    hid_exchange_bound(path, request, None)
}

fn hid_exchange_bound(path: &str, request: &Value, expected_device_id: Option<&str>) -> Result<Value, String> {
    with_hid_device(path, |device| {
        bound_exchange(request, expected_device_id, |page| {
            let body = serde_json::to_vec(page).map_err(|_| "JSON_INVALID")?;
            let response = protocol::exchange(device, NEXT.fetch_add(1, Ordering::Relaxed), &body,
                std::time::Duration::from_secs(20))?;
            serde_json::from_slice(&response).map_err(|_| "设备响应不是有效 JSON".into())
        })
    })
}

fn bound_exchange(
    request: &Value,
    expected_device_id: Option<&str>,
    mut send: impl FnMut(&Value) -> Result<Value, String>,
) -> Result<Value, String> {
    if let Some(expected) = expected_device_id {
        let hello = send(&serde_json::json!({"op":"hello"}))?;
        if expected.is_empty() || hello["ok"] != true || hello["result"]["device_id"].as_str() != Some(expected) {
            return Err("DEVICE_ID_MISMATCH".into());
        }
    }
    account_list::exchange(request, send)
}

#[cfg(test)]
#[test]
fn bound_exchange_rejects_replaced_device_before_dispatch_and_keeps_paging_on_exchange() {
    use serde_json::json;
    let mut sent = Vec::new();
    let error = bound_exchange(&json!({"op":"account.put"}), Some("board-a"), |request| {
        sent.push(request.clone());
        Ok(json!({"ok":true,"result":{"device_id":"board-b"}}))
    }).unwrap_err();
    assert_eq!(error, "DEVICE_ID_MISMATCH");
    assert_eq!(sent, [json!({"op":"hello"})]);

    let mut sent = Vec::new();
    let result = bound_exchange(&json!({"op":"account.list"}), Some("board-a"), |request| {
        sent.push(request.clone());
        if request["op"] == "hello" {
            return Ok(json!({"ok":true,"result":{"device_id":"board-a"}}));
        }
        let offset = request["offset"].as_u64().unwrap();
        let rows = if offset == 0 { (0..8).map(|i| json!({"id":format!("slot{i}")})).collect::<Vec<_>>() }
            else { vec![json!({"id":"slot8"})] };
        Ok(json!({"ok":true,"result":{"revision":1,"total":9,"max_enabled":16,
            "offset":offset,"next_offset":if offset == 0 { Some(8) } else { None },"accounts":rows}}))
    }).unwrap();
    assert_eq!(sent.len(), 3);
    assert_eq!(result["result"]["accounts"].as_array().unwrap().len(), 9);
}

fn lock_hid_bus(bus: &Mutex<()>) -> MutexGuard<'_, ()> {
    match bus.lock() {
        Ok(guard) => guard,
        Err(poisoned) => {
            // The lock protects only exclusive wire access. Each exchange
            // opens a fresh HID handle and gets a new request ID.
            let guard = poisoned.into_inner();
            bus.clear_poison();
            guard
        }
    }
}

fn with_hid_device<T>(
    path: &str,
    exchange: impl FnOnce(&hid::HidDevice) -> Result<T, String>,
) -> Result<T, String> {
    let _lock = lock_hid_bus(&BUS);
    let device = hid::open(path)?;
    exchange(&device)
}
#[tauri::command]
async fn run_query(account: String, mut query: engine::Query) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let guard = vault::lock_account(&account)?;
        let mut metadata = accounts::get(&account)?;
        engine::restrict_provider_query(&metadata.provider, &mut query);
        let mut report = if query.replay.is_some() {
            drop(guard);
            engine::execute(query)?.0
        } else {
            let credentials = vault::credentials(&account)?;
            provider_auth::bind_query(&metadata.provider, &credentials, &mut query, false)?;
            query.credentials = credentials;
            if engine::is_builtin_api_key_query(&metadata.provider, &query) {
                let key = format!("account:{account}");
                let version = vault::version(&key)?;
                drop(guard);
                let report = engine::execute(query)?.0;
                let _guard = vault::lock_account(&account)?;
                let current = accounts::get(&account)?;
                if current.provider != metadata.provider || vault::version(&key)? != version {
                    return Err("AUTH_CREDENTIALS_CHANGED".into());
                }
                metadata = current;
                report
            } else {
                engine::execute_owned(query, Some(account))?.0
            }
        };
        accounts::decorate(&mut report, &metadata);
        Ok(report)
    })
    .await
    .map_err(|_| "QUERY_TASK")?
}

#[cfg(test)]
#[test]
fn poisoned_hid_bus_recovers() {
    let bus = Mutex::new(());
    std::thread::scope(|threads| {
        let panic = threads.spawn(|| {
            let _held = lock_hid_bus(&bus);
            panic!("synthetic HID failure");
        });
        assert!(panic.join().is_err());
    });
    let _held = lock_hid_bus(&bus);
    assert!(!bus.is_poisoned());
}
#[tauri::command]
async fn render_card(layout: Value, data: Value) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || engine::pixels(layout, data))
        .await
        .map_err(|_| "RENDER_TASK")?
}
fn diagnostic_bytes(report:&Value)->Result<Vec<u8>,String>{
    if !report.is_object()||report["schema"]!="aqm.diagnostic/v1"{return Err("DIAGNOSTIC_SCHEMA".into());}
    let bytes=serde_json::to_vec_pretty(report).map_err(|_|"DIAGNOSTIC_JSON")?;
    if bytes.len()>65536{return Err("DIAGNOSTIC_LIMIT_64KB".into());}
    Ok(bytes)
}
fn write_diagnostic(directory:&std::path::Path,report:&Value)->Result<String,String>{
    use std::io::Write;
    let bytes=diagnostic_bytes(report)?;
    if !directory.is_absolute(){return Err("DIAGNOSTIC_PATH".into());}
    fs::create_dir_all(directory).map_err(|_|"DIAGNOSTIC_DIRECTORY")?;
    let timestamp=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_err(|_|"DIAGNOSTIC_CLOCK")?.as_millis();
    for _ in 0..8 {
        let path=directory.join(format!("diagnostic-{timestamp}-{:016x}.json",rand::random::<u64>()));
        let mut file=match fs::OpenOptions::new().write(true).create_new(true).open(&path){
            Ok(file)=>file,Err(e) if e.kind()==std::io::ErrorKind::AlreadyExists=>continue,Err(_)=>return Err("DIAGNOSTIC_CREATE".into())
        };
        if file.write_all(&bytes).and_then(|_|file.sync_all()).is_err(){drop(file);let _=fs::remove_file(&path);return Err("DIAGNOSTIC_WRITE".into());}
        return Ok(path.to_string_lossy().into_owned());
    }
    Err("DIAGNOSTIC_NAME_COLLISION".into())
}
#[tauri::command]
fn export_diagnostic(app:tauri::AppHandle,report:Value)->Result<String,String>{
    let directory=app.path().app_data_dir().map_err(|_|"APP_DATA")?.join("diagnostics");
    write_diagnostic(&directory,&report)
}
#[cfg(test)]
mod diagnostic_tests{
    use super::*;
    #[test]fn exports_unique_complete_files_and_rejects_invalid_or_oversized_reports(){
        let directory=std::env::temp_dir().join(format!("aqm-diagnostic-test-{:016x}",rand::random::<u64>()));
        let report=serde_json::json!({"schema":"aqm.diagnostic/v1","stage":"查询","diagnostics":[]});
        let first=write_diagnostic(&directory,&report).unwrap();let second=write_diagnostic(&directory,&report).unwrap();
        assert_ne!(first,second);assert!(std::path::Path::new(&first).is_absolute());
        assert_eq!(serde_json::from_slice::<Value>(&fs::read(&first).unwrap()).unwrap(),report);
        assert!(diagnostic_bytes(&serde_json::json!({"schema":"wrong"})).is_err());
        assert!(diagnostic_bytes(&serde_json::json!({"schema":"aqm.diagnostic/v1","details":"x".repeat(65536)})).is_err());
        fs::remove_file(first).unwrap();fs::remove_file(second).unwrap();fs::remove_dir(directory).unwrap();
    }
}
#[tauri::command]
fn desktop_auto_refresh_allowed() -> bool {
    std::env::var("AQM_TEST_DISABLE_AUTO_REFRESH").as_deref() != Ok("1")
}
fn main() {
    tauri::Builder::default()
        .setup(|app| {
            app_data::configure(app.path().app_data_dir()?);
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            desktop_auto_refresh_allowed,
            open_project_repository,
            proxy::desktop_proxy_get,
            proxy::desktop_proxy_set,
            proxy::device_proxy_copy_desktop,
            vault::credential_import_pending,
            vault::credential_import_resume,
            vault::credential_import_discard,
            accounts::account_list,
            accounts::account_save,
            accounts::account_delete,
            devices,
            rom_boot::rom_boot_devices,
            device_request,
            firmware_update::firmware_prepare,
            firmware_update::firmware_chunk,
            firmware_update::firmware_usb_block,
            firmware_update::firmware_lan_block,
            firmware_update::firmware_request,
            firmware_update::firmware_release,
            templates::templates_read,
            templates::templates_add,
            templates::templates_migrate_v3,
            run_query,
            render_card,
            export_diagnostic,
            credential_device::credential_transfer,
            credential_device::credential_sync_backup,
            credential_device::credential_reclaim,
            credential_device::credential_delete_device,
            credential_device::credential_pull_access,
            vault::credential_import_probe,
            vault::credential_import_cancel,
            vault::credential_import,
            vault::credential_status,
            vault::credential_options,
            oauth::oauth_profiles,
            oauth::oauth_start,
            oauth::oauth_probe,
            oauth::oauth_finish,
            oauth::oauth_cancel,
            provider_login::provider_login_start,
            provider_login::provider_login_status,
            provider_login::provider_login_cancel,
            provider_login::provider_login_probe,
            antigravity::antigravity_prepare,
            lan::lan_request,
            lan::lan_discover,
            lan::lan_store_pair
        ])
        .run(tauri::generate_context!())
        .expect("ManaPool startup failed");
}
