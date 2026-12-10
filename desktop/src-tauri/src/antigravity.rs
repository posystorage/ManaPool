//! Explicit desktop initialization. A token rotation shares the ownership lock with device transfers.
use serde::Serialize;
use serde_json::{json, Value};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const DAILY: &str = "https://daily-cloudcode-pa.googleapis.com";
const PROD: &str = "https://cloudcode-pa.googleapis.com";
const TOKEN: &str = "https://oauth2.googleapis.com/token";
const MAX_POLLS: usize = 8;

#[derive(Clone)]
struct Snapshot {
    account: crate::accounts::Account,
    version: String,
    credentials: Value,
}
trait Store {
    fn load(&self, id: &str) -> Result<Snapshot, String>;
    fn commit(&self, snapshot: &mut Snapshot) -> Result<(), String>;
    fn rotate(&self, snapshot: &mut Snapshot, renew: impl FnOnce(&mut Snapshot) -> Result<(), String>) -> Result<(), String> {
        renew(snapshot)?;
        self.commit(snapshot)
    }
}
struct VaultStore;
impl Store for VaultStore {
    fn rotate(&self, snapshot: &mut Snapshot, renew: impl FnOnce(&mut Snapshot) -> Result<(), String>) -> Result<(), String> {
        let id = snapshot.account.id.clone();
        let _guard = crate::vault::lock_account(&id)?;
        let key = format!("account:{id}");
        if crate::accounts::get(&id)? != snapshot.account || crate::vault::version(&key)? != snapshot.version {
            return Err("AUTH_CREDENTIALS_CHANGED".into());
        }
        snapshot.credentials = crate::vault::credentials(&id)?;
        renew(snapshot)?;
        crate::vault::save_credentials(&id, &snapshot.credentials)?;
        snapshot.version = crate::vault::version(&key)?;
        Ok(())
    }
    fn load(&self, id: &str) -> Result<Snapshot, String> {
        let _guard = crate::vault::lock_account(id)?;
        let account = crate::accounts::get(id)?;
        if account.provider != "antigravity" {
            return Err("AUTH_METHOD_MISMATCH".into());
        }
        let credentials = crate::vault::credentials(id)?;
        let version = crate::vault::version(&format!("account:{id}"))?;
        Ok(Snapshot {
            account,
            version,
            credentials,
        })
    }
    fn commit(&self, snapshot: &mut Snapshot) -> Result<(), String> {
        let id = &snapshot.account.id;
        let _guard = crate::vault::lock_account(id)?;
        if crate::accounts::get(id)? != snapshot.account {
            return Err("AUTH_ACCOUNT_CHANGED".into());
        }
        crate::vault::credentials(id)?; // Recheck desktop ownership before writing.
        if crate::vault::version(&format!("account:{id}"))? != snapshot.version {
            return Err("AUTH_CREDENTIALS_CHANGED".into());
        }
        crate::vault::save_credentials(id, &snapshot.credentials)?;
        snapshot.version = crate::vault::version(&format!("account:{id}"))?;
        Ok(())
    }
}
#[derive(Clone)]
struct Request {
    method: &'static str,
    url: String,
    token: String,
    body: Value,
    form: bool,
    timeout: Duration,
}
trait Http {
    fn send(&self, request: Request) -> Result<(u16, Value), String>;
}
struct Network(reqwest::blocking::Client);
impl Http for Network {
    fn send(&self, r: Request) -> Result<(u16, Value), String> {
        use std::io::Read;
        let mut request = self
            .0
            .request(
                if r.method == "GET" {
                    reqwest::Method::GET
                } else {
                    reqwest::Method::POST
                },
                &r.url,
            )
            .timeout(r.timeout)
            .header("Accept-Encoding", "identity")
            .header("User-Agent", user_agent())
            .header("x-goog-api-client", "gl-node/22.21.1");
        if r.form {
            let fields: Vec<(&str, &str)> = r
                .body
                .as_object()
                .ok_or("ANTIGRAVITY_REQUEST")?
                .iter()
                .filter_map(|(k, v)| v.as_str().map(|v| (k.as_str(), v)))
                .collect();
            request = request.form(&fields);
        } else {
            request = request
                .bearer_auth(&r.token)
                .header("Content-Type", "application/json");
            if r.method != "GET" {
                request = request.json(&r.body);
            }
        }
        let response = request.send().map_err(|_| "ANTIGRAVITY_NETWORK")?;
        let status = response.status().as_u16();
        if !(200..300).contains(&status) {
            return Ok((status, Value::Null));
        }
        let mut bytes = Vec::new();
        response
            .take(65537)
            .read_to_end(&mut bytes)
            .map_err(|_| "ANTIGRAVITY_RESPONSE")?;
        if bytes.len() > 65536 {
            return Err("ANTIGRAVITY_RESPONSE_LIMIT".into());
        }
        Ok((
            status,
            serde_json::from_slice(&bytes).map_err(|_| "ANTIGRAVITY_RESPONSE")?,
        ))
    }
}
trait Clock {
    fn now(&self) -> u64;
    fn elapsed(&self) -> Duration;
    fn delay(&self);
}
struct RealClock(Instant);
impl Clock for RealClock {
    fn now(&self) -> u64 {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_secs()
    }
    fn elapsed(&self) -> Duration {
        self.0.elapsed()
    }
    fn delay(&self) {
        std::thread::sleep(Duration::from_millis(500));
    }
}
fn platform() -> String {
    let os = match std::env::consts::OS {
        "windows" => "WINDOWS",
        "macos" => "DARWIN",
        _ => "LINUX",
    };
    let arch = if std::env::consts::ARCH == "aarch64" {
        "ARM64"
    } else {
        "AMD64"
    };
    format!("{os}_{arch}")
}
fn user_agent() -> String {
    let os = match std::env::consts::OS {
        "macos" => "darwin",
        os => os,
    };
    let arch = if std::env::consts::ARCH == "aarch64" {
        "arm64"
    } else {
        "amd64"
    };
    format!("antigravity/1.20.5 {os}/{arch} google-api-nodejs-client/10.3.0")
}
fn project(v: &Value) -> Option<String> {
    v.as_str()
        .or_else(|| v["id"].as_str())
        .map(str::trim)
        .filter(|s| !s.is_empty() && *s != "aicode-consumers")
        .map(str::to_owned)
}
fn text(v: &Value) -> Option<String> {
    v.as_str()
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(str::to_owned)
}
fn host(credentials: &Value) -> &'static str {
    if credentials["is_gcp_tos"] == true && project(&credentials["project_id"]).is_some() {
        PROD
    } else {
        DAILY
    }
}
fn metadata(p: Option<&str>) -> Value {
    let mut m = json!({"ideName":"antigravity","ideType":"ANTIGRAVITY","ideVersion":"1.20.5",
        "pluginVersion":env!("CARGO_PKG_VERSION"),"platform":platform(),"updateChannel":"stable","pluginType":"GEMINI"});
    if let Some(p) = p {
        m["duetProject"] = json!(p);
    }
    m
}
fn operation_path(v: &Value) -> Result<String, String> {
    let name = v.as_str().ok_or("ANTIGRAVITY_OPERATION_PATH")?;
    // Only the documented relative operations resource, with no URL syntax or dot segments.
    let tail = name
        .strip_prefix("operations/")
        .ok_or("ANTIGRAVITY_OPERATION_PATH")?;
    if tail.is_empty()
        || tail.len() > 256
        || !tail
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
    {
        return Err("ANTIGRAVITY_OPERATION_PATH".into());
    }
    Ok(format!("v1internal/{name}"))
}
fn refresh(
    s: &mut Snapshot,
    store: &impl Store,
    http: &impl Http,
    clock: &impl Clock,
    deadline: Option<Duration>,
) -> Result<(), String> {
    store.rotate(s, |snapshot| renew_credentials(snapshot, http, clock, deadline))
}
fn renew_credentials(
    s: &mut Snapshot, http: &impl Http, clock: &impl Clock, deadline: Option<Duration>,
) -> Result<(), String> {
    let c = &s.credentials;
    let refresh = text(&c["refresh_token"]).ok_or("AUTH_REFRESH_REQUIRED")?;
    let client = text(&c["client_id"]).ok_or("AUTH_CLIENT_REQUIRED")?;
    if c.get("token_url").is_some() && c["token_url"] != TOKEN {
        return Err("AUTH_TOKEN_URL_INVALID".into());
    }
    let mut body = json!({"grant_type":"refresh_token","refresh_token":refresh,"client_id":client});
    if let Some(secret) = text(&c["client_secret"]) {
        body["client_secret"] = json!(secret);
    }
    let (status, result) = http.send(Request {
        method: "POST",
        url: TOKEN.into(),
        token: String::new(),
        body,
        form: true,
        timeout: request_timeout(clock, deadline)?,
    })?;
    if status == 403 {
        return Err("AUTH_REFRESH_FORBIDDEN".into());
    }
    if status == 429 {
        return Err("AUTH_REFRESH_RATE_LIMITED".into());
    }
    if !(200..300).contains(&status) {
        return Err("AUTH_REFRESH_FAILED".into());
    }
    let access = text(&result["access_token"]).ok_or("AUTH_REFRESH_RESPONSE")?;
    let lifetime = result["expires_in"]
        .as_u64()
        .filter(|n| *n > 0)
        .ok_or("AUTH_REFRESH_RESPONSE")?;
    s.credentials["access_token"] = json!(access);
    s.credentials["expires_at"] = json!(clock.now().saturating_add(lifetime));
    if let Some(rotated) = text(&result["refresh_token"]) {
        s.credentials["refresh_token"] = json!(rotated);
    }
    Ok(())
}
fn request_timeout(clock: &impl Clock, deadline: Option<Duration>) -> Result<Duration, String> {
    match deadline {
        Some(end) => end
            .checked_sub(clock.elapsed())
            .filter(|d| !d.is_zero())
            .map(|d| d.min(Duration::from_secs(10)))
            .ok_or("ANTIGRAVITY_POLL_DEADLINE".into()),
        None => Ok(Duration::from_secs(10)),
    }
}
fn api(
    s: &mut Snapshot,
    store: &impl Store,
    http: &impl Http,
    clock: &impl Clock,
    refreshed_401: &mut bool,
    method: &'static str,
    base: &str,
    path: &str,
    body: Value,
    deadline: Option<Duration>,
) -> Result<Value, String> {
    loop {
        let token = text(&s.credentials["access_token"]).ok_or("AUTH_ACCESS_TOKEN")?;
        let (status, data) = http.send(Request {
            method,
            url: format!("{base}/{path}"),
            token,
            body: body.clone(),
            form: false,
            timeout: request_timeout(clock, deadline)?,
        })?;
        if status == 401 && !*refreshed_401 {
            *refreshed_401 = true;
            refresh(s, store, http, clock, deadline)?;
            continue;
        }
        if status == 401 {
            return Err("AUTH_ACCESS_REJECTED".into());
        }
        if status == 403 {
            return Err("ANTIGRAVITY_FORBIDDEN".into());
        }
        if status == 429 {
            return Err("ANTIGRAVITY_RATE_LIMITED".into());
        }
        if !(200..300).contains(&status) {
            return Err("ANTIGRAVITY_HTTP_FAILED".into());
        }
        return Ok(data);
    }
}
#[derive(Debug, Serialize)]
pub struct Prepared {
    ready: bool,
    project_available: bool,
    is_gcp_tos: bool,
    host: String,
    plan: Option<String>,
    status: &'static str,
}
fn prepare(
    id: &str,
    store: &impl Store,
    http: &impl Http,
    clock: &impl Clock,
) -> Result<Prepared, String> {
    let mut s = store.load(id)?;
    if text(&s.credentials["access_token"]).is_none()
        || s.credentials["expires_at"]
            .as_u64()
            .is_some_and(|expiry| expiry <= clock.now().saturating_add(60))
    {
        refresh(&mut s, store, http, clock, None)?;
    }
    let base = host(&s.credentials);
    let preferred = project(&s.credentials["project_id"]);
    let mut payload =
        json!({"metadata":metadata(preferred.as_deref()),"mode":"FULL_ELIGIBILITY_CHECK"});
    if let Some(p) = &preferred {
        payload["cloudaicompanionProject"] = json!(p);
    }
    let mut refreshed_401 = false;
    let load = api(
        &mut s,
        store,
        http,
        clock,
        &mut refreshed_401,
        "POST",
        base,
        "v1internal:loadCodeAssist",
        payload,
        None,
    )?;
    let allowed = load["allowedTiers"].as_array().cloned().unwrap_or_default();
    let selected = allowed
        .iter()
        .find(|t| t["isDefault"] == true && text(&t["id"]).is_some())
        .or_else(|| allowed.iter().find(|t| text(&t["id"]).is_some()));
    let plan = text(&load["paidTier"]["id"]).or_else(|| text(&load["currentTier"]["id"]));
    let tier = selected
        .and_then(|t| text(&t["id"]))
        .or_else(|| (!allowed.is_empty()).then(|| "LEGACY".into()))
        .or_else(|| plan.clone());
    let tos = load["currentTier"]["usesGcpTos"]
        .as_bool()
        .or_else(|| {
            allowed
                .iter()
                .find(|t| t["isDefault"] == true)
                .and_then(|t| t["usesGcpTos"].as_bool())
        })
        .unwrap_or(s.credentials["is_gcp_tos"] == true);
    let mut p = project(&load["cloudaicompanionProject"]).or(preferred);
    if p.is_none() {
        let tier = tier.as_ref().ok_or("ANTIGRAVITY_TIER_UNAVAILABLE")?;
        let mut operation = api(
            &mut s,
            store,
            http,
            clock,
            &mut refreshed_401,
            "POST",
            base,
            "v1internal:onboardUser",
            json!({"tierId":tier,"metadata":metadata(None)}),
            None,
        )?;
        let deadline = clock.elapsed().saturating_add(Duration::from_secs(20));
        for poll in 0..=MAX_POLLS {
            if !operation["error"].is_null() {
                return Err("ANTIGRAVITY_ONBOARD_FAILED".into());
            }
            if operation["done"] == true {
                p = project(&operation["response"]["cloudaicompanionProject"]);
                break;
            }
            let path = operation_path(&operation["name"])?;
            if poll == MAX_POLLS || clock.elapsed() >= deadline {
                break;
            }
            clock.delay();
            if clock.elapsed() >= deadline {
                break;
            }
            operation = match api(
                &mut s,
                store,
                http,
                clock,
                &mut refreshed_401,
                "GET",
                base,
                &path,
                Value::Null,
                Some(deadline),
            ) {
                Ok(data) => data,
                Err(error)
                    if error == "ANTIGRAVITY_POLL_DEADLINE"
                        || (error == "ANTIGRAVITY_NETWORK" && clock.elapsed() >= deadline) =>
                {
                    break
                }
                Err(error) => return Err(error),
            };
        }
    }
    s.credentials["project_id"] = json!(p);
    s.credentials["is_gcp_tos"] = json!(tos);
    store.commit(&mut s)?;
    let ready = p.is_some();
    Ok(Prepared {
        ready,
        project_available: ready,
        is_gcp_tos: tos,
        host: host(&s.credentials).into(),
        plan: plan.or(tier),
        status: if ready { "READY" } else { "PROJECT_PENDING" },
    })
}
#[tauri::command]
pub async fn antigravity_prepare(account: String) -> Result<Prepared, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let client = crate::engine::client_for(crate::proxy::Purpose::OtherPublic)?;
        prepare(
            &account,
            &VaultStore,
            &Network(client),
            &RealClock(Instant::now()),
        )
    })
    .await
    .map_err(|_| "ANTIGRAVITY_TASK_FAILED")?
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::{Cell, RefCell};
    struct Memory {
        current: RefCell<Snapshot>,
        commits: Cell<usize>,
        reject: Cell<bool>,
    }
    impl Memory {
        fn new(expiry: u64) -> Self {
            Self {
                current: RefCell::new(Snapshot {
                    account: crate::accounts::Account {
                        id: "synthetic".into(),
                        provider: "antigravity".into(),
                        account_name: "Synthetic".into(),
                        remark: String::new(),
                        enabled: true,
                        deploy_enabled: true,
                        hide_name_on_device: false,
                    },
                    version: "v0".into(),
                    credentials: json!({"access_token":"synthetic","refresh_token":"fake-refresh","client_id":"fake-client","expires_at":expiry}),
                }),
                commits: Cell::new(0),
                reject: Cell::new(false),
            }
        }
    }
    impl Store for Memory {
        fn load(&self, _: &str) -> Result<Snapshot, String> {
            Ok(self.current.borrow().clone())
        }
        fn commit(&self, s: &mut Snapshot) -> Result<(), String> {
            if self.reject.get() {
                return Err("AUTH_OWNED_BY_DEVICE_OR_TRANSFER_PENDING".into());
            }
            let mut current = self.current.borrow_mut();
            if current.account != s.account {
                return Err("AUTH_ACCOUNT_CHANGED".into());
            }
            if current.version != s.version {
                return Err("AUTH_CREDENTIALS_CHANGED".into());
            }
            self.commits.set(self.commits.get() + 1);
            s.version = format!("v{}", self.commits.get());
            *current = s.clone();
            Ok(())
        }
    }
    struct FakeHttp<'a> {
        responses: RefCell<std::collections::VecDeque<(u16, Value)>>,
        requests: RefCell<Vec<Request>>,
        store: &'a Memory,
    }
    impl<'a> FakeHttp<'a> {
        fn new(store: &'a Memory, responses: Vec<(u16, Value)>) -> Self {
            Self {
                responses: RefCell::new(responses.into()),
                requests: RefCell::new(Vec::new()),
                store,
            }
        }
    }
    impl Http for FakeHttp<'_> {
        fn send(&self, r: Request) -> Result<(u16, Value), String> {
            if r.token == "new-access" {
                assert_eq!(
                    self.store.current.borrow().credentials["refresh_token"],
                    "rotated"
                );
                assert!(self.store.commits.get() >= 1);
            }
            self.requests.borrow_mut().push(r);
            self.responses
                .borrow_mut()
                .pop_front()
                .ok_or("NO_SYNTHETIC_RESPONSE".into())
        }
    }
    struct FakeClock(Cell<u64>);
    impl Clock for FakeClock {
        fn now(&self) -> u64 {
            1000
        }
        fn elapsed(&self) -> Duration {
            Duration::from_millis(self.0.get())
        }
        fn delay(&self) {
            self.0.set(self.0.get() + 500);
        }
    }
    fn refreshed() -> (u16, Value) {
        (
            200,
            json!({"access_token":"new-access","refresh_token":"rotated","expires_in":3600}),
        )
    }
    #[test]
    fn projects_routing_and_metadata() {
        assert_eq!(project(&json!({"id":" p "})).as_deref(), Some("p"));
        assert!(project(&json!(" aicode-consumers ")).is_none());
        assert_eq!(
            host(&json!({"is_gcp_tos":true,"project_id":"aicode-consumers"})),
            DAILY
        );
        assert_eq!(host(&json!({"is_gcp_tos":true,"project_id":"p"})), PROD);
        let store = Memory::new(5000);
        let http = FakeHttp::new(
            &store,
            vec![(
                200,
                json!({"cloudaicompanionProject":{"id":"p"},"currentTier":{"id":"PAID","usesGcpTos":true}}),
            )],
        );
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert!(result.ready);
        assert_eq!(result.host, PROD);
        let requests = http.requests.borrow();
        assert!(requests[0].url.starts_with(DAILY));
        assert_eq!(requests[0].body["mode"], "FULL_ELIGIBILITY_CHECK");
        assert_eq!(requests[0].body["metadata"]["ideType"], "ANTIGRAVITY");
        assert!(!serde_json::to_string(&result)
            .unwrap()
            .contains("synthetic"));
    }
    #[test]
    fn expired_refresh_commit_survives_api_failure() {
        let store = Memory::new(1005);
        let http = FakeHttp::new(&store, vec![refreshed(), (500, Value::Null)]);
        assert_eq!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
            "ANTIGRAVITY_HTTP_FAILED"
        );
        assert_eq!(store.commits.get(), 1);
        assert_eq!(
            store.current.borrow().credentials["refresh_token"],
            "rotated"
        );
    }
    #[test]
    fn refresh_401_only_once() {
        let store = Memory::new(5000);
        let http = FakeHttp::new(
            &store,
            vec![(401, Value::Null), refreshed(), (401, Value::Null)],
        );
        assert_eq!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
            "AUTH_ACCESS_REJECTED"
        );
        assert_eq!(store.commits.get(), 1);
        assert_eq!(http.requests.borrow().len(), 3);
    }
    #[test]
    fn onboarding_default_tier_poll_and_project_commit() {
        let store = Memory::new(5000);
        let http = FakeHttp::new(
            &store,
            vec![
                (
                    200,
                    json!({"cloudaicompanionProject":"aicode-consumers","allowedTiers":[{"id":"FIRST"},{"id":"DEFAULT","isDefault":true,"usesGcpTos":true}]}),
                ),
                (200, json!({"name":"operations/synthetic_123","done":false})),
                (
                    200,
                    json!({"done":true,"response":{"cloudaicompanionProject":{"id":"new-project"}}}),
                ),
            ],
        );
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert!(result.ready);
        assert_eq!(result.host, PROD);
        let requests = http.requests.borrow();
        assert_eq!(requests[1].body["tierId"], "DEFAULT");
        assert_eq!(
            requests[2].url,
            format!("{DAILY}/v1internal/operations/synthetic_123")
        );
        assert_eq!(
            store.current.borrow().credentials["project_id"],
            "new-project"
        );
    }
    #[test]
    fn bounded_polling_and_subscription_fallback() {
        let store = Memory::new(5000);
        let mut responses = vec![(200, json!({"currentTier":{"id":"LEGACY"}}))];
        responses.extend(
            (0..=MAX_POLLS).map(|_| (200, json!({"name":"operations/pending","done":false}))),
        );
        let http = FakeHttp::new(&store, responses);
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert!(!result.ready);
        assert_eq!(result.status, "PROJECT_PENDING");
        assert_eq!(http.requests.borrow().len(), 2 + MAX_POLLS);
        assert_eq!(http.requests.borrow()[1].body["tierId"], "LEGACY");
    }
    #[test]
    fn operation_path_rejects_injection() {
        for name in [
            "https://evil/operations/id",
            "//evil/id",
            "operations/../id",
            "operations/a%2fb",
            "operations/a?token=x",
            "operations/a/b",
            "operations/",
        ] {
            assert!(operation_path(&json!(name)).is_err());
        }
    }
    #[test]
    fn stale_account_version_and_ownership_rejected() {
        let store = Memory::new(5000);
        let mut snapshot = store.load("synthetic").unwrap();
        store.current.borrow_mut().version = "replacement".into();
        assert_eq!(
            store.commit(&mut snapshot).unwrap_err(),
            "AUTH_CREDENTIALS_CHANGED"
        );
        store.current.borrow_mut().account.account_name = "Changed".into();
        assert_eq!(
            store.commit(&mut snapshot).unwrap_err(),
            "AUTH_ACCOUNT_CHANGED"
        );
        store.reject.set(true);
        assert_eq!(
            store.commit(&mut snapshot).unwrap_err(),
            "AUTH_OWNED_BY_DEVICE_OR_TRANSFER_PENDING"
        );
    }
    #[test]
    fn refresh_rejected_by_store_never_calls_provider_api() {
        let store = Memory::new(1000);
        store.reject.set(true);
        let http = FakeHttp::new(&store, vec![refreshed()]);
        assert_eq!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
            "AUTH_OWNED_BY_DEVICE_OR_TRANSFER_PENDING"
        );
        assert_eq!(http.requests.borrow().len(), 1);
        assert_eq!(http.requests.borrow()[0].url, TOKEN);
        assert_eq!(
            store.current.borrow().credentials["refresh_token"],
            "fake-refresh"
        );
    }
    #[test]
    fn first_allowed_tier_and_completed_without_project() {
        let store = Memory::new(5000);
        let http = FakeHttp::new(
            &store,
            vec![
                (
                    200,
                    json!({"allowedTiers":[{"id":"FIRST"},{"id":"SECOND"}]}),
                ),
                (
                    200,
                    json!({"done":true,"response":{"cloudaicompanionProject":"aicode-consumers"}}),
                ),
            ],
        );
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert_eq!(result.status, "PROJECT_PENDING");
        assert_eq!(http.requests.borrow()[1].body["tierId"], "FIRST");
    }
    #[test]
    fn onboard_error_and_missing_tier_are_stable() {
        let store = Memory::new(5000);
        let http = FakeHttp::new(&store, vec![(200, json!({}))]);
        assert_eq!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
            "ANTIGRAVITY_TIER_UNAVAILABLE"
        );
        let http = FakeHttp::new(
            &store,
            vec![
                (200, json!({"currentTier":{"id":"LEGACY"}})),
                (
                    200,
                    json!({"done":true,"error":{"message":"secret must not be returned"}}),
                ),
            ],
        );
        assert_eq!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
            "ANTIGRAVITY_ONBOARD_FAILED"
        );
    }
    #[test]
    fn imported_access_only_without_expiry_can_initialize() {
        let store = Memory::new(5000);
        store.current.borrow_mut().credentials = json!({"access_token":"synthetic"});
        let http = FakeHttp::new(&store, vec![(200, json!({"cloudaicompanionProject":"p"}))]);
        assert!(
            prepare("synthetic", &store, &http, &FakeClock(Cell::new(0)))
                .unwrap()
                .ready
        );
        assert_eq!(http.requests.borrow().len(), 1);
    }
    #[test]
    fn paid_plan_legacy_fallback_and_tos_reference_rules() {
        let store = Memory::new(5000);
        store.current.borrow_mut().credentials["is_gcp_tos"] = json!(true);
        let http = FakeHttp::new(
            &store,
            vec![
                (
                    200,
                    json!({"paidTier":{"id":"PAID"},"currentTier":{"id":"FREE"},
            "allowedTiers":[{"usesGcpTos":false}]}),
                ),
                (
                    200,
                    json!({"done":true,"response":{"cloudaicompanionProject":"p"}}),
                ),
            ],
        );
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert_eq!(result.plan.as_deref(), Some("PAID"));
        assert_eq!(http.requests.borrow()[1].body["tierId"], "LEGACY");
        assert!(result.is_gcp_tos); // Non-default tier cannot override saved ToS.
        let http = FakeHttp::new(
            &store,
            vec![(
                200,
                json!({"cloudaicompanionProject":"p",
            "allowedTiers":[{"id":"FIRST","usesGcpTos":true},{"isDefault":true,"usesGcpTos":false}]}),
            )],
        );
        let result = prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap();
        assert!(!result.is_gcp_tos);
        assert_eq!(result.host, DAILY);
    }
    #[test]
    fn forbidden_and_rate_limit_codes() {
        for (status, expected) in [
            (403, "ANTIGRAVITY_FORBIDDEN"),
            (429, "ANTIGRAVITY_RATE_LIMITED"),
        ] {
            let store = Memory::new(5000);
            let http = FakeHttp::new(&store, vec![(status, Value::Null)]);
            assert_eq!(
                prepare("synthetic", &store, &http, &FakeClock(Cell::new(0))).unwrap_err(),
                expected
            );
        }
    }
    #[test]
    fn poll_refresh_and_retry_share_deadline_budget() {
        struct BudgetHttp<'a> {
            inner: FakeHttp<'a>,
            clock: &'a FakeClock,
        }
        impl Http for BudgetHttp<'_> {
            fn send(&self, r: Request) -> Result<(u16, Value), String> {
                if r.method == "GET" {
                    assert_eq!(r.timeout, Duration::from_secs(10));
                    self.clock.0.set(19500);
                }
                if r.form {
                    assert_eq!(r.timeout, Duration::from_millis(500));
                    self.clock.0.set(20000);
                }
                self.inner.send(r)
            }
        }
        let store = Memory::new(5000);
        let clock = FakeClock(Cell::new(0));
        let http = BudgetHttp {
            inner: FakeHttp::new(
                &store,
                vec![
                    (200, json!({"currentTier":{"id":"LEGACY"}})),
                    (200, json!({"name":"operations/pending","done":false})),
                    (401, Value::Null),
                    refreshed(),
                ],
            ),
            clock: &clock,
        };
        let result = prepare("synthetic", &store, &http, &clock).unwrap();
        assert_eq!(result.status, "PROJECT_PENDING");
        assert_eq!(http.inner.requests.borrow().len(), 4);
        assert_eq!(
            store.current.borrow().credentials["refresh_token"],
            "rotated"
        );
    }
}
