use crate::{engine, vault};
use base64::{engine::general_purpose::URL_SAFE_NO_PAD, Engine};
use rand::RngCore;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::{
    collections::HashMap,
    io::{Read, Write},
    net::{TcpListener, TcpStream},
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc, LazyLock, Mutex,
    },
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
#[derive(Clone, Serialize, Deserialize)]
pub struct Profile {
    pub provider: String,
    pub client_id: String,
    #[serde(default)]
    pub client_secret: String,
    pub scopes: String,
}
#[derive(Clone)]
struct Session {
    account: String,
    draft: Option<crate::accounts::Account>,
    credential_version: String,
    profile: Profile,
    state: String,
    verifier: String,
    redirect: String,
    started: Instant,
}
enum Outcome {
    Waiting,
    Exchanging,
    Complete(Value),
    Error(String),
}
struct Pending {
    session: Session,
    draft_credentials: Mutex<Option<Value>>,
    outcome: Mutex<Outcome>,
    cancelled: AtomicBool,
    listener_closed: AtomicBool,
}
type Exchange = Arc<dyn Fn(&Pending, String) -> Result<Value, String> + Send + Sync>;
static SESSIONS: LazyLock<Mutex<HashMap<String, Arc<Pending>>>> =
    LazyLock::new(|| Mutex::new(HashMap::new()));
