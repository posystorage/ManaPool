//! Dedicated device/state login protocols, intentionally separate from OAuth PKCE.
use crate::{accounts::Account, engine, vault};
use serde_json::{json, Value};
use std::{
    collections::HashMap,
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc, LazyLock, Mutex,
    },
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
const GROK_CLIENT: &str = "b1a00492-073a-47ea-816f-4c329264a828";
const UA:&str="Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
struct Session {
    account: Account,
    draft: bool,
    version: String,
    started: Instant,
    ttl: Duration,
    cancelled: AtomicBool,
    state: Mutex<Value>,
    credentials: Mutex<Option<Value>>,
}
static SESSIONS: LazyLock<Mutex<HashMap<String, Arc<Session>>>> =
    LazyLock::new(|| Mutex::new(HashMap::new()));
fn now() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64
}
fn host(p: &str) -> Result<&'static str, String> {
    match p {
        "codebuddy" => Ok("https://www.codebuddy.ai"),
        "codebuddy-cn" => Ok("https://www.codebuddy.cn"),
        "workbuddy" => Ok("https://copilot.tencent.com"),
        _ => Err("PROVIDER_LOGIN_IMPORT_ONLY".into()),
    }
}
fn client() -> Result<reqwest::blocking::Client, String> {
    crate::proxy::builder(crate::proxy::Purpose::OtherPublic)?
        .timeout(Duration::from_secs(20))
        .redirect(reqwest::redirect::Policy::none())
        .user_agent(UA)
        .build()
        .map_err(|_| "PROVIDER_LOGIN_HTTP".into())
}
fn response(r: reqwest::blocking::Response) -> Result<Value, String> {
    use std::io::Read;
    if r.status().as_u16() == 429 {
        return Err("PROVIDER_LOGIN_RATE_LIMITED".into());
    }
    let mut bytes = Vec::new();
    r.take(65537)
        .read_to_end(&mut bytes)
        .map_err(|_| "PROVIDER_LOGIN_HTTP")?;
    if bytes.len() > 65536 {
        return Err("PROVIDER_LOGIN_RESPONSE_LIMIT".into());
    }
    serde_json::from_slice(&bytes).map_err(|_| "PROVIDER_LOGIN_RESPONSE".into())
}
fn safe_url(raw: &str, allowed: &str) -> Result<String, String> {
    let u = url::Url::parse(raw).map_err(|_| "PROVIDER_LOGIN_URL")?;
    if u.scheme() != "https"
        || u.host_str() != Some(allowed)
        || !u.username().is_empty()
        || u.password().is_some()
        || u.port().is_some_and(|p| p != 443)
    {
        return Err("PROVIDER_LOGIN_URL".into());
    }
    Ok(u.to_string())
}
fn xai_url(raw: &str) -> Result<String, String> {
    let u = url::Url::parse(raw).map_err(|_| "PROVIDER_LOGIN_URL")?;
    let h = u.host_str().ok_or("PROVIDER_LOGIN_URL")?;
    if h != "x.ai" && !h.ends_with(".x.ai") {
        return Err("PROVIDER_LOGIN_URL".into());
    }
    safe_url(raw, h)
}
#[derive(Debug, PartialEq)]
enum Decision {
    Wait,
    Slow,
    Complete,
    Error(&'static str),
}
fn decision(provider: &str, body: &Value) -> Decision {
    if provider == "grok" {
        return match body["error"].as_str() {
            Some("authorization_pending") => Decision::Wait,
            Some("slow_down") => Decision::Slow,
            Some("expired_token") => Decision::Error("PROVIDER_LOGIN_EXPIRED"),
            Some("access_denied") => Decision::Error("PROVIDER_LOGIN_DENIED"),
            Some(_) => Decision::Error("PROVIDER_LOGIN_REJECTED"),
            None if body["access_token"].as_str().is_some_and(|s| !s.is_empty()) => {
                Decision::Complete
            }
            None => Decision::Error("PROVIDER_LOGIN_RESPONSE"),
        };
    }
    if matches!(body["code"].as_i64(), Some(0 | 200))
        && body["data"]["accessToken"]
            .as_str()
            .or(body["data"]["access_token"].as_str())
            .is_some_and(|s| !s.is_empty())
    {
        Decision::Complete
    } else {
        Decision::Wait
    }
}
fn buddy_context(
    http: &reqwest::blocking::Client,
    provider: &str,
    state: &str,
    mut c: Value,
) -> Result<Value, String> {
    let at = c["accessToken"]
        .as_str()
        .or(c["access_token"].as_str())
        .ok_or("PROVIDER_LOGIN_RESPONSE")?;
    let mut req = http
        .get(format!("{}/v2/plugin/login/account", host(provider)?))
        .query(&[("state", state)])
        .bearer_auth(at)
        .header("X-No-User-Id", "true")
        .header("X-No-Enterprise-Id", "true")
        .header("X-No-Department-Info", "true");
    if let Some(domain) = c["domain"].as_str() {
        req = req.header("X-Domain", domain);
    }
    let body = response(req.send().map_err(|_| "PROVIDER_LOGIN_CONTEXT_REQUIRED")?)?;
    let data = &body["data"];
    if !matches!(body["code"].as_i64(), Some(0 | 200))
        || !data["uid"].as_str().is_some_and(|s| !s.is_empty())
    {
        return Err("PROVIDER_LOGIN_CONTEXT_REQUIRED_IMPORT_ACCOUNT".into());
    }
    for key in ["uid", "enterpriseId", "domain", "tenantId"] {
        if let Some(v) = data.get(key) {
            c[key] = v.clone();
        }
    }
    Ok(c)
}
fn text(v: &Value, k: &str) -> Result<String, String> {
    v[k].as_str()
        .filter(|s| !s.is_empty() && s.len() <= 8192)
        .map(str::to_owned)
        .ok_or("PROVIDER_LOGIN_RESPONSE".into())
}
fn session(id: &str) -> Result<Arc<Session>, String> {
    SESSIONS
        .lock()
        .map_err(|_| "PROVIDER_LOGIN_BUSY")?
        .get(id)
        .cloned()
        .ok_or("PROVIDER_LOGIN_SESSION".into())
}
fn active(s: &Session) -> bool {
    !s.cancelled.load(Ordering::Acquire) && s.started.elapsed() < s.ttl
}
fn open_login(s: &Session, url: &str, open: impl FnOnce(&str) -> Result<(), ()>) -> Result<(), String> {
    if open(url).is_err() {
        s.cancelled.store(true, Ordering::Release);
        failure(s, "BROWSER_OPEN");
        return Err("BROWSER_OPEN".into());
    }
    Ok(())
}
fn failure(s: &Session, e: &str) {
    if let Ok(mut state) = s.state.lock() {
        if state["state"] == "waiting" {
            *state = json!({"state":"error","error":e,"account":s.account.id,"provider":s.account.provider});
        }
    }
}
fn finish(s: &Session, raw: Value) -> Result<(), String> {
    let c = crate::provider_auth::normalize(&s.account.provider, raw)?;
    let _account = vault::lock_account(&s.account.id)?;
    let mut state = s.state.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")?;
    if !active(s) || state["state"] != "waiting" {
        return Err("PROVIDER_LOGIN_CANCELLED".into());
    }
    if s.draft {
        *s.credentials.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")? = Some(c);
    } else {
        authorization_guard(
            s,
            &crate::accounts::get(&s.account.id)?.provider,
            &vault::version(&format!("account:{}", s.account.id))?,
        )?;
        vault::save_browser_authorization(&s.account.id, &c)?;
    }
    *state = json!({"state":"complete","account":s.account.id,"provider":s.account.provider});
    Ok(())
}
fn authorization_guard(s: &Session, provider: &str, version: &str) -> Result<(), String> {
    if !active(s) {
        return Err("PROVIDER_LOGIN_CANCELLED".into());
    }
    if provider != s.account.provider {
        return Err("PROVIDER_LOGIN_ACCOUNT_CHANGED".into());
    }
    if version != s.version {
        return Err("PROVIDER_LOGIN_CREDENTIAL_CHANGED_RESTART".into());
    }
    Ok(())
}
fn poll(s: Arc<Session>, endpoint: String, secret: String, mut interval: u64) {
    let result = (|| -> Result<(), String> {
        let http = client()?;
        let mut failures = 0;
        loop {
            // Small cancellable waits bound cancellation latency without polling the service early.
            for _ in 0..interval.saturating_mul(4) {
                if !active(&s) {
                    return Err("PROVIDER_LOGIN_EXPIRED_OR_CANCELLED".into());
                }
                std::thread::sleep(Duration::from_millis(250));
            }
            let request_result = (|| -> Result<Value, String> {
                if s.account.provider == "grok" {
                    response(
                        http.post(&endpoint)
                            .form(&[
                                ("grant_type", "urn:ietf:params:oauth:grant-type:device_code"),
                                ("device_code", secret.as_str()),
                                ("client_id", GROK_CLIENT),
                            ])
                            .send()
                            .map_err(|_| "PROVIDER_LOGIN_HTTP")?,
                    )
                } else {
                    response(
                        http.get(&endpoint)
                            .query(&[("state", &secret)])
                            .header("X-No-Authorization", "true")
                            .header("X-No-User-Id", "true")
                            .header("X-No-Enterprise-Id", "true")
                            .header("X-No-Department-Info", "true")
                            .send()
                            .map_err(|_| "PROVIDER_LOGIN_HTTP")?,
                    )
                }
            })();
            let body = match request_result {
                Ok(body) => {
                    failures = 0;
                    body
                }
                Err(e) => {
                    failures += 1;
                    if failures >= 3 {
                        return Err(e);
                    }
                    interval = interval.saturating_add(5);
                    continue;
                }
            };
            match decision(&s.account.provider, &body) {
                Decision::Wait => continue,
                Decision::Slow => {
                    interval = interval.saturating_add(5);
                    continue;
                }
                Decision::Error(e) => return Err(e.into()),
                Decision::Complete => {
                    let mut c = if s.account.provider == "grok" {
                        body.clone()
                    } else {
                        buddy_context(&http, &s.account.provider, &secret, body["data"].clone())?
                    };
                    if let Some(n) = c["expiresIn"].as_i64().or(c["expires_in"].as_i64()) {
                        c["expires_at"] = json!(now().saturating_add(n.max(0)));
                    }
                    return finish(&s, c);
                }
            }
        }
    })();
    if let Err(e) = result {
        failure(&s, &e);
    }
}
#[tauri::command]
pub async fn provider_login_start(
    account: String,
    draft: Option<Account>,
) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move||{
 let (record,version)={let _account=vault::lock_account(&account)?;let record=if let Some(d)=draft.clone(){if d.id!=account||crate::accounts::get(&account).is_ok(){return Err("PROVIDER_LOGIN_DRAFT_ACCOUNT".into());}crate::accounts::prepare_draft(d)?}else{crate::accounts::get(&account)?};let version=vault::version(&format!("account:{account}"))?;(record,version)};
 if record.provider!="grok"{host(&record.provider)?;}
 let http=client()?;
 let (endpoint,secret,uri,complete,user_code,interval,ttl)=if record.provider=="grok"{
  let discovery=response(http.get("https://auth.x.ai/.well-known/openid-configuration").send().map_err(|_|"PROVIDER_LOGIN_HTTP")?)?;
  let endpoint=xai_url(&text(&discovery,"token_endpoint")?)?;
  let device=xai_url(&text(&discovery,"device_authorization_endpoint")?)?;
  let body=response(http.post(device).form(&[("client_id",GROK_CLIENT),("scope","openid profile email offline_access grok-cli:access api:access conversations:read conversations:write workspaces:read workspaces:write")]).send().map_err(|_|"PROVIDER_LOGIN_HTTP")?)?;
  let uri=xai_url(&text(&body,"verification_uri")?)?;
  let complete=body["verification_uri_complete"].as_str().map(xai_url).transpose()?;
  (endpoint,text(&body,"device_code")?,uri,complete,Some(text(&body,"user_code")?),body["interval"].as_u64().unwrap_or(5).max(5),body["expires_in"].as_u64().unwrap_or(600).clamp(1,1800))
 }else{let base=host(&record.provider)?;let platform=if record.provider=="workbuddy"{"workbuddy"}else{"ide"};
  let body=response(http.post(format!("{base}/v2/plugin/auth/state")).query(&[("platform",platform)]).header("X-No-Authorization","true").header("X-No-User-Id","true").header("X-No-Enterprise-Id","true").header("X-No-Department-Info","true").json(&json!({})).send().map_err(|_|"PROVIDER_LOGIN_HTTP")?)?;
  let data=&body["data"];let state=text(data,"state")?;let mut fallback=url::Url::parse(&format!("{base}/login")).map_err(|_|"PROVIDER_LOGIN_URL")?;fallback.query_pairs_mut().append_pair("state",&state);
  let raw=data["authUrl"].as_str().or(data["auth_url"].as_str()).or(data["url"].as_str()).unwrap_or(fallback.as_str());let allowed=url::Url::parse(base).unwrap();let uri=safe_url(raw,allowed.host_str().unwrap())?;
  (format!("{base}/v2/plugin/auth/token"),state,uri.clone(),Some(uri),None,2,600)
 };
 let id=format!("login_{:032x}",rand::random::<u128>());
 let s=Arc::new(Session{account:record.clone(),draft:draft.is_some(),version,started:Instant::now(),ttl:Duration::from_secs(ttl),cancelled:AtomicBool::new(false),state:Mutex::new(json!({"state":"waiting","account":record.id,"provider":record.provider})),credentials:Mutex::new(None)});
 {let mut sessions=SESSIONS.lock().map_err(|_|"PROVIDER_LOGIN_BUSY")?;sessions.retain(|_,s|active(s));if sessions.len()>=16{return Err("PROVIDER_LOGIN_LIMIT".into());}for old in sessions.values().filter(|old|old.account.id==account){old.cancelled.store(true,Ordering::Release);}sessions.insert(id.clone(),s.clone());}
 if let Err(error)=open_login(&s,complete.as_deref().unwrap_or(&uri),|url|open::that(url).map_err(|_|())) {
  SESSIONS.lock().map_err(|_|"PROVIDER_LOGIN_BUSY")?.remove(&id);
  return Err(error);
 }
 std::thread::spawn(move||poll(s,endpoint,secret,interval));
 Ok(json!({"session":id,"provider":record.provider,"verification_uri":uri,"verification_uri_complete":complete,"user_code":user_code,"interval_seconds":interval,"expires_in":ttl}))
 }).await.map_err(|_|"PROVIDER_LOGIN_TASK")?
}
#[tauri::command]
pub fn provider_login_status(session: String) -> Result<Value, String> {
    let s = self::session(&session)?;
    if !active(&s) {
        failure(&s, "PROVIDER_LOGIN_EXPIRED_OR_CANCELLED");
    }
    let v = s.state.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")?.clone();
    Ok(v)
}
#[tauri::command]
pub fn provider_login_cancel(session: String) -> Result<(), String> {
    let s = SESSIONS.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")?.get(&session).cloned();
    let Some(s) = s else { return Ok(()); };
    let mut state = s.state.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")?;
    s.cancelled.store(true, Ordering::Release);
    *s.credentials.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")? = None;
    *state = json!({"state":"error","error":"PROVIDER_LOGIN_CANCELLED","account":s.account.id,"provider":s.account.provider});
    vault::discard_draft(&s.account.id);
    Ok(())
}
#[tauri::command]
pub async fn provider_login_probe(
    session: String,
    query: engine::Query,
    commit: Option<bool>,
    account: Option<Account>,
) -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let s = self::session(&session)?;
        if !active(&s) || !s.draft {
            return Err("PROVIDER_LOGIN_NOT_DRAFT".into());
        }
        let account = account.unwrap_or(s.account.clone());
        if account.id != s.account.id || account.provider != s.account.provider {
            return Err("PROVIDER_LOGIN_DRAFT_ACCOUNT".into());
        }
        let c = s
            .credentials
            .lock()
            .map_err(|_| "PROVIDER_LOGIN_BUSY")?
            .clone()
            .ok_or("PROVIDER_LOGIN_NOT_COMPLETE")?;
        let result = vault::probe(
            account,
            c,
            query,
            commit.unwrap_or(false),
            Some(&s.cancelled),
        )?;
        if commit.unwrap_or(false) {
            *s.credentials.lock().map_err(|_| "PROVIDER_LOGIN_BUSY")? = None;
        }
        Ok(result)
    })
    .await
    .map_err(|_| "PROVIDER_LOGIN_TASK")?
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn endpoints_never_accept_credential_exfiltration() {
        assert!(safe_url("https://auth.x.ai/oauth2/token", "auth.x.ai").is_ok());
        for bad in [
            "http://auth.x.ai/t",
            "https://auth.x.ai.evil.test/t",
            "https://u:p@auth.x.ai/t",
            "https://auth.x.ai:444/t",
        ] {
            assert!(safe_url(bad, "auth.x.ai").is_err());
        }
        assert!(xai_url("https://accounts.x.ai/login").is_ok());
        assert!(xai_url("https://x.ai.evil.test/login").is_err());
        assert!(host("trae").is_err());
        assert_ne!(host("codebuddy").unwrap(), host("codebuddy-cn").unwrap());
    }
    #[test]
    fn synthetic_protocol_responses_preserve_pending_and_terminal_semantics() {
        for (error, expected) in [
            ("authorization_pending", Decision::Wait),
            ("slow_down", Decision::Slow),
            ("expired_token", Decision::Error("PROVIDER_LOGIN_EXPIRED")),
            ("access_denied", Decision::Error("PROVIDER_LOGIN_DENIED")),
        ] {
            assert_eq!(decision("grok", &json!({"error":error})), expected);
        }
        assert_eq!(
            decision("grok", &json!({"access_token":"synthetic"})),
            Decision::Complete
        );
        assert_eq!(
            decision("grok", &json!({})),
            Decision::Error("PROVIDER_LOGIN_RESPONSE")
        );
        assert_eq!(
            decision("codebuddy", &json!({"code":0,"data":{}})),
            Decision::Wait
        );
        assert_eq!(
            decision(
                "workbuddy",
                &json!({"code":200,"data":{"accessToken":"synthetic"}})
            ),
            Decision::Complete
        );
    }
    fn fixture() -> Session {
        Session {
            account: Account {
                id: "acc_synthetic".into(),
                provider: "grok".into(),
                account_name: "Synthetic".into(),
                remark: String::new(),
                enabled: true,
                deploy_enabled: false,
                hide_name_on_device: false,
            },
            draft: true,
            version: "absent".into(),
            started: Instant::now(),
            ttl: Duration::from_secs(60),
            cancelled: AtomicBool::new(false),
            state: Mutex::new(json!({"state":"waiting"})),
            credentials: Mutex::new(Some(
                json!({"access_token":"secret-synthetic","refresh_token":"secret-refresh"}),
            )),
        }
    }
    #[test]
    fn cancellation_expiry_and_safe_status_do_not_publish_secrets() {
        let mut s = fixture();
        assert!(active(&s));
        s.cancelled.store(true, Ordering::Release);
        assert!(!active(&s));
        failure(&s, "PROVIDER_LOGIN_CANCELLED");
        let state = s.state.lock().unwrap().to_string();
        assert!(!state.contains("secret"));
        assert!(!state.contains("credentials"));
        drop(state);
        s.cancelled.store(false, Ordering::Release);
        s.started = Instant::now() - Duration::from_secs(120);
        assert!(!active(&s));
    }
    #[test]
    fn browser_open_failure_cancels_before_polling_and_cannot_publish_late_credentials() {
        let s = fixture();
        *s.credentials.lock().unwrap() = None; // A newly started session has no credentials yet.
        assert_eq!(open_login(&s, "https://example.invalid", |_| Err(())).unwrap_err(), "BROWSER_OPEN");
        assert!(!active(&s));
        assert_eq!(s.state.lock().unwrap()["error"], "BROWSER_OPEN");
        assert!(authorization_guard(&s, &s.account.provider, &s.version).is_err());
        assert!(s.credentials.lock().unwrap().is_none());
        assert!(provider_login_cancel("missing-synthetic-session".into()).is_ok());
    }
    #[test]
    fn changed_account_or_authorization_never_overwrites_new_credentials() {
        let s = fixture();
        assert!(authorization_guard(&s, "grok", "absent").is_ok());
        assert_eq!(
            authorization_guard(&s, "codebuddy", "absent").unwrap_err(),
            "PROVIDER_LOGIN_ACCOUNT_CHANGED"
        );
        assert_eq!(
            authorization_guard(&s, "grok", "new-version").unwrap_err(),
            "PROVIDER_LOGIN_CREDENTIAL_CHANGED_RESTART"
        );
        s.cancelled.store(true, Ordering::Release);
        assert_eq!(
            authorization_guard(&s, "grok", "absent").unwrap_err(),
            "PROVIDER_LOGIN_CANCELLED"
        );
    }
}
