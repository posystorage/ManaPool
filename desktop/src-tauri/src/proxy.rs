use crate::vault;
use reqwest::blocking::ClientBuilder;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use std::net::IpAddr;

const LEGACY_KEY: &str = "settings:desktop_query_proxy";
const KEY: &str = "settings:desktop_query_proxy_atomic";

#[derive(Clone, Copy, Default, PartialEq, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum Protocol {
    #[default]
    Http,
    Https,
    Socks5,
}

#[derive(Default, Deserialize, Serialize)]
pub struct Endpoint {
    protocol: Protocol,
    host: String,
    port: u16,
    username: String,
}

#[derive(Default, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Settings {
    #[serde(flatten)]
    endpoint: Endpoint,
    enabled: bool,
    other_http: bool,
    password: Option<String>,
}

#[derive(Deserialize, Serialize)]
struct StoredSettings {
    revision: String,
    settings: Settings,
}

impl Default for StoredSettings {
    fn default() -> Self {
        Self { revision: "0".into(), settings: Settings::default() }
    }
}

impl StoredSettings {
    fn new(settings: Settings) -> Self {
        Self { revision: format!("{:032x}", rand::random::<u128>()), settings }
    }

    fn view(&self) -> Value {
        let settings = &self.settings;
        json!({
            "protocol": settings.endpoint.protocol, "host": settings.endpoint.host, "port": settings.endpoint.port,
            "username": settings.endpoint.username, "hasPassword": settings.password.is_some(),
            "enabled": settings.enabled, "otherHttp": settings.other_http, "revision": self.revision,
        })
    }

    fn update(self, expected_revision: &str, mut settings: Settings) -> Result<Self, String> {
        if self.revision != expected_revision {
            return Err("PROXY_DESKTOP_REVISION_CONFLICT".into());
        }
        if settings.password.is_none() {
            settings.password = self.settings.password;
        }
        if settings.password.as_deref() == Some("") {
            settings.password = None;
        }
        settings.validate()?;
        if !settings.endpoint.host.is_empty() {
            settings.proxy()?;
        }
        Ok(Self::new(settings))
    }
}

impl Settings {
    fn validate(&self) -> Result<(), String> {
        let ep = &self.endpoint;
        let secret = self.password.as_deref().unwrap_or_default();
        if ep.host.is_empty()
            && ep.port == 0
            && !self.enabled
            && ep.username.is_empty()
            && secret.is_empty()
        {
            return Ok(());
        }
        if !valid_host(&ep.host)
            || ep.port == 0
            || ep.username.is_empty() != secret.is_empty()
            || ep.username.len() > 255
            || secret.len() > 255
            || ep
                .username
                .chars()
                .chain(secret.chars())
                .any(char::is_control)
            || (ep.protocol != Protocol::Socks5 && ep.username.contains(':'))
        {
            return Err("INVALID_PROXY".into());
        }
        Ok(())
    }

    fn apply(&self, purpose: Purpose) -> Result<ClientBuilder, String> {
        let direct = ClientBuilder::new().no_proxy();
        if !self.enabled
            || purpose == Purpose::Direct
            || (purpose == Purpose::OtherPublic && !self.other_http)
        {
            return Ok(direct);
        }
        Ok(direct.proxy(self.proxy()?))
    }

    fn proxy(&self) -> Result<reqwest::Proxy, String> {
        let ep = &self.endpoint;
        let scheme = match ep.protocol {
            Protocol::Http => "http",
            Protocol::Https => "https",
            Protocol::Socks5 => "socks5h",
        };
        let host = if ep.host.parse::<std::net::Ipv6Addr>().is_ok() {
            format!("[{}]", ep.host)
        } else {
            ep.host.clone()
        };
        let mut proxy = reqwest::Proxy::all(format!("{scheme}://{host}:{}", ep.port))
            .map_err(|_| "INVALID_PROXY")?;
        if let Some(password) = &self.password {
            // Url's userinfo setter leaves literal percent escapes intact.
            proxy = proxy.basic_auth(
                &ep.username.replace('%', "%25"),
                &password.replace('%', "%25"),
            );
        }
        Ok(proxy)
    }
}

fn valid_host(host: &str) -> bool {
    if host.parse::<IpAddr>().is_ok() {
        return true;
    }
    if let Some(address) = host.strip_prefix('[').and_then(|s| s.strip_suffix(']')) {
        return address.parse::<std::net::Ipv6Addr>().is_ok();
    }
    !host.is_empty()
        && host.len() <= 253
        && host.trim_end_matches('.').split('.').all(|label| {
            !label.is_empty()
                && label.len() <= 63
                && !label.starts_with('-')
                && !label.ends_with('-')
                && label
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b == b'-')
        })
        && !host.ends_with("..")
}