const TTL: Duration = Duration::from_secs(300);
impl Pending {
    fn active(&self) -> bool {
        self.session.started.elapsed() < TTL
            && self
                .outcome
                .lock()
                .is_ok_and(|state| matches!(*state, Outcome::Waiting | Outcome::Exchanging))
    }
    fn claim(&self) -> bool {
        let Ok(mut state) = self.outcome.lock() else {
            return false;
        };
        if self.cancelled.load(Ordering::Acquire)
            || self.session.started.elapsed() >= TTL
            || !matches!(*state, Outcome::Waiting)
        {
            return false;
        }
        *state = Outcome::Exchanging;
        true
    }
    fn waiting(&self) -> bool {
        self.outcome
            .lock()
            .is_ok_and(|state| matches!(*state, Outcome::Waiting))
    }
    fn fail(&self, error: &str) {
        if let Ok(mut state) = self.outcome.lock() {
            if matches!(*state, Outcome::Waiting | Outcome::Exchanging) {
                self.cancelled.store(true, Ordering::Release);
                *state = Outcome::Error(error.into());
            }
        }
    }
    fn result(&self) -> Result<Value, String> {
        if self.session.started.elapsed() >= TTL {
            self.fail("OAUTH_EXPIRED");
        }
        let state = self.outcome.lock().map_err(|_| "OAUTH_BUSY")?;
        Ok(match &*state {
            Outcome::Waiting | Outcome::Exchanging => {
                json!({"state":"waiting","callback_received":matches!(*state, Outcome::Exchanging),"account":self.session.account,"provider":self.session.profile.provider})
            }
            Outcome::Complete(value) => value.clone(),
            Outcome::Error(error) => {
                json!({"state":"error","error":error,"account":self.session.account,"provider":self.session.profile.provider})
            }
        })
    }
}
fn complete_exchange(pending: &Pending, input: String, exchange: &Exchange) {
    if pending.cancelled.load(Ordering::Acquire) {
        return;
    }
    if pending.session.started.elapsed() >= TTL {
        pending.fail("OAUTH_EXPIRED");
        return;
    }
    let result = exchange(pending, input);
    if let Ok(mut state) = pending.outcome.lock() {
        if matches!(*state, Outcome::Exchanging) {
            *state = match result {
                Ok(value) => Outcome::Complete(value),
                Err(error) => Outcome::Error(error),
            };
        }
    }
}
fn launch_exchange(pending: Arc<Pending>, input: String, exchange: Exchange) {
    let failure = pending.clone();
    if thread::Builder::new()
        .name("aqm-oauth-exchange".into())
        .spawn(move || complete_exchange(&pending, input, &exchange))
        .is_err()
    {
        failure.fail("OAUTH_TASK");
    }
}
fn commit_authorization(
    pending: &Pending,
    save: impl FnOnce() -> Result<(), String>,
    result: Value,
) -> Result<Value, String> {
    let _guard = vault::lock_account(&pending.session.account)?;
    let mut outcome = pending.outcome.lock().map_err(|_| "OAUTH_BUSY")?;
    if pending.cancelled.load(Ordering::Acquire) || !matches!(*outcome, Outcome::Exchanging) {
        return Err("OAUTH_CANCELLED".into());
    }
    if pending.session.started.elapsed() >= TTL {
        return Err("OAUTH_EXPIRED".into());
    }
    save()?;
    *outcome = Outcome::Complete(result.clone());
    Ok(result)
}
fn browser_reply(socket: &mut TcpStream, valid: bool, denied: bool) {
    let body = if denied {
        "Authorization declined. Return to ManaPool to try again."
    } else if valid {
        "Authorization received. You can close this page and return to ManaPool."
    } else {
        "Invalid authorization callback."
    };
    let _ = socket.set_write_timeout(Some(Duration::from_millis(200)));
    let response = format!("HTTP/1.1 {}\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", if valid {"200 OK"} else {"400 Bad Request"}, body.len(), body);
    let _ = socket.write_all(response.as_bytes());
}
fn read_browser(socket: &mut TcpStream, pending: &Pending) -> Result<String, String> {
    socket
        .set_read_timeout(Some(Duration::from_millis(100)))
        .map_err(|_| "OAUTH_CALLBACK")?;
    let deadline = Instant::now() + Duration::from_secs(2);
    let mut bytes = Vec::new();
    let mut chunk = [0u8; 512];
    loop {
        if pending.cancelled.load(Ordering::Acquire) {
            return Err("OAUTH_CANCELLED".into());
        }
        if Instant::now() >= deadline || pending.session.started.elapsed() >= TTL {
            return Err("OAUTH_CALLBACK".into());
        }
        match socket.read(&mut chunk) {
            Ok(0) => return Err("OAUTH_CALLBACK".into()),
            Ok(n) => {
                bytes.extend_from_slice(&chunk[..n]);
                if bytes.len() > 8192 {
                    return Err("OAUTH_CALLBACK".into());
                }
            }
            Err(error)
                if matches!(
                    error.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                ) =>
            {
                continue
            }
            Err(_) => return Err("OAUTH_CALLBACK".into()),
        }
        if bytes.windows(4).any(|value| value == b"\r\n\r\n") {
            break;
        }
    }
    let input = std::str::from_utf8(&bytes).map_err(|_| "OAUTH_CALLBACK")?;
    let parts: Vec<_> = input
        .lines()
        .next()
        .ok_or("OAUTH_CALLBACK")?
        .split_whitespace()
        .collect();
    if parts.len() != 3
        || parts[0] != "GET"
        || !parts[1].starts_with('/')
        || !matches!(parts[2], "HTTP/1.0" | "HTTP/1.1")
    {
        return Err("OAUTH_CALLBACK".into());
    }
    url::Url::parse(&pending.session.redirect)
        .map_err(|_| "OAUTH_CALLBACK")?
        .join(parts[1])
        .map(|value| value.to_string())
        .map_err(|_| "OAUTH_CALLBACK".into())
}
fn launch_listener(
    pending: Arc<Pending>,
    listener: Option<TcpListener>,
    exchange: Exchange,
) -> Result<(), String> {
    let failure = pending.clone();
    thread::Builder::new()
        .name("aqm-oauth-callback".into())
        .spawn(move || {
            let mut listener = listener;
            loop {
                if pending.cancelled.load(Ordering::Acquire) || !pending.active() {
                    break;
                }
                if !pending.waiting() {
                    drop(listener.take());
                    pending.listener_closed.store(true, Ordering::Release);
                    thread::sleep(Duration::from_millis(20));
                    continue;
                }
                let Some(server) = listener.as_ref() else {
                    thread::sleep(Duration::from_millis(20));
                    continue;
                };
                match server.accept() {
                    Ok((mut socket, peer)) => {
                        let input = if peer.ip().is_loopback() {
                            read_browser(&mut socket, &pending)
                        } else {
                            Err("OAUTH_PEER".into())
                        };
                        let validated = input
                            .as_ref()
                            .map_err(Clone::clone)
                            .and_then(|value| validated_callback(value, &pending.session));
                        match validated {
                            Ok(code) => {
                                if !pending.claim() {
                                    browser_reply(&mut socket, false, false);
                                    continue;
                                }
                                drop(listener.take());
                                pending.listener_closed.store(true, Ordering::Release);
                                browser_reply(&mut socket, true, code.is_none());
                                drop(socket);
                                if code.is_none() {
                                    pending.fail("OAUTH_DENIED");
                                    return;
                                }
                                launch_exchange(pending.clone(), input.unwrap(), exchange.clone());
                            }
                            Err(_) => browser_reply(&mut socket, false, false),
                        }
                    }
                    Err(error) if error.kind() == std::io::ErrorKind::WouldBlock => {
                        thread::sleep(Duration::from_millis(20))
                    }
                    Err(_) => {
                        pending.fail("OAUTH_CALLBACK");
                        break;
                    }
                }
            }
            drop(listener);
            pending.listener_closed.store(true, Ordering::Release);
            if pending.session.started.elapsed() >= TTL {
                pending.fail("OAUTH_EXPIRED");
            }
        })
        .map_err(|_| {
            failure.listener_closed.store(true, Ordering::Release);
            "OAUTH_TASK".to_string()
        })?;
    Ok(())
}
fn cancel_pending(pending: &Pending) {
    pending.fail("OAUTH_CANCELLED");
    pending.cancelled.store(true,Ordering::Release);
    if let Ok(mut credentials)=pending.draft_credentials.lock(){*credentials=None;}
    vault::discard_draft(&pending.session.account);
    // The listener uses short interruptible reads. No global lock is held here.
    let deadline = Instant::now() + Duration::from_millis(400);
    while !pending.listener_closed.load(Ordering::Acquire) && Instant::now() < deadline {
        thread::sleep(Duration::from_millis(5));
    }
}
fn random() -> String {
    let mut b = [0u8; 32];
    rand::thread_rng().fill_bytes(&mut b);
    URL_SAFE_NO_PAD.encode(b)
}
fn endpoints(provider: &str) -> Result<(&'static str, &'static str), String> {
    match provider {
        "codex" => Ok((
            "https://auth.openai.com/oauth/authorize",
            "https://auth.openai.com/oauth/token",
        )),
        "claude" => Ok((
            "https://claude.com/cai/oauth/authorize",
            "https://platform.claude.com/v1/oauth/token",
        )),
        "antigravity" => Ok((
            "https://accounts.google.com/o/oauth2/v2/auth",
            "https://oauth2.googleapis.com/token",
        )),
        _ => Err("OAUTH_PROVIDER".into()),
    }
}
const OAUTH_CONFIGS: [(&str, &str); 3] = [
    ("codex", "openid profile email offline_access"),
    ("claude", "user:profile user:inference user:sessions:claude_code user:mcp_servers"),
    (
        "antigravity",
        "https://www.googleapis.com/auth/cloud-platform https://www.googleapis.com/auth/userinfo.email https://www.googleapis.com/auth/userinfo.profile",
    ),
];

