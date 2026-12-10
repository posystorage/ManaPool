use std::fs::{File, OpenOptions};
use std::io;
use std::path::{Path, PathBuf};

// Acquire the compatibility gate, then account, recovery, storage, and
// registry locks, in that order. The shared gate allows current builds to work
// concurrently while excluding builds that still lock auth.lock exclusively.
pub(crate) struct AccountGuard {
    _account: File,
    _compatibility: File,
}

pub(super) fn compatibility() -> io::Result<File> {
    let file = open(&lock_directory()?.join("auth.lock"))?;
    file.lock_shared()?;
    Ok(file)
}

pub(super) fn account(id: &str) -> io::Result<AccountGuard> {
    let compatibility = compatibility()?;
    let path = lock_directory()?
        .join("account-locks")
        .join(format!("account-{}.lock", id.to_ascii_lowercase()));
    let account = lock(&path)?;
    Ok(AccountGuard { _account: account, _compatibility: compatibility })
}

pub(super) fn recovery(fingerprint: &str) -> io::Result<File> {
    lock(&lock_directory()?.join("import-locks").join(format!("{}.lock", fingerprint.to_ascii_lowercase())))
}

pub(super) fn storage() -> io::Result<File> {
    lock(&lock_directory()?.join("auth-storage.lock"))
}

pub(super) fn registry() -> io::Result<File> {
    lock(&lock_directory()?.join("accounts.lock"))
}

fn open(path: &Path) -> io::Result<File> {
    let directory = path.parent().ok_or_else(|| io::Error::other("lock directory"))?;
    std::fs::create_dir_all(directory)?;
    OpenOptions::new().read(true).write(true).create(true).truncate(false).open(path)
}

fn lock(path: &Path) -> io::Result<File> {
    let file = open(path)?;
    // Keep the dedicated handle alive for the entire operation. Closing it
    // releases the lock after success, failure, or process exit.
    file.lock()?;
    Ok(file)
}

fn lock_directory() -> io::Result<PathBuf> {
    if let Some(directory) = crate::app_data::directory() {
        return Ok(directory.to_owned());
    }
    #[cfg(test)]
    return Ok(std::env::temp_dir().join(format!("manapool-test-auth-{}", std::process::id())));
    #[cfg(not(test))]
    Err(io::Error::other("application directory unavailable"))
}

#[cfg(test)]
mod tests {
    use super::*;

    const OTHER: &str = "cross-process-synthetic-b";

    struct FixtureCredential;

    impl crate::vault::persistence::Store for FixtureCredential {
        fn read(&self, key: &str) -> Result<Option<String>, String> {
            let record = r#"{"owner":"desktop","credentials":{"access_token":"synthetic"}}"#;
            Ok((key == format!("account:{OTHER}")).then(|| record.to_owned()))
        }

        fn write(&self, _: &str, _: &str) -> Result<(), String> {
            panic!("unexpected credential write")
        }

        fn delete(&self, _: &str) -> Result<(), String> {
            panic!("unexpected credential delete")
        }
    }

    #[test]
    fn account_lock_excludes_same_account_across_processes() {
        const ID: &str = "cross-process-synthetic-a";
        if let Ok(expected) = std::env::var("AQM_TEST_EXPECT_LOCK") {
            let directory = PathBuf::from(std::env::var_os("AQM_TEST_LOCK_DIRECTORY").unwrap());
            crate::app_data::configure(directory.clone());
            assert_eq!(lock_directory().unwrap(), directory);
            let path = directory.join("account-locks").join(format!("account-{ID}.lock"));
            let file = open(&path).unwrap();
            assert_eq!(file.try_lock().is_ok(), expected == "available");
            let legacy = open(&directory.join("auth.lock")).unwrap();
            assert_eq!(legacy.try_lock().is_ok(), expected == "available");
            drop(legacy);
            let account = crate::accounts::Account {
                id: OTHER.into(),
                provider: "codex".into(),
                account_name: "Synthetic account".into(),
                remark: expected.clone(),
                enabled: true,
                deploy_enabled: true,
                hide_name_on_device: false,
            };
            let saved = tauri::async_runtime::block_on(crate::accounts::account_save(account)).unwrap();
            assert_eq!(saved.remark, expected);
            assert!(directory.join("accounts.v2.json").is_file());
            assert!(directory.join("accounts.lock").is_file());
            let status = crate::vault::credential_status_with_store(OTHER, &FixtureCredential).unwrap();
            assert_eq!(status["owner"], "desktop");
            assert_eq!(status["has_access_token"], true);
            return;
        }
        let directory = lock_directory().unwrap();
        let path = directory.join("account-locks").join(format!("account-{ID}.lock"));
        let held = account(ID).unwrap();
        let local = open(&path).unwrap();
        assert!(local.try_lock().is_err());
        let run = |expected: &'static str| {
            let (send, receive) = std::sync::mpsc::channel();
            let directory = directory.clone();
            std::thread::spawn(move || {
                let output = std::process::Command::new(std::env::current_exe().unwrap())
                    .args([
                        "--exact",
                        "vault::vault_lock::tests::account_lock_excludes_same_account_across_processes",
                    ])
                    .env("AQM_TEST_LOCK_DIRECTORY", directory)
                    .env("AQM_TEST_EXPECT_LOCK", expected)
                    .env_remove("APPDATA")
                    .output();
                let _ = send.send(output);
            });
            let output = receive.recv_timeout(std::time::Duration::from_secs(10))
                .expect("another account's save and status must finish while the account lock is held")
                .unwrap();
            assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stdout));
        };
        run("held");
        drop(held);
        run("available");
    }
}