fn read(guard: &vault::StorageGuard) -> Result<StoredSettings, String> {
    let stored = guard.read_atomic_setting(LEGACY_KEY, KEY, |value| {
        let settings: Settings = serde_json::from_value(value).map_err(|_| "VAULT_FORMAT")?;
        settings.validate()?;
        Ok(StoredSettings::new(settings))
    }).map_err(|_| "PROXY_STORAGE_ERROR")?.unwrap_or_default();
    stored.settings.validate()?;
    Ok(stored)
}

#[derive(Clone, Copy, PartialEq)]
pub enum Purpose {
    Query,
    OtherPublic,
    Direct,
}

pub fn builder(purpose: Purpose) -> Result<ClientBuilder, String> {
    if purpose == Purpose::Direct {
        return Ok(ClientBuilder::new().no_proxy());
    }
    let stored = {
        let guard = vault::lock_storage().map_err(|_| "PROXY_STORAGE_ERROR")?;
        read(&guard)?
    };
    stored.settings.apply(purpose)
}

#[tauri::command]
pub async fn desktop_proxy_get() -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(|| {
        let guard = vault::lock_storage().map_err(|_| "PROXY_STORAGE_ERROR")?;
        Ok(read(&guard)?.view())
    })
    .await
    .map_err(|_| "PROXY_STORAGE_ERROR")?
}

#[tauri::command]
pub async fn desktop_proxy_set(expected_revision: String, config: Settings) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let guard = vault::lock_storage().map_err(|_| "PROXY_STORAGE_ERROR")?;
        let stored = read(&guard)?.update(&expected_revision, config)?;
        guard.put_atomic_setting(KEY, &stored).map_err(|_| "PROXY_STORAGE_ERROR")?;
        Ok(stored.view())
    })
    .await
    .map_err(|_| "PROXY_STORAGE_ERROR")?
}

fn with_desktop_password(
    mut body: Value,
    source: &Endpoint,
    source_revision: &str,
    saved: StoredSettings,
) -> Result<Value, String> {
    let ep = &saved.settings.endpoint;
    if saved.revision != source_revision
        || source.protocol != ep.protocol
        || source.host != ep.host
        || source.port != ep.port
        || source.username != ep.username
        || body["username"].as_str() != Some(&ep.username)
    {
        return Err("PROXY_SOURCE_CHANGED".into());
    }
    if ep.protocol == Protocol::Https || body["scheme"] == "https" {
        return Err("PROXY_COPY_HTTPS".into());
    }
    let host = body["host"].as_str().ok_or("INVALID_PROXY")?;
    if body["op"] != "proxy.put"
        || body["credential_action"] != "replace"
        || !matches!(body["scheme"].as_str(), Some("http" | "socks5"))
        || !valid_host(host)
        || body.get("password").is_some()
    {
        return Err("INVALID_PROXY".into());
    }
    let normalized = host.trim_end_matches('.').to_ascii_lowercase();
    let addr = url::Host::parse(&normalized).ok();
    if normalized == "localhost"
        || normalized.ends_with(".localhost")
        || matches!(addr, Some(url::Host::Ipv4(ip)) if ip.is_loopback() || ip.is_unspecified())
        || normalized
            .trim_matches(['[', ']'])
            .parse::<std::net::Ipv6Addr>()
            .is_ok_and(|ip| {
                ip.is_loopback()
                    || ip.is_unspecified()
                    || ip.to_ipv4_mapped().is_some_and(|ip| ip.is_loopback())
            })
    {
        return Err("PROXY_LOOPBACK".into());
    }
    body["password"] = Value::String(saved.settings.password.ok_or("PROXY_SOURCE_CHANGED")?);
    Ok(body)
}

