use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::{
    fs::{self, File, OpenOptions},
    io::Write,
    path::{Path, PathBuf},
};
use tauri::Manager;

const MAX_TEMPLATES: usize = 100;
const MAX_BYTES: usize = 1024 * 1024;

#[derive(Serialize, Deserialize)]
pub(crate) struct Template {
    id: String,
    name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    provider: Option<String>,
    layout: Value,
}

fn read(path: &Path) -> Result<(Vec<Template>, Vec<u8>), String> {
    let bytes = fs::read(path).map_err(|_| "TEMPLATE_READ")?;
    if bytes.len() > MAX_BYTES {
        return Err("模板库超过1MiB".into());
    }
    let templates: Vec<Template> = serde_json::from_slice(&bytes).map_err(|_| "TEMPLATE_JSON")?;
    if templates.len() > MAX_TEMPLATES {
        return Err("TEMPLATE_COUNT".into());
    }
    Ok((templates, bytes))
}

fn load(path: &Path) -> Result<Vec<Template>, String> {
    let backup = path.with_extension("bak");
    if !path.exists() && !backup.exists() {
        return Ok(Vec::new());
    }
    read(path)
        .or_else(|_| read(&backup))
        .map(|(templates, _)| templates)
        .map_err(|_| "模板与备份无法读取；原文件已保留".into())
}

fn replace(path: &Path, temporary: &Path, bytes: &[u8]) -> std::io::Result<()> {
    let mut file = File::create(temporary)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    drop(file);
    fs::rename(temporary, path)
}

fn write(path: &Path, templates: &[Template]) -> Result<(), String> {
    if templates.len() > MAX_TEMPLATES {
        return Err("最多保存100个模板".into());
    }
    let bytes = serde_json::to_vec_pretty(templates).map_err(|_| "JSON_INVALID")?;
    if bytes.len() > MAX_BYTES {
        return Err("模板库超过1MiB".into());
    }
    // Copy only a verified primary to the backup. A valid backup remains
    // available when repairing a truncated or otherwise invalid primary.
    if let Ok((_, previous)) = read(path) {
        replace(&path.with_extension("bak"), &path.with_extension("bak.new"), &previous)
            .map_err(|_| "TEMPLATE_BACKUP")?;
    }
    replace(path, &path.with_extension("new"), &bytes).map_err(|_| "TEMPLATE_REPLACE".into())
}

fn template_file(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    let dir = app.path().app_data_dir().map_err(|_| "APP_DATA")?;
    fs::create_dir_all(&dir).map_err(|_| "CREATE_DATA_DIR")?;
    Ok(dir.join("templates.json"))
}

fn locked<T>(path: &Path, action: impl FnOnce() -> Result<T, String>) -> Result<T, String> {
    let lock = OpenOptions::new().read(true).write(true).create(true).truncate(false)
        .open(path.with_extension("lock")).map_err(|_| "TEMPLATE_LOCK")?;
    lock.lock().map_err(|_| "TEMPLATE_LOCK")?;
    action()
}

fn add(path: &Path, template: Template) -> Result<Vec<Template>, String> {
    locked(path, || {
        let mut templates = load(path)?;
        if templates.iter().any(|saved| saved.id == template.id) {
            return Err("TEMPLATE_DUPLICATE".into());
        }
        templates.push(template);
        write(path, &templates)?;
        Ok(templates)
    })
}

fn current(template: &Template) -> bool {
    template.layout["schema"] == "aqm.card/v3"
        && template.provider.as_deref().is_some_and(crate::accounts::valid_provider)
}

#[tauri::command]
pub(crate) async fn templates_read(app: tauri::AppHandle) -> Result<Vec<Template>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let path = template_file(&app)?;
        locked(&path, || load(&path))
    }).await.map_err(|_| "TEMPLATE_TASK")?
}

#[tauri::command]
pub(crate) async fn templates_add(app: tauri::AppHandle, template: Template) -> Result<Vec<Template>, String> {
    tauri::async_runtime::spawn_blocking(move || add(&template_file(&app)?, template))
        .await.map_err(|_| "TEMPLATE_TASK")?
}

#[tauri::command]
pub(crate) async fn templates_migrate_v3(app: tauri::AppHandle) -> Result<Vec<Template>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let path = template_file(&app)?;
        locked(&path, || {
            let mut templates = load(&path)?;
            let before = templates.len();
            templates.retain(current);
            if templates.len() != before {
                write(&path, &templates)?;
            }
            Ok(templates)
        })
    }).await.map_err(|_| "TEMPLATE_TASK")?
}

#[cfg(test)]
mod tests {
    use super::*;

    fn template(id: &str, schema: &str, provider: Option<&str>) -> Template {
        Template { id: id.into(), name: "自定义".into(), provider: provider.map(str::to_owned),
            layout: serde_json::json!({"schema": schema}) }
    }

    #[test]
    fn migration_recognizes_current_provider_templates() {
        assert!(!current(&template("saved", "aqm.card/v2", Some("codex"))));
        assert!(!current(&template("saved", "aqm.card/v1", None)));
        assert!(!current(&template("saved", "aqm.card/v3", None)));
        for provider in ["deepseek", "codex", "claude", "antigravity"] {
            let value = serde_json::to_value(template("saved", "aqm.card/v3", Some(provider))).unwrap();
            let restored: Template = serde_json::from_value(value).unwrap();
            assert!(current(&restored));
            assert_eq!(restored.provider.as_deref(), Some(provider));
        }
    }

    #[test]
    fn concurrent_add_keeps_both_updates_and_preserves_valid_backup() {
        let directory = std::env::temp_dir().join(format!("aqm-template-test-{:016x}", rand::random::<u64>()));
        fs::create_dir(&directory).unwrap();
        let path = directory.join("templates.json");
        std::thread::scope(|threads| {
            for id in ["one", "two"] {
                let path = &path;
                threads.spawn(move || add(path, template(id, "aqm.card/v3", Some("codex"))).unwrap());
            }
        });
        assert_eq!(load(&path).unwrap().len(), 2);
        let backup = path.with_extension("bak");
        let saved_backup = fs::read(&backup).unwrap();
        fs::write(&path, b"truncated").unwrap();
        assert_eq!(add(&path, template("three", "aqm.card/v3", Some("codex"))).unwrap().len(), 2);
        assert_eq!(fs::read(&backup).unwrap(), saved_backup);
        fs::remove_dir_all(directory).unwrap();
    }
}