// Published desktop client registration from cockpit-tools at 2c75cd700e5ac569b0ca989019f9a03c9d753c0b.
// https://github.com/jlcodes99/cockpit-tools/blob/2c75cd700e5ac569b0ca989019f9a03c9d753c0b/src-tauri/src/modules/oauth.rs#L3-L4
const ANTIGRAVITY_PUBLIC_CLIENT_ID: &str = "1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com";
const ANTIGRAVITY_PUBLIC_CLIENT_SECRET: &str = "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";

fn public_client_id(provider: &str) -> Option<&'static str> {
    match provider {
        "codex" => Some("app_EMoamEEZ73f0CkXaXp7hrann"),
        "claude" => Some("9d1c250a-e61b-44d9-88ed-5944d1962f5e"),
        "antigravity" => Some(ANTIGRAVITY_PUBLIC_CLIENT_ID),
        _ => None,
    }
}

fn client_setting(provider: &str, setting: &str) -> Option<String> {
    let name = format!("MANAPOOL_OAUTH_{}_{}", provider.to_ascii_uppercase(), setting);
    std::env::var(name).ok().filter(|value| !value.trim().is_empty())
}

fn configured_profile(
    profile: Profile,
    configured_id: Option<&str>,
    configured_secret: Option<&str>,
) -> Result<Profile, String> {
    let public_id = public_client_id(&profile.provider);
    let client_id = configured_id.or(public_id);
    let public_secret = (profile.provider == "antigravity" && client_id == public_id)
        .then_some(ANTIGRAVITY_PUBLIC_CLIENT_SECRET);
    let client_secret = configured_secret.or(public_secret);
    resolve_profile(profile, client_id, client_secret)
}

fn resolve_profile(
    mut profile: Profile,
    configured_id: Option<&str>,
    configured_secret: Option<&str>,
) -> Result<Profile, String> {
    if profile.client_id.is_empty() {
        profile.client_id = configured_id.ok_or("OAUTH_CLIENT_UNCONFIGURED")?.to_owned();
    }
    if profile.client_secret.is_empty() && Some(profile.client_id.as_str()) == configured_id {
        profile.client_secret = configured_secret.unwrap_or_default().to_owned();
    }
    if profile.provider == "antigravity" && profile.client_secret.is_empty() {
        return Err("OAUTH_CLIENT_UNCONFIGURED".into());
    }
    if profile.client_id.trim().is_empty()
        || profile.client_id.len() > 512
        || profile.client_secret.len() > 512
        || profile.scopes.len() > 2048
        || profile.client_id.chars().any(char::is_control)
        || profile.client_secret.chars().any(char::is_control)
        || profile.scopes.chars().any(char::is_control)
    {
        return Err("OAUTH_PROFILE".into());
    }
    Ok(profile)
}

#[tauri::command]
pub fn oauth_profiles() -> Value {
    Value::Array(
        OAUTH_CONFIGS.iter().map(|&(provider, scopes)| {
            json!({
                "provider": provider,
                "client_id": client_setting(provider, "CLIENT_ID")
                    .or_else(|| public_client_id(provider).map(str::to_owned))
                    .unwrap_or_default(),
                "scopes": scopes,
            })
        }).collect(),
    )
}