#[tauri::command]
pub async fn device_proxy_copy_desktop(
    path: String,
    expected_device_id: String,
    body: Value,
    source: Endpoint,
    source_revision: String,
) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        if expected_device_id.is_empty() {
            return Err("DEVICE_ID_MISMATCH".into());
        }
        let request = {
            let guard = vault::lock_storage().map_err(|_| "PROXY_STORAGE_ERROR")?;
            with_desktop_password(body, &source, &source_revision, read(&guard)?)?
        };
        crate::credential_device::raw_rpc_bound(&path, &request, Some(&expected_device_id))
    })
    .await
    .map_err(|_| "DEVICE_PROXY_TASK")?
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{BufRead, BufReader, Read, Write};
    use std::net::{TcpListener, TcpStream};
    use std::time::Duration;

    fn settings(protocol: Protocol, port: u16) -> Settings {
        Settings {
            endpoint: Endpoint {
                protocol,
                host: "127.0.0.1".into(),
                port,
                username: "user".into(),
            },
            password: Some("pw%40".into()),
            enabled: true,
            other_http: false,
        }
    }

    fn proxy_exchange(
        protocol: Protocol,
        purpose: Purpose,
        inspect: impl FnOnce(TcpStream) + Send + 'static,
    ) {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let mut config = settings(protocol, listener.local_addr().unwrap().port());
        config.other_http = purpose == Purpose::OtherPublic;
        let client = config
            .apply(purpose)
            .unwrap()
            .timeout(Duration::from_secs(3))
            .build()
            .unwrap();
        let request = std::thread::spawn(move || client.get("https://quota.invalid/usage").send());
        listener.set_nonblocking(true).unwrap();
        let deadline = std::time::Instant::now() + Duration::from_secs(4);
        let socket = loop {
            match listener.accept() {
                Ok((socket, _)) => break socket,
                Err(err)
                    if err.kind() == std::io::ErrorKind::WouldBlock
                        && std::time::Instant::now() < deadline =>
                {
                    std::thread::sleep(Duration::from_millis(10))
                }
                Err(_) => panic!("client did not contact the configured proxy"),
            }
        };
        socket.set_nonblocking(false).unwrap();
        socket
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();
        inspect(socket);
        assert!(request.join().unwrap().is_err());
    }

    #[test]
    fn query_uses_authenticated_connect() {
        proxy_exchange(Protocol::Http, Purpose::Query, |mut stream| {
            let mut headers = String::new();
            let mut reader = BufReader::new(&stream);
            loop {
                let mut line = String::new();
                assert!(reader.read_line(&mut line).unwrap() > 0);
                if line == "\r\n" {
                    break;
                }
                headers.push_str(&line);
            }
            assert!(headers.starts_with("CONNECT quota.invalid:443 HTTP/1.1"));
            use base64::Engine;
            let encoded = base64::engine::general_purpose::STANDARD.encode(b"user:pw%40");
            assert!(headers.lines().filter_map(|line| line.split_once(':')).any(
                |(name, value)| name.eq_ignore_ascii_case("proxy-authorization")
                    && value.trim() == format!("Basic {encoded}")
            ));
            stream
                .write_all(
                    b"HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n",
                )
                .unwrap();
        });
    }

    #[test]
    fn socks5_sends_password_and_remote_domain() {
        proxy_exchange(Protocol::Socks5, Purpose::Query, |mut stream| {
            let mut greeting = [0; 2];
            stream.read_exact(&mut greeting).unwrap();
            assert_eq!(greeting[0], 5);
            let mut methods = vec![0; greeting[1] as usize];
            stream.read_exact(&mut methods).unwrap();
            assert!(methods.contains(&2));
            stream.write_all(&[5, 2]).unwrap();
            let mut auth = [0; 12];
            stream.read_exact(&mut auth).unwrap();
            assert_eq!(&auth, b"\x01\x04user\x05pw%40");
            stream.write_all(&[1, 0]).unwrap();
            let mut connect = [0; 20];
            stream.read_exact(&mut connect).unwrap();
            assert_eq!(&connect, b"\x05\x01\x00\x03\x0dquota.invalid\x01\xbb");
        });
    }

    #[test]
    fn https_proxy_starts_tls_before_connect() {
        proxy_exchange(Protocol::Https, Purpose::OtherPublic, |mut stream| {
            let mut record = [0; 3];
            stream.read_exact(&mut record).unwrap();
            assert_eq!(&record[..2], &[22, 3]);
        });
    }

    #[test]
    fn copy_validates_both_endpoints_and_masks_password() {
        let body = json!({"op":"proxy.put","scheme":"http","host":"proxy.lan","port":3128,
            "expected_revision":4,"credential_action":"replace","username":"user"});
        let stored = |protocol, port| StoredSettings {
            revision: "saved".into(),
            settings: settings(protocol, port),
        };
        let source = settings(Protocol::Http, 3128).endpoint;
        let saved = stored(Protocol::Http, 3128);
        assert!(saved.view().get("password").is_none());
        assert_eq!(saved.view()["hasPassword"], true);
        let result = with_desktop_password(body.clone(), &source, "saved", saved).unwrap();
        assert_eq!(result["password"], "pw%40");
        assert_eq!(result["host"], "proxy.lan");
        let https_source = settings(Protocol::Https, 3128).endpoint;
        assert_eq!(
            with_desktop_password(body.clone(), &https_source, "saved", stored(Protocol::Https, 3128)).unwrap_err(),
            "PROXY_COPY_HTTPS"
        );
        assert_eq!(
            with_desktop_password(body.clone(), &source, "saved", stored(Protocol::Http, 9999)).unwrap_err(),
            "PROXY_SOURCE_CHANGED"
        );
        for host in ["localhost", "127.0.0.1", "[::1]", "::ffff:127.0.0.1"] {
            let mut request = body.clone();
            request["host"] = json!(host);
            assert_eq!(
                with_desktop_password(request, &source, "saved", stored(Protocol::Http, 3128)).unwrap_err(),
                "PROXY_LOOPBACK"
            );
        }
    }

    #[test]
    fn revision_rejects_a_stale_save_before_password_inheritance() {
        let saved = StoredSettings::new(settings(Protocol::Http, 3128));
        let old_revision = saved.revision.clone();
        let mut new = settings(Protocol::Http, 9999);
        new.password = Some("new-secret".into());
        let saved = saved.update(&old_revision, new).unwrap();
        assert_ne!(saved.revision, old_revision);
        let mut stale = settings(Protocol::Http, 3128);
        stale.password = None;
        assert_eq!(saved.update(&old_revision, stale).err().as_deref(), Some("PROXY_DESKTOP_REVISION_CONFLICT"));
    }

    #[test]
    fn copy_rejects_a_password_change_at_the_same_endpoint() {
        let old = StoredSettings::new(settings(Protocol::Http, 3128));
        let revision = old.revision.clone();
        let source = settings(Protocol::Http, 3128).endpoint;
        let mut changed = settings(Protocol::Http, 3128);
        changed.password = Some("new-secret".into());
        let saved = old.update(&revision, changed).unwrap();
        let body = json!({"op":"proxy.put","scheme":"http","host":"proxy.lan","port":3128,
            "expected_revision":4,"credential_action":"replace","username":"user"});
        assert_eq!(
            with_desktop_password(body, &source, &revision, saved).unwrap_err(),
            "PROXY_SOURCE_CHANGED",
        );
    }

    #[test]
    fn largest_escaped_proxy_config_fits_a_windows_credential_blob() {
        let mut config = settings(Protocol::Http, 65535);
        config.endpoint.host = ["a".repeat(63), "b".repeat(63), "c".repeat(63), "d".repeat(61)].join(".");
        config.endpoint.username = "\"\\".repeat(127) + "\"";
        config.password = Some("\\\"".repeat(127) + "\\");
        assert_eq!(config.endpoint.host.len(), 253);
        assert_eq!(config.endpoint.username.len(), 255);
        assert_eq!(config.password.as_deref().unwrap().len(), 255);
        let saved = StoredSettings::default().update("0", config).unwrap();
        let raw = serde_json::to_vec(&saved).unwrap();
        assert!(raw.len() <= 2560);
        let roundtrip: StoredSettings = serde_json::from_slice(&raw).unwrap();
        assert_eq!(roundtrip.settings.password, saved.settings.password);
        assert_eq!(roundtrip.settings.endpoint.username, saved.settings.endpoint.username);
    }

    #[test]
    fn save_rejects_hosts_that_reqwest_would_reject() {
        let mut config = settings(Protocol::Http, 8080);
        config.endpoint.host = "999.999".into();
        assert_eq!(StoredSettings::default().update("0", config).err().as_deref(), Some("INVALID_PROXY"));
    }

    #[test]
    fn other_http_bypasses_proxy_by_default() {
        let origin = TcpListener::bind("127.0.0.1:0").unwrap();
        let proxy = TcpListener::bind("127.0.0.1:0").unwrap();
        let config = settings(Protocol::Http, proxy.local_addr().unwrap().port());
        let target = format!("http://{}/", origin.local_addr().unwrap());
        let worker = std::thread::spawn(move || {
            let (mut stream, _) = origin.accept().unwrap();
            let mut data = [0; 512];
            stream.read(&mut data).unwrap();
            stream
                .write_all(b"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n")
                .unwrap();
        });
        let response = config
            .apply(Purpose::OtherPublic)
            .unwrap()
            .timeout(Duration::from_secs(3))
            .build()
            .unwrap()
            .get(target)
            .send()
            .unwrap();
        assert_eq!(response.status(), 204);
        worker.join().unwrap();
        proxy.set_nonblocking(true).unwrap();
        assert!(proxy.accept().is_err());
    }
}