#[tauri::command]
pub fn oauth_start(account: String, profile: Profile, draft: Option<crate::accounts::Account>) -> Result<Value, String> {
    let (auth, _) = endpoints(&profile.provider)?;
    let configured_id = client_setting(&profile.provider, "CLIENT_ID");
    let configured_secret = client_setting(&profile.provider, "CLIENT_SECRET");
    let profile = configured_profile(profile, configured_id.as_deref(), configured_secret.as_deref())?;

    let credential_version = {
        let _guard = vault::lock_account(&account)?;
        let metadata=if let Some(d)=&draft {if d.id!=account || crate::accounts::get(&account).is_ok(){return Err("OAUTH_DRAFT_ACCOUNT".into());}crate::accounts::prepare_draft(d.clone())?}else{crate::accounts::get(&account)?};
        if metadata.provider != profile.provider {
            return Err("AUTH_METHOD_MISMATCH".into());
        }
        vault::version(&format!("account:{account}"))?
    };
    let expired: Vec<_> = SESSIONS
        .lock()
        .map_err(|_| "OAUTH_BUSY")?
        .values()
        .filter(|pending| pending.session.started.elapsed() >= TTL)
        .cloned()
        .collect();
    for pending in expired {
        pending.fail("OAUTH_EXPIRED");
        cancel_pending(&pending);
    }
    let mut sessions = SESSIONS.lock().map_err(|_| "OAUTH_BUSY")?;
    sessions.retain(|_, s| s.session.started.elapsed() < Duration::from_secs(600));
    if sessions
        .values()
        .any(|s| s.session.profile.provider == profile.provider && s.active())
    {
        return Err("OAUTH_ALREADY_PENDING".into());
    }
    let listener = if profile.provider == "claude" {
        None
    } else {
        let port = if profile.provider == "codex" { 1455 } else { 0 };
        let l = TcpListener::bind(("127.0.0.1", port)).map_err(|_| "OAUTH_CALLBACK_PORT_BUSY")?;
        l.set_nonblocking(true).map_err(|_| "OAUTH_LISTENER")?;
        Some(l)
    };
    let redirect = match &listener {
        Some(l) => format!(
            "http://localhost:{}/{}",
            l.local_addr().map_err(|_| "OAUTH_LISTENER")?.port(),
            if profile.provider == "codex" {
                "auth/callback"
            } else {
                "oauth-callback"
            }
        ),
        None => "https://platform.claude.com/oauth/code/callback".into(),
    };
    let state = random();
    let verifier = random();
    let challenge = URL_SAFE_NO_PAD.encode(Sha256::digest(verifier.as_bytes()));
    let id = random();
    let mut u = url::Url::parse(auth).unwrap();
    u.query_pairs_mut().extend_pairs([
        ("response_type", "code"),
        ("client_id", &profile.client_id),
        ("redirect_uri", &redirect),
        ("scope", &profile.scopes),
        ("state", &state),
        ("code_challenge", &challenge),
        ("code_challenge_method", "S256"),
    ]);
    if profile.provider == "antigravity" {
        u.query_pairs_mut()
            .extend_pairs([("access_type", "offline"), ("prompt", "consent")]);
    }
    if profile.provider == "claude" {
        u.query_pairs_mut().append_pair("code", "true");
    }
    if profile.provider == "codex" {
        u.query_pairs_mut().extend_pairs([
            ("id_token_add_organizations", "true"),
            ("codex_cli_simplified_flow", "true"),
        ]);
    }
    let manual = listener.is_none();
    let pending = Arc::new(Pending {
        session: Session {
            account,
            draft,
            credential_version,
            profile,
            state,
            verifier,
            redirect,
            started: Instant::now(),
        },
        outcome: Mutex::new(Outcome::Waiting),
        draft_credentials: Mutex::new(None),
        cancelled: AtomicBool::new(false),
        listener_closed: AtomicBool::new(manual),
    });
    sessions.insert(id.clone(), pending.clone());
    drop(sessions);
    if launch_listener(pending.clone(), listener, Arc::new(exchange)).is_err() {
        pending.fail("OAUTH_TASK");
        SESSIONS.lock().map_err(|_| "OAUTH_BUSY")?.remove(&id);
        return Err("OAUTH_TASK".into());
    }
    open_pending(&id, &pending, u.as_str(), |url| {
        open::that(url).map_err(|_| ())
    })?;
    Ok(json!({"session":id,"manual":manual,"expires_in":300,"authorization_url":u.as_str()}))
}
fn open_pending(
    id: &str,
    pending: &Pending,
    url: &str,
    open: impl FnOnce(&str) -> Result<(), ()>,
) -> Result<(), String> {
    if open(url).is_err() {
        cancel_pending(pending);
        SESSIONS.lock().map_err(|_| "OAUTH_BUSY")?.remove(id);
        return Err("BROWSER_OPEN".into());
    }
    Ok(())
}
fn validated_callback(input: &str, s: &Session) -> Result<Option<(String, String)>, String> {
    if input.len() > 8192 {
        return Err("CALLBACK_URL_REQUIRED".into());
    }
    if s.profile.provider == "claude" && !input.contains("://") {
        let (code, state) = input
            .trim()
            .split_once('#')
            .ok_or("CLAUDE_CODE_AND_STATE_REQUIRED")?;
        if code.is_empty() || code.len() > 4096 || state != s.state {
            return Err("OAUTH_STATE".into());
        }
        return Ok(Some((code.into(), state.into())));
    }
    let u = url::Url::parse(input).map_err(|_| "CALLBACK_URL_REQUIRED")?;
    let expected = url::Url::parse(&s.redirect).unwrap();
    if u.scheme() != expected.scheme()
        || u.host_str() != expected.host_str()
        || u.port_or_known_default() != expected.port_or_known_default()
        || u.path() != expected.path()
        || u.username() != expected.username()
        || u.password() != expected.password()
    {
        return Err("CALLBACK_REDIRECT".into());
    }
    let pairs: Vec<_> = u.query_pairs().collect();
    let field = |key: &str| -> Result<String, String> {
        let v: Vec<_> = pairs.iter().filter(|(k, _)| k == key).collect();
        if v.len() != 1 {
            return Err("CALLBACK_FIELDS".into());
        }
        Ok(v[0].1.to_string())
    };
    let state = field("state")?;
    if state != s.state {
        return Err("OAUTH_STATE".into());
    }
    if pairs.iter().any(|(key, _)| key == "error") {
        let error = field("error")?;
        if error.is_empty() || pairs.iter().any(|(key, _)| key == "code") {
            return Err("CALLBACK_FIELDS".into());
        }
        return Ok(None);
    }
    let code = field("code")?;
    if code.is_empty() || code.len() > 4096 {
        return Err("OAUTH_CODE".into());
    }
    Ok(Some((code, state)))
}
fn callback(input: &str, s: &Session) -> Result<(String, String), String> {
    validated_callback(input, s)?.ok_or("OAUTH_DENIED".into())
}
fn exchange(pending: &Pending, input: String) -> Result<Value, String> {
    let s = &pending.session;
    let (code, state) = callback(&input, s)?;
    let (_, token) = endpoints(&s.profile.provider)?;
    let mut fields = vec![
        ("grant_type", "authorization_code".to_owned()),
        ("client_id", s.profile.client_id.clone()),
        ("code", code),
        ("redirect_uri", s.redirect.clone()),
        ("code_verifier", s.verifier.clone()),
    ];
    if !s.profile.client_secret.is_empty() {
        fields.push(("client_secret", s.profile.client_secret.clone()));
    }
    if s.profile.provider == "claude" {
        fields.push(("state", state));
    }
    let c = engine::client_for(crate::proxy::Purpose::OtherPublic)?;
    let request = c.post(token);
    let request = if s.profile.provider == "claude" {
        request.json(&fields.iter().cloned().collect::<HashMap<_, _>>())
    } else {
        request.form(&fields)
    };
    let response = request.send().map_err(|_| "OAUTH_NETWORK")?;
    if !response.status().is_success() {
        return Err("OAUTH_EXCHANGE_REJECTED".into());
    }
    let mut bytes = Vec::new();
    response
        .take(32769)
        .read_to_end(&mut bytes)
        .map_err(|_| "OAUTH_RESPONSE")?;
    if bytes.len() > 32768 {
        return Err("OAUTH_RESPONSE_LIMIT".into());
    }
    let r: Value = serde_json::from_slice(&bytes).map_err(|_| "OAUTH_RESPONSE")?;
    let access = r["access_token"]
        .as_str()
        .filter(|s| !s.is_empty())
        .ok_or("OAUTH_ACCESS_TOKEN")?;
    let mut credentials = json!({"access_token":access,"client_id":s.profile.client_id,"token_url":token,"expires_at":SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs()+r["expires_in"].as_u64().unwrap_or(3600)});
    if let Some(t) = r["refresh_token"].as_str() {
        credentials["refresh_token"] = json!(t)
    }
    let mut identity = r["account"]["email_address"]
        .as_str()
        .or_else(|| r["account"]["email"].as_str())
        .or_else(|| r["email"].as_str())
        .map(str::to_owned);
    if s.profile.provider == "codex" {
        if let Some(payload) = r["id_token"].as_str().unwrap_or(access).split('.').nth(1) {
            if let Ok(bytes) = URL_SAFE_NO_PAD.decode(payload.trim_end_matches('=')) {
                if let Ok(claims) = serde_json::from_slice::<Value>(&bytes) {
                    // Display hint only: decoded claims never authorize, merge or key an account.
                    identity = claims["email"].as_str().map(str::to_owned).or(identity);
                    if let Some(id) =
                        claims["https://api.openai.com/auth"]["chatgpt_account_id"].as_str()
                    {
                        credentials["account_id"] = json!(id);
                    }
                }
            }
        }
    }
    if !s.profile.client_secret.is_empty() {
        credentials["client_secret"] = json!(s.profile.client_secret)
    }
    let result = json!({"state":"complete","account":s.account,"provider":s.profile.provider,"expires_at":credentials["expires_at"],"identity_hint":identity.filter(|s| s.len()<=192 && !s.chars().any(char::is_control)),"needs_project_model":false});
    commit_authorization(
        pending,
        || {
            if s.draft.is_some() {
                *pending.draft_credentials.lock().map_err(|_|"OAUTH_BUSY")?=Some(credentials.clone());
                return Ok(());
            }
            if crate::accounts::get(&s.account)?.provider != s.profile.provider {
                return Err("OAUTH_ACCOUNT_CHANGED".into());
            }
            if vault::version(&format!("account:{}", s.account))? != s.credential_version {
                return Err("OAUTH_CREDENTIAL_CHANGED_RESTART".into());
            }
            vault::save_browser_authorization(&s.account, &credentials)
        },
        result,
    )
}
#[tauri::command]
pub async fn oauth_probe(session:String,query:engine::Query,commit:Option<bool>,account:Option<crate::accounts::Account>)->Result<Value,String>{
 tauri::async_runtime::spawn_blocking(move||{
  let p=SESSIONS.lock().map_err(|_|"OAUTH_BUSY")?.get(&session).cloned().ok_or("OAUTH_SESSION")?;
  if p.cancelled.load(Ordering::Acquire)||p.session.started.elapsed()>=TTL{return Err("OAUTH_EXPIRED".into());}
  let draft=p.session.draft.clone().ok_or("OAUTH_NOT_DRAFT")?;
  let account=account.unwrap_or(draft.clone());
  if account.id!=draft.id||account.provider!=draft.provider{return Err("OAUTH_DRAFT_ACCOUNT".into());}
  let c=p.draft_credentials.lock().map_err(|_|"OAUTH_BUSY")?.clone().ok_or("OAUTH_NOT_COMPLETE")?;
  let result=vault::probe(account,c,query,commit.unwrap_or(false),Some(&p.cancelled))?;
  if commit.unwrap_or(false){*p.draft_credentials.lock().map_err(|_|"OAUTH_BUSY")?=None;}
  Ok(result)
 }).await.map_err(|_|"OAUTH_TASK")?
}
#[tauri::command]
pub async fn oauth_finish(session: String, callback_url: Option<String>) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || finish(&session, callback_url, Arc::new(exchange)))
        .await
        .map_err(|_| "OAUTH_TASK")?
}
fn finish(
    session: &str,
    callback_url: Option<String>,
    exchange: Exchange,
) -> Result<Value, String> {
    let pending = SESSIONS
        .lock()
        .map_err(|_| "OAUTH_BUSY")?
        .get(session)
        .cloned()
        .ok_or("OAUTH_SESSION")?;
    let result = pending.result()?;
    if result["state"] != "waiting" || result["callback_received"] == true {
        return Ok(result);
    }
    if let Some(input) = callback_url {
        let code = validated_callback(&input, &pending.session)?;
        if pending.claim() {
            if code.is_none() {
                pending.fail("OAUTH_DENIED");
                cancel_pending(&pending);
            } else {
                launch_exchange(pending.clone(), input, exchange);
            }
        }
    }
    pending.result()
}
#[tauri::command]
pub fn oauth_cancel(session: String) -> Result<(), String> {
    let pending = SESSIONS
        .lock()
        .map_err(|_| "OAUTH_BUSY")?
        .get(&session)
        .cloned();
    if let Some(pending) = pending {
        cancel_pending(&pending);
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::{atomic::AtomicUsize, Condvar};
    static TEST_LOCK: Mutex<()> = Mutex::new(());
    fn pending(
        provider: &str,
        listen: bool,
        elapsed: Duration,
    ) -> (String, Arc<Pending>, Option<TcpListener>) {
        let listener = if listen {
            let server = TcpListener::bind(("127.0.0.1", 0)).unwrap();
            server.set_nonblocking(true).unwrap();
            Some(server)
        } else {
            None
        };
        let redirect = listener
            .as_ref()
            .map(|server| {
                format!(
                    "http://localhost:{}/{}",
                    server.local_addr().unwrap().port(),
                    if provider == "antigravity" { "oauth-callback" } else { "auth/callback" },
                )
            })
            .unwrap_or_else(|| "https://platform.claude.com/oauth/code/callback".into());
        let id = random();
        let value = Arc::new(Pending {
            session: Session {
                account: "acc_test_background".into(),
                draft: None,
                credential_version: "absent".into(),
                profile: Profile {
                    provider: provider.into(),
                    client_id: "test".into(),
                    client_secret: "".into(),
                    scopes: "".into(),
                },
                state: "test-state".into(),
                verifier: "test-verifier".into(),
                redirect,
                started: Instant::now() - elapsed,
            },
            outcome: Mutex::new(Outcome::Waiting),
            draft_credentials: Mutex::new(None),
            cancelled: AtomicBool::new(false),
            listener_closed: AtomicBool::new(!listen),
        });
        SESSIONS.lock().unwrap().insert(id.clone(), value.clone());
        (id, value, listener)
    }
    fn browser(pending: &Pending, query: &str, fragmented: bool) -> String {
        let redirect = url::Url::parse(&pending.session.redirect).unwrap();
        let mut socket = TcpStream::connect(("127.0.0.1", redirect.port().unwrap())).unwrap();
        socket
            .set_read_timeout(Some(Duration::from_secs(2)))
            .unwrap();
        let request = format!(
            "GET {}?{} HTTP/1.1\r\nHost: localhost\r\n\r\n",
            redirect.path(),
            query
        );
        if fragmented {
            let cut = request.len() / 2;
            socket.write_all(&request.as_bytes()[..cut]).unwrap();
            thread::sleep(Duration::from_millis(15));
            socket.write_all(&request.as_bytes()[cut..]).unwrap();
        } else {
            socket.write_all(request.as_bytes()).unwrap();
        }
        let mut response = String::new();
        socket.read_to_string(&mut response).unwrap();
        response
    }
    fn wait(pending: &Pending, state: &str) -> Value {
        let deadline = Instant::now() + Duration::from_secs(2);
        loop {
            let result = pending.result().unwrap();
            if result["state"] == state {
                return result;
            }
            assert!(
                Instant::now() < deadline,
                "OAuth did not reach {state}: {result}"
            );
            thread::sleep(Duration::from_millis(5));
        }
    }
    fn immediate(count: Arc<AtomicUsize>) -> Exchange {
        Arc::new(move |pending, _| {
            count.fetch_add(1, Ordering::SeqCst);
            commit_authorization(
                pending,
                || Ok(()),
                json!({"state":"complete","account":pending.session.account,"identity_hint":"test@example.com"}),
            )
        })
    }
    #[test]
    fn default_desktop_profile_is_ready_and_public_metadata_omits_secret() {
        let profile = Profile {
            provider: "antigravity".into(),
            client_id: String::new(),
            client_secret: String::new(),
            scopes: "fixture".into(),
        };
        let configured = configured_profile(profile.clone(), None, None).unwrap();
        assert!(configured.client_id == ANTIGRAVITY_PUBLIC_CLIENT_ID);
        assert!(configured.client_secret == ANTIGRAVITY_PUBLIC_CLIENT_SECRET);
        assert!(configured_profile(profile.clone(), Some("own-registration"), None).is_err());
        let overridden = configured_profile(profile, Some("own-registration"), Some("fixture-secret")).unwrap();
        assert_eq!(overridden.client_id, "own-registration");
        assert_eq!(overridden.client_secret, "fixture-secret");

        let profiles = oauth_profiles();
        let public_profile = profiles.as_array().unwrap().iter()
            .find(|profile| profile["provider"] == "antigravity")
            .unwrap();
        assert!(public_profile["client_id"].as_str().is_some_and(|id| !id.is_empty()));
        assert!(public_profile.get("client_secret").is_none());
    }

    #[test]
    fn environment_secret_is_bound_to_its_client_id() {
        let profile = Profile {
            provider: "antigravity".into(),
            client_id: String::new(),
            client_secret: String::new(),
            scopes: "fixture".into(),
        };
        assert!(resolve_profile(profile.clone(), None, None).is_err());
        assert!(resolve_profile(profile.clone(), Some("registered-app"), None).is_err());

        let configured = resolve_profile(profile.clone(), Some("registered-app"), Some("fixture-secret")).unwrap();
        assert_eq!(configured.client_id, "registered-app");
        assert_eq!(configured.client_secret, "fixture-secret");

        let custom = Profile { client_id: "another-app".into(), ..profile };
        assert!(resolve_profile(custom, Some("registered-app"), Some("fixture-secret")).is_err());
    }

    #[test]
    fn validates_state_redirect_and_duplicates() {
        let s = Session {
            account: "acc_test".into(),
            draft: None,
            credential_version: "absent".into(),
            profile: Profile {
                provider: "codex".into(),
                client_id: "x".into(),
                client_secret: "".into(),
                scopes: "".into(),
            },
            state: "abc".into(),
            verifier: "v".into(),
            redirect: "http://localhost:1455/auth/callback".into(),
            started: Instant::now(),
        };
        assert!(callback("http://localhost:1455/auth/callback?code=x&state=abc", &s).is_ok());
        for url in [
            "http://localhost:1455/auth/callback?code=x&state=no",
            "http://evil.com/auth/callback?code=x&state=abc",
            "http://localhost:1455/auth/callback?code=x&state=abc&state=abc",
        ] {
            assert!(callback(url, &s).is_err());
        }
    }
    #[test]
    fn background_browser_finishes_without_manual_poll_and_exchanges_once() {
        let _serial = TEST_LOCK.lock().unwrap();
        let (id, pending, listener) = pending("codex", true, Duration::ZERO);
        let calls = Arc::new(AtomicUsize::new(0));
        let saved = Arc::new(AtomicUsize::new(0));
        let gate = Arc::new((Mutex::new(false), Condvar::new()));
        let (calls2, saved2, gate2) = (calls.clone(), saved.clone(), gate.clone());
        let exchange: Exchange = Arc::new(move |pending, _| {
            calls2.fetch_add(1, Ordering::SeqCst);
            let (lock, changed) = &*gate2;
            let mut ready = lock.lock().unwrap();
            while !*ready {
                ready = changed.wait(ready).unwrap();
            }
            drop(ready);
            commit_authorization(
                pending,
                || {
                    saved2.fetch_add(1, Ordering::SeqCst);
                    Ok(())
                },
                json!({"state":"complete","account":pending.session.account,"identity_hint":"browser@example.com"}),
            )
        });
        launch_listener(pending.clone(), listener, exchange.clone()).unwrap();
        // The browser gets its response before token exchange finishes, without oauth_finish.
        assert!(
            browser(&pending, "code=test-code&state=test-state", true).starts_with("HTTP/1.1 200")
        );
        assert_eq!(saved.load(Ordering::SeqCst), 0);
        let status = finish(&id, None, exchange.clone()).unwrap();
        assert_eq!(status["state"], "waiting");
        assert_eq!(status["callback_received"], true);
        let repeated = format!(
            "{}?code=test-code&state=test-state",
            pending.session.redirect
        );
        assert_eq!(
            finish(&id, Some(repeated), exchange.clone()).unwrap()["state"],
            "waiting"
        );
        let (lock, changed) = &*gate;
        *lock.lock().unwrap() = true;
        changed.notify_all();
        let completed = wait(&pending, "complete");
        assert_eq!(completed["identity_hint"], "browser@example.com");
        assert_eq!(finish(&id, None, exchange).unwrap(), completed);
        assert_eq!(calls.load(Ordering::SeqCst), 1);
        assert_eq!(saved.load(Ordering::SeqCst), 1);
        SESSIONS.lock().unwrap().remove(&id);
    }
    #[test]
    fn invalid_state_is_retryable_but_provider_denial_releases_session_and_port() {
        let _serial = TEST_LOCK.lock().unwrap();
        let (id, pending, listener) = pending("codex", true, Duration::ZERO);
        let calls = Arc::new(AtomicUsize::new(0));
        launch_listener(pending.clone(), listener, immediate(calls.clone())).unwrap();
        assert!(browser(&pending, "code=x&state=wrong", false).starts_with("HTTP/1.1 400"));
        assert!(pending.active());
        assert_eq!(calls.load(Ordering::SeqCst), 0);
        assert!(
            browser(&pending, "error=access_denied&state=test-state", true)
                .starts_with("HTTP/1.1 200")
        );
        let result = wait(&pending, "error");
        assert_eq!(result["error"], "OAUTH_DENIED");
        assert!(!pending.active());
        let port = url::Url::parse(&pending.session.redirect)
            .unwrap()
            .port()
            .unwrap();
        let rebound = TcpListener::bind(("127.0.0.1", port)).unwrap();
        drop(rebound);
        assert!(!SESSIONS
            .lock()
            .unwrap()
            .values()
            .any(|value| value.session.profile.provider == "codex" && value.active()));
        assert_eq!(finish(&id, None, immediate(calls.clone())).unwrap(), result);
        assert_eq!(calls.load(Ordering::SeqCst), 0);
        SESSIONS.lock().unwrap().remove(&id);
        let (next, next_pending, next_listener) = self::pending("codex", true, Duration::ZERO);
        launch_listener(
            next_pending.clone(),
            next_listener,
            immediate(calls.clone()),
        )
        .unwrap();
        assert!(
            browser(&next_pending, "code=new&state=test-state", false).starts_with("HTTP/1.1 200")
        );
        wait(&next_pending, "complete");
        assert_eq!(calls.load(Ordering::SeqCst), 1);
        SESSIONS.lock().unwrap().remove(&next);
    }
    #[test]
    fn cancellation_during_exchange_prevents_persistence_and_late_completion() {
        let _serial = TEST_LOCK.lock().unwrap();
        let (id, pending, listener) = pending("codex", true, Duration::ZERO);
        let saved = Arc::new(AtomicUsize::new(0));
        let gate = Arc::new((Mutex::new(false), Condvar::new()));
        let (entered_tx, entered_rx) = std::sync::mpsc::channel();
        let (saved2, gate2) = (saved.clone(), gate.clone());
        let exchange: Exchange = Arc::new(move |pending, _| {
            entered_tx.send(()).unwrap();
            let (lock, changed) = &*gate2;
            let mut ready = lock.lock().unwrap();
            while !*ready {
                ready = changed.wait(ready).unwrap();
            }
            drop(ready);
            commit_authorization(
                pending,
                || {
                    saved2.fetch_add(1, Ordering::SeqCst);
                    Ok(())
                },
                json!({"state":"complete"}),
            )
        });
        launch_listener(pending.clone(), listener, exchange.clone()).unwrap();
        browser(&pending, "code=x&state=test-state", false);
        entered_rx.recv_timeout(Duration::from_secs(2)).unwrap();
        oauth_cancel(id.clone()).unwrap();
        assert_eq!(
            finish(&id, None, exchange).unwrap()["error"],
            "OAUTH_CANCELLED"
        );
        let (lock, changed) = &*gate;
        *lock.lock().unwrap() = true;
        changed.notify_all();
        thread::sleep(Duration::from_millis(50));
        assert_eq!(saved.load(Ordering::SeqCst), 0);
        assert_eq!(pending.result().unwrap()["state"], "error");
        SESSIONS.lock().unwrap().remove(&id);
    }
    #[test]
    fn expiry_and_browser_open_failure_cleanup_without_polling() {
        let _serial = TEST_LOCK.lock().unwrap();
        let (id, pending, listener) = pending("codex", true, TTL + Duration::from_secs(1));
        let calls = Arc::new(AtomicUsize::new(0));
        launch_listener(pending.clone(), listener, immediate(calls.clone())).unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        while !pending.listener_closed.load(Ordering::Acquire) {
            assert!(Instant::now() < deadline);
            thread::sleep(Duration::from_millis(5));
        }
        assert!(
            matches!(&*pending.outcome.lock().unwrap(),Outcome::Error(error) if error=="OAUTH_EXPIRED")
        );
        assert_eq!(calls.load(Ordering::SeqCst), 0);
        SESSIONS.lock().unwrap().remove(&id);
        let (id, pending, listener) = self::pending("codex", true, Duration::ZERO);
        let port = url::Url::parse(&pending.session.redirect)
            .unwrap()
            .port()
            .unwrap();
        launch_listener(pending.clone(), listener, immediate(calls)).unwrap();
        assert_eq!(
            open_pending(&id, &pending, "https://example.invalid", |_| Err(())).unwrap_err(),
            "BROWSER_OPEN"
        );
        assert!(!SESSIONS.lock().unwrap().contains_key(&id));
        assert!(pending.listener_closed.load(Ordering::Acquire));
        let rebound = TcpListener::bind(("127.0.0.1", port)).unwrap();
        drop(rebound);
    }
    #[test]
    fn manual_claude_callback_is_retryable_and_idempotent() {
        let _serial = TEST_LOCK.lock().unwrap();
        let (id, pending, listener) = pending("claude", false, Duration::ZERO);
        let calls = Arc::new(AtomicUsize::new(0));
        let exchange = immediate(calls.clone());
        launch_listener(pending.clone(), listener, exchange.clone()).unwrap();
        assert_eq!(
            finish(&id, None, exchange.clone()).unwrap()["state"],
            "waiting"
        );
        assert!(finish(&id, Some("code#wrong".into()), exchange.clone()).is_err());
        finish(&id, Some("code#test-state".into()), exchange.clone()).unwrap();
        wait(&pending, "complete");
        assert_eq!(
            finish(&id, Some("code#test-state".into()), exchange).unwrap()["state"],
            "complete"
        );
        assert_eq!(calls.load(Ordering::SeqCst), 1);
        SESSIONS.lock().unwrap().remove(&id);
    }

    #[test]
    #[ignore = "stdin fixture for the headless wizard e2e; no upstream exchange"]
    fn wizard_loopback_fixture_bridge() {
        use std::io::BufRead;
        let provider = std::env::var("AQM_TEST_OAUTH_PROVIDER").unwrap();
        assert!(matches!(provider.as_str(), "codex" | "antigravity"));
        let (session, pending, listener) = self::pending(&provider, true, Duration::ZERO);
        let gate = Arc::new((Mutex::new(None), Condvar::new()));
        let calls = Arc::new(AtomicUsize::new(0));
        let gate_worker = gate.clone();
        let calls_worker = calls.clone();
        let exchange: Exchange = Arc::new(move |pending, input| {
            calls_worker.fetch_add(1, Ordering::SeqCst);
            let (code, _) = callback(&input, &pending.session)?;
            assert_eq!(code, "synthetic-code");
            let (lock, changed) = &*gate_worker;
            let mut result = lock.lock().unwrap();
            while result.is_none() {
                result = changed.wait(result).unwrap();
            }
            if result.take() == Some(false) {
                return Err("OAUTH_NETWORK".into());
            }
            commit_authorization(
                pending,
                || Ok(()),
                json!({"state":"complete","identity_hint":"synthetic@example.test"}),
            )
        });
        launch_listener(pending.clone(), listener, exchange.clone()).unwrap();
        println!(
            "AQM_FIXTURE_READY {}",
            json!({"redirect":pending.session.redirect})
        );
        std::io::stdout().flush().unwrap();
        for line in std::io::stdin().lock().lines() {
            let line = line.unwrap();
            let command: Value = serde_json::from_str(&line).unwrap();
            let reply = match command["op"].as_str().unwrap() {
                "status" => finish(&session, command["callback"].as_str().map(str::to_owned), exchange.clone()).unwrap(),
                "release" => {
                    let (lock, changed) = &*gate;
                    *lock.lock().unwrap() = command["success"].as_bool();
                    changed.notify_all();
                    json!({"ok":true})
                }
                "calls" => json!({"calls":calls.load(Ordering::SeqCst)}),
                "close" => {
                    oauth_cancel(session.clone()).unwrap();
                    break;
                }
                _ => panic!("unexpected fixture operation"),
            };
            println!("AQM_FIXTURE_REPLY {reply}");
            std::io::stdout().flush().unwrap();
        }
        SESSIONS.lock().unwrap().remove(&session);
    }
}
