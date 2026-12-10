use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::{
    ffi::{c_char, c_int, c_void, CStr, CString},
    io::Read,
    sync::{Mutex, MutexGuard},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
// cJSON parsing writes a process-global error record, and LVGL owns global
// render state. Keep native execution serialized, yielding only in Rust I/O.
static CORE: Mutex<()> = Mutex::new(());
const RUNTIME_OUTPUT_BYTES: usize = 32_000;

fn without_core<T>(guard: &mut Option<MutexGuard<'static, ()>>, io: impl FnOnce() -> T) -> T {
    if guard.take().is_none() {
        return io();
    }
    struct Resume<'a>(&'a mut Option<MutexGuard<'static, ()>>);
    impl Drop for Resume<'_> {
        fn drop(&mut self) {
            // Even an unwinding Rust callback must resume with the lock held
            // before aqm_run can continue or clean up its C state.
            *self.0 = Some(CORE.lock().unwrap_or_else(|error| error.into_inner()));
        }
    }
    let _resume = Resume(guard);
    io()
}
unsafe extern "C" {
    fn aqm_run(
        script: *const c_char,
        credentials: *const c_char,
        hosts: *const c_char,
        now: i64,
        io: extern "C" fn(*mut c_void, *const c_char, *mut c_char, usize) -> c_int,
        clock: extern "C" fn(*mut c_void) -> u64,
        context: *mut c_void,
        out: *mut c_char,
        cap: usize,
    ) -> c_int;
    fn aqm_card_pixels(
        layout: *const c_char,
        data: *const c_char,
        pixels: *mut u8,
        cap: usize,
        width: *mut c_int,
        height: *mut c_int,
    ) -> c_int;
    fn aqm_select_create(options: *const c_char) -> *mut c_void;
    fn aqm_select_feed(selector: *mut c_void, data: *const u8, len: usize) -> c_int;
    fn aqm_select_finish(selector: *mut c_void) -> c_int;
    fn aqm_select_output(selector: *mut c_void) -> *const c_char;
    fn aqm_select_output_size(selector: *mut c_void) -> usize;
    fn aqm_select_error(selector: *mut c_void) -> *const c_char;
    fn aqm_select_received(selector: *mut c_void) -> usize;
    fn aqm_select_destroy(selector: *mut c_void);
}
#[derive(Clone, Deserialize, Serialize)]
pub struct Replay {
    pub method: String,
    pub url: String,
    pub status: u16,
    pub body: Value,
}
#[derive(Clone, Deserialize)]
pub struct Query {
    pub script: String,
    pub credentials: Value,
    pub hosts: Vec<String>,
    pub now: Option<i64>,
    pub replay: Option<Vec<Replay>>,
}
pub fn restrict_provider_query(provider: &str, query: &mut Query) {
    if provider == "openai-usage" {
        query.script = include_str!("../../../shared/runtime/openai-usage.lua").into();
        query.hosts = vec!["api.openai.com".into()];
    }
}
pub fn is_builtin_api_key_query(provider: &str, query: &Query) -> bool {
    if !query.credentials["api_key"].is_string() || query.credentials.get("refresh_token").is_some()
        || query.credentials.get("access_token").is_some() {
        return false;
    }
    // These shipped API-key scripts have no persistent credential updates.
    // Custom Lua and OAuth providers keep the credential lock across execution.
    let script = match provider {
        "deepseek" => include_str!("../../providers/deepseek.lua"),
        "newapi" => include_str!("../../providers/newapi.lua"),
        "sub2api" => include_str!("../../providers/sub2api.lua"),
        "kimi-code" => include_str!("../../providers/kimi-code.lua"),
        "kimi-api" => include_str!("../../providers/kimi-api.lua"),
        "glm-coding-plan" => include_str!("../../providers/glm-coding-plan.lua"),
        "openai-usage" => include_str!("../../../shared/runtime/openai-usage.lua"),
        _ => return false,
    };
    query.script.trim() == script.trim()
}
struct Context {
    native: Option<MutexGuard<'static, ()>>,
    start: Instant,
    replay: Option<Vec<Replay>>,
    cursor: usize,
    credentials: Value,
    client: reqwest::blocking::Client,
    account: Option<String>,
    diagnostics: Vec<Diagnostic>,
    diagnostic_step: usize,
}
#[derive(Debug, Serialize)]
struct Diagnostic {
    #[serde(skip_serializing_if = "Option::is_none")]
    step: Option<usize>,
    operation: &'static str,
    host: &'static str,
    method: &'static str,
    status: Option<u16>,
    response_bytes: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    filtered_bytes: Option<usize>,
    #[serde(skip_serializing_if = "is_false")]
    selection: bool,
    elapsed_ms: u64,
    error: Option<&'static str>,
}
fn is_false(value: &bool) -> bool { !*value }
impl Diagnostic {
    fn request(q: &Value, step: Option<usize>) -> Self {
        let mut d = Self { step, operation: "custom_request", host: "custom_host", method: "UNKNOWN",
            status: None, response_bytes: 0, filtered_bytes: None, selection: false, elapsed_ms: 0, error: None };
        d.method = match q["method"].as_str() { Some("GET") => "GET", Some("POST") => "POST", _ => "UNKNOWN" };
        if q["kind"] == "credentials" {
            d.operation = "credentials_commit"; d.method = "NONE"; return d;
        }
        if let Some(url) = q["url"].as_str().and_then(|u| url::Url::parse(u).ok()) {
            d.host = match url.host_str().unwrap_or("") {
                "api.deepseek.com" => "api.deepseek.com",
                "api.kimi.com" => "api.kimi.com",
                "api.moonshot.cn" => "api.moonshot.cn",
                "open.bigmodel.cn" => "open.bigmodel.cn",
                "api.z.ai" => "api.z.ai",
                "auth.openai.com" => "auth.openai.com",
                "chatgpt.com" => "chatgpt.com",
                "platform.claude.com" => "platform.claude.com",
                "api.anthropic.com" => "api.anthropic.com",
                "oauth2.googleapis.com" => "oauth2.googleapis.com",
                "daily-cloudcode-pa.googleapis.com" => "daily-cloudcode-pa.googleapis.com",
                "cloudcode-pa.googleapis.com" => "cloudcode-pa.googleapis.com",
                _ => "custom_host",
            };
            d.operation = match (d.host, url.path()) {
                ("api.deepseek.com", "/user/balance") => "user_balance",
                ("api.kimi.com", "/coding/v1/usages") => "kimi_code_usage",
                ("api.moonshot.cn", "/v1/users/me/balance") => "user_balance",
                ("open.bigmodel.cn" | "api.z.ai", "/api/monitor/usage/quota/limit") => "glm_plan_quota",
                ("auth.openai.com", "/oauth/token") => "oauth_token",
                ("chatgpt.com", "/backend-api/wham/usage") => "wham_usage",
                ("chatgpt.com", "/backend-api/wham/rate-limit-reset-credits") => "wham_reset_credits",
                ("platform.claude.com", "/v1/oauth/token") => "oauth_token",
                ("api.anthropic.com", "/api/oauth/usage") => "oauth_usage",
                ("oauth2.googleapis.com", "/token") => "oauth_token",
                ("daily-cloudcode-pa.googleapis.com" | "cloudcode-pa.googleapis.com", "/v1internal:loadCodeAssist") => "loadCodeAssist",
                ("daily-cloudcode-pa.googleapis.com" | "cloudcode-pa.googleapis.com", "/v1internal:onboardUser") => "onboardUser",
                ("daily-cloudcode-pa.googleapis.com" | "cloudcode-pa.googleapis.com", "/v1internal:fetchAvailableModels") => "fetchAvailableModels",
                ("daily-cloudcode-pa.googleapis.com" | "cloudcode-pa.googleapis.com", "/v1internal:retrieveUserQuotaSummary") => "retrieveUserQuotaSummary",
                _ => "custom_request",
            };
        }
        d
    }
}
fn record_diagnostic(c: &mut Context, d: Diagnostic) {
    if c.diagnostics.len() == 8 { c.diagnostics.remove(0); }
    c.diagnostics.push(d);
}
pub fn client_for(purpose: crate::proxy::Purpose) -> Result<reqwest::blocking::Client, String> {
    crate::proxy::builder(purpose)?
        .https_only(true)
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(5))
        .timeout(Duration::from_secs(10))
        .build()
        .map_err(|_| "HTTP_CLIENT".into())
}
fn http_traced(client: &reqwest::blocking::Client, q: &Value, d: &mut Diagnostic,
    native: &mut Option<MutexGuard<'static, ()>>) -> Result<Value, &'static str> {
    d.selection = q.get("response").is_some();
    let mut selector = if let Some(options) = q.get("response") {
        d.filtered_bytes = Some(0);
        Some(Selector::new(options)?)
    } else { None };
    let method = match q["method"].as_str() {
        Some("GET") => reqwest::Method::GET,
        Some("POST") => reqwest::Method::POST,
        _ => return Err("HTTP_METHOD"),
    };
    let mut request = client.request(method, q["url"].as_str().ok_or("HTTP_URL")?);
    request = request.timeout(Duration::from_millis(
        q["timeout_ms"].as_u64().unwrap_or(10000).clamp(1, 10000),
    ));
    if let Some(headers) = q["headers"].as_object() {
        for (k, v) in headers {
            request = request.header(k, v.as_str().ok_or("HTTP_HEADERS")?)
        }
    }
    if let Some(body) = q.get("body") {
        request = if let Some(s) = body.as_str() {
            request.body(s.to_owned())
        } else {
            request.json(body)
        }
    }
    let response = without_core(native, || request.send()).map_err(|e| {
        if e.is_builder() { "HTTP_REQUEST" } else if e.is_timeout() { "HTTP_TIMEOUT" }
        else if e.is_connect() { "HTTP_CONNECT" } else { "HTTP_TRANSPORT" }
    })?;
    let status = response.status().as_u16();
    d.status = Some(status);
    if let Some(selector) = selector.as_mut() {
        return read_selector(response, status, selector, d, native);
    }
    without_core(native, || read_response(response, status, d))
}
// The selector owns only its small parser state and selected JSON output. Full
// live responses are never accumulated in a Rust Vec or parsed into a Value.
struct Selector(*mut c_void);
impl Drop for Selector {
    fn drop(&mut self) { unsafe { aqm_select_destroy(self.0); } }
}
impl Selector {
    fn new(options: &Value) -> Result<Self, &'static str> {
        let json = CString::new(options.to_string()).map_err(|_| "HTTP_SELECT_OPTIONS")?;
        let pointer = unsafe { aqm_select_create(json.as_ptr()) };
        if pointer.is_null() { Err("HTTP_SELECT_OPTIONS") } else { Ok(Self(pointer)) }
    }
    fn error(&self) -> &'static str {
        let pointer = unsafe { aqm_select_error(self.0) };
        if pointer.is_null() { return "HTTP_SELECT_JSON"; }
        // Only fixed known codes leave the native parser. Never expose its raw string.
        match unsafe { CStr::from_ptr(pointer) }.to_bytes() {
            b"HTTP_SELECT_OPTIONS" => "HTTP_SELECT_OPTIONS",
            b"HTTP_SELECT_DOWNLOAD_LIMIT" => "HTTP_SELECT_DOWNLOAD_LIMIT",
            b"HTTP_SELECT_OUTPUT_LIMIT" => "HTTP_SELECT_OUTPUT_LIMIT",
            b"HTTP_SELECT_MEMORY" => "HTTP_SELECT_MEMORY",
            _ => "HTTP_SELECT_JSON",
        }
    }
    fn feed(&mut self, bytes: &[u8], d: &mut Diagnostic) -> Result<(), &'static str> {
        let code = unsafe { aqm_select_feed(self.0, bytes.as_ptr(), bytes.len()) };
        d.response_bytes = unsafe { aqm_select_received(self.0) };
        d.filtered_bytes = Some(unsafe { aqm_select_output_size(self.0) });
        if code == 0 { Ok(()) } else { Err(self.error()) }
    }
    fn finish(&mut self, d: &mut Diagnostic) -> Result<Value, &'static str> {
        let code = unsafe { aqm_select_finish(self.0) };
        d.response_bytes = unsafe { aqm_select_received(self.0) };
        let size = unsafe { aqm_select_output_size(self.0) };
        d.filtered_bytes = Some(size);
        if code != 0 { return Err(self.error()); }
        let output = unsafe { aqm_select_output(self.0) };
        if output.is_null() { return Err("HTTP_SELECT_JSON"); }
        let bytes = unsafe { std::slice::from_raw_parts(output as *const u8, size) };
        serde_json::from_slice(bytes).map_err(|_| "HTTP_SELECT_JSON")
    }
}
fn read_error(e: &std::io::Error) -> &'static str {
    if e.kind() == std::io::ErrorKind::TimedOut
        || e.get_ref().and_then(|e| e.downcast_ref::<reqwest::Error>()).is_some_and(|e| e.is_timeout()) {
        "HTTP_READ_TIMEOUT"
    } else { "HTTP_READ" }
}
#[cfg(test)]
fn read_selected_response(mut reader: impl Read, status: u16, options: &Value, d: &mut Diagnostic) -> Result<Value, &'static str> {
    d.status = Some(status); d.selection = true; d.filtered_bytes = Some(0);
    let mut native = Some(CORE.lock().map_err(|_| "CORE_LOCK")?);
    let mut selector = Selector::new(options)?;
    read_selector(&mut reader, status, &mut selector, d, &mut native)
}
fn read_selector(mut reader: impl Read, status: u16, selector: &mut Selector, d: &mut Diagnostic,
    native: &mut Option<MutexGuard<'static, ()>>) -> Result<Value, &'static str> {
    let mut chunk = [0u8; 2048];
    loop {
        let count = match without_core(native, || reader.read(&mut chunk)) {
            Ok(count) => count,
            Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(read_error(&error)),
        };
        if count == 0 { break; }
        selector.feed(&chunk[..count], d)?;
    }
    let body = selector.finish(d)?;
    Ok(json!({"status":status,"body":body}))
}
fn replay_selected_response(body: &Value, status: u16, options: &Value, d: &mut Diagnostic) -> Result<Value, &'static str> {
    struct Writer<'a> { selector: &'a mut Selector, diagnostic: &'a mut Diagnostic, error: Option<&'static str> }
    impl std::io::Write for Writer<'_> {
        fn write(&mut self, data: &[u8]) -> std::io::Result<usize> {
            match self.selector.feed(data, self.diagnostic) {
                Ok(()) => Ok(data.len()),
                Err(error) => { self.error = Some(error); Err(std::io::Error::other("selection failed")) }
            }
        }
        fn flush(&mut self) -> std::io::Result<()> { Ok(()) }
    }
    d.selection = true; d.status = Some(status); d.filtered_bytes = Some(0);
    let mut selector = Selector::new(options)?;
    let mut writer = Writer { selector: &mut selector, diagnostic: d, error: None };
    if serde_json::to_writer(&mut writer, body).is_err() { return Err(writer.error.unwrap_or("BRIDGE_SERIALIZE")); }
    let body = selector.finish(d)?;
    Ok(json!({"status":status,"body":body}))
}
fn read_response(reader: impl Read, status: u16, d: &mut Diagnostic) -> Result<Value, &'static str> {
    d.status = Some(status);
    let mut bytes = Vec::new();
    let read = reader.take(65537).read_to_end(&mut bytes);
    d.response_bytes = bytes.len();
    read.map_err(|e| read_error(&e))?;
    if bytes.len() > 60000 {
        return Err("HTTP_RESPONSE_LIMIT");
    }
    // Error pages aren't copied into diagnostics; scripts still receive the HTTP status.
    let body = serde_json::from_slice::<Value>(&bytes).unwrap_or(Value::Null);
    Ok(json!({"status":status,"body":body}))
}
extern "C" fn clock(p: *mut c_void) -> u64 {
    unsafe { (*(p as *mut Context)).start.elapsed().as_millis() as u64 }
}
extern "C" fn io(p: *mut c_void, bytes: *const c_char, out: *mut c_char, cap: usize) -> c_int {
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let c = unsafe { &mut *(p as *mut Context) };
        let q: Value = serde_json::from_slice(unsafe { CStr::from_ptr(bytes) }.to_bytes()).unwrap_or(Value::Null);
        let data = match bridge(c, &q, cap) {
            Ok(data) => data,
            Err(code) => {
                let error = match c.diagnostics.last().and_then(|d| d.error) {
                    Some("HTTP_TIMEOUT" | "HTTP_READ_TIMEOUT") => Some("HTTP_TIMEOUT"),
                    Some("HTTP_CONNECT" | "HTTP_READ" | "HTTP_TRANSPORT") => Some("HTTP_TRANSPORT"),
                    Some(error @ ("HTTP_RESPONSE_LIMIT" | "HTTP_SELECT_OPTIONS" | "HTTP_SELECT_JSON" | "HTTP_SELECT_DOWNLOAD_LIMIT"
                        | "HTTP_SELECT_OUTPUT_LIMIT" | "HTTP_SELECT_MEMORY")) => Some(error),
                    _ => None,
                };
                if let Some(error) = error {
                    let failure = format!("{{\"error\":\"{error}\"}}");
                    if failure.len() < cap { unsafe {
                        std::ptr::copy_nonoverlapping(failure.as_ptr(), out as *mut u8, failure.len());
                        *out.add(failure.len()) = 0;
                    } }
                }
                return Err(code);
            }
        };
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), out as *mut u8, data.len());
            *out.add(data.len()) = 0;
        }
        Ok::<(), i32>(())
    }));
    match result {
        Ok(Ok(())) => 0,
        Ok(Err(e)) => e,
        Err(_) => 1,
    }
}
fn bridge(c: &mut Context, q: &Value, cap: usize) -> Result<Vec<u8>, i32> {
    bridge_with_commit(c, q, cap, |id, value| {
        if id.starts_with("import:") { crate::vault::commit_import_credentials(id, value) }
        else { crate::vault::save_credentials(id, value) }
    })
}
fn bridge_with_commit(c: &mut Context, q: &Value, cap: usize,
    mut commit: impl FnMut(&str, &Value) -> Result<(), String>) -> Result<Vec<u8>, i32> {
    let step = if q["kind"] == "credentials" { None } else {
        c.diagnostic_step += 1;
        Some(c.diagnostic_step)
    };
    let mut d = Diagnostic::request(q, step);
    let started = Instant::now();
    let result: Result<Vec<u8>, &'static str> = (|| {
        if !q.is_object() { return Err("BRIDGE_REQUEST_JSON"); }
        let reply = if q["kind"] == "credentials" {
            if let Some(id) = &c.account {
                commit(id, &q["value"]).map_err(|_| "CREDENTIAL_COMMIT_FAILED")?;
            }
            c.credentials = q["value"].clone();
            json!({"ok":true})
        } else if let Some(replay) = &c.replay {
            let fixture = replay.get(c.cursor).ok_or("REPLAY_EXHAUSTED")?;
            c.cursor += 1;
            if q["url"] != fixture.url || q["method"] != fixture.method { return Err("REPLAY_MISMATCH"); }
            d.status = Some(fixture.status);
            if let Some(options) = q.get("response") {
                replay_selected_response(&fixture.body, fixture.status, options, &mut d)?
            } else {
            d.response_bytes = serde_json::to_vec(&fixture.body).map_err(|_| "BRIDGE_SERIALIZE")?.len();
            if d.response_bytes > 60000 { return Err("HTTP_RESPONSE_LIMIT"); }
            json!({"status":fixture.status,"body":fixture.body})
            }
        } else { http_traced(&c.client, q, &mut d, &mut c.native)? };
        let data = serde_json::to_vec(&reply).map_err(|_| "BRIDGE_SERIALIZE")?;
        if data.len() >= cap { return Err("HTTP_RESPONSE_BUFFER_LIMIT"); }
        Ok(data)
    })();
    d.elapsed_ms = started.elapsed().as_millis().min(u64::MAX as u128) as u64;
    d.error = result.as_ref().err().copied().or(match d.status {
        Some(401) => Some("HTTP_UNAUTHORIZED"),
        Some(403) => Some("HTTP_FORBIDDEN"),
        Some(429) => Some("HTTP_RATE_LIMITED"),
        Some(400..=499) => Some("HTTP_CLIENT_ERROR"),
        Some(500..=599) => Some("HTTP_SERVER_ERROR"),
        Some(300..=399) => Some("HTTP_REDIRECT"),
        _ => None,
    });
    record_diagnostic(c, d);
    result.map_err(|e| if e == "REPLAY_EXHAUSTED" || e == "REPLAY_MISMATCH" { 2 } else { 1 })
}
pub fn digest(bytes: &[u8]) -> String {
    format!("{:x}", Sha256::digest(bytes))
}
pub fn execute(query: Query) -> Result<(Value, Value), String> {
    execute_owned(query, None)
}
pub fn execute_owned(query: Query, account: Option<String>) -> Result<(Value, Value), String> {
    let script = CString::new(query.script.as_str()).map_err(|_| "SCRIPT_NUL")?;
    let credentials = CString::new(query.credentials.to_string()).map_err(|_| "CREDENTIAL_NUL")?;
    let hosts = CString::new(serde_json::to_string(&query.hosts).map_err(|_| "HOSTS")?)
        .map_err(|_| "HOSTS_NUL")?;
    let source = if query.replay.is_some() {
        "replay"
    } else {
        "desktop_live"
    };
    let now = query.now.unwrap_or_else(|| {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_secs() as i64
    });
    let purpose = if query.replay.is_some() { crate::proxy::Purpose::Direct } else { crate::proxy::Purpose::Query };
    let mut c = Context {
        native: None,
        start: Instant::now(),
        replay: query.replay,
        cursor: 0,
        credentials: query.credentials,
        client: client_for(purpose)?,
        account,
        diagnostics: Vec::new(),
        diagnostic_step: 0,
    };
    let mut out = vec![0u8; RUNTIME_OUTPUT_BYTES];
    c.native = Some(CORE.lock().map_err(|_| "CORE_LOCK")?);
    let code = unsafe {
        aqm_run(
            script.as_ptr(),
            credentials.as_ptr(),
            hosts.as_ptr(),
            now,
            io,
            clock,
            &mut c as *mut _ as *mut c_void,
            out.as_mut_ptr() as *mut c_char,
            out.len(),
        )
    };
    drop(c.native.take());
    let n = out.iter().position(|x| *x == 0).ok_or("CORE_OUTPUT")?;
    let mut result: Value = serde_json::from_slice(&out[..n])
        .map_err(|_| if code == 0 { "CORE_JSON" } else { "CORE_OUTPUT" })?;
    if code != 0 && (result["ok"] != false || !result["error"].is_string()) {
        return Err("CORE_OUTPUT".into());
    }
    result["source"] = json!(source);
    result["queried_at"] = json!(now);
    if let Some(data)=result.get_mut("data").and_then(Value::as_object_mut) {
        data.insert("now".into(),json!(now));
    }
    result["script_sha256"] = json!(digest(query.script.as_bytes()));
    result["diagnostics_version"] = json!(1);
    result["desktop_version"] = json!(env!("CARGO_PKG_VERSION"));
    result["diagnostics"] = serde_json::to_value(&c.diagnostics).map_err(|_| "DIAGNOSTICS_JSON")?;
    if c.replay.as_ref().is_some_and(|r| c.cursor != r.len()) && result["ok"] == true {
        result["ok"] = json!(false);
        result["error"] = json!("REPLAY_UNUSED_RESPONSES");
    }
    Ok((result, c.credentials))
}
fn project_openai_balance_placeholder(layout: &Value, data: &mut Value) {
    let needs_balance = layout["widgets"].as_array().is_some_and(|widgets| {
        widgets.iter().any(|widget| widget["metric_tag"] == "balance.available")
    });
    if !needs_balance || !data.is_object() || data["account"]["provider"] != "openai-usage" { return; }
    if data["valid"] == false {
        data["metrics"] = json!([]);
        data["valid"] = json!(true);
    }
    if !data["metrics"].is_array() { data["metrics"] = json!([]); }
    let metrics = data["metrics"].as_array_mut().unwrap();
    let placeholder = json!({"tag":"balance.available","label":"API 余额","value":"未获取","unit":""});
    if let Some(existing) = metrics.iter_mut().find(|metric| metric["tag"] == "balance.available") {
        let status = existing["status"].as_str().unwrap_or("");
        let present = (existing["value"].is_number() || existing["value"].as_str().is_some_and(|v| !v.is_empty())) && status != "unavailable" && status != "error";
        if !present { *existing = placeholder; }
    } else if metrics.len() < 32 {
        metrics.push(placeholder);
    } else if let Some(index) = metrics.iter().position(|metric| {
        let tag = metric["tag"].as_str().unwrap_or("");
        !layout["widgets"].as_array().is_some_and(|widgets| widgets.iter().any(|widget| widget["metric_tag"] == tag))
    }) {
        metrics[index] = placeholder;
    }
}
pub fn pixels(layout: Value, mut data: Value) -> Result<Value, String> {
    project_openai_balance_placeholder(&layout, &mut data);
    let a = CString::new(layout.to_string()).map_err(|_| "LAYOUT_NUL")?;
    let b = CString::new(data.to_string()).map_err(|_| "DATA_NUL")?;
    let mut pixels = vec![0; 366 * 138];
    let (mut w, mut h) = (0, 0);
    let guard = CORE.lock().map_err(|_| "CORE_LOCK")?;
    let ret = unsafe {
        aqm_card_pixels(
            a.as_ptr(),
            b.as_ptr(),
            pixels.as_mut_ptr(),
            pixels.len(),
            &mut w,
            &mut h,
        )
    };
    drop(guard);
    if ret != 0 {
        return Err("LAYOUT_OR_DATA_INVALID".into());
    }
    pixels.truncate((w * h) as usize);
    // Compact 1-bit wire image, black=1. Same encoding is used by device capture.
    let mut mono = vec![0u8; pixels.len().div_ceil(8)];
    for (i, v) in pixels.iter().enumerate() {
        if *v < 128 {
            mono[i / 8] |= 0x80 >> (i % 8)
        }
    }
    use base64::Engine;
    Ok(
        json!({"width":w,"height":h,"encoding":"mono1-msb-black","pixels":base64::engine::general_purpose::STANDARD.encode(&mono),
 "sha256":digest(&mono),"renderer":"lvgl-9.4.0-shared","layout_sha256":digest(layout.to_string().as_bytes())}),
    )
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn openai_balance_display_placeholder_is_only_a_render_projection() {
        let layout = json!({"schema":"aqm.card/v3","width":178,"height":138,"widgets":[
            {"id":"balance","type":"value","x":5,"y":5,"width":160,"height":24,"font":18,"text":"","binding":"value_unit","metric_tag":"balance.available"}
        ]});
        let original = json!({"account":{"provider":"openai-usage"},"metrics":[]});
        let mut projected = original.clone();
        project_openai_balance_placeholder(&layout, &mut projected);
        assert_eq!(projected["metrics"][0]["value"], "未获取");
        assert_eq!(original["metrics"], json!([]));
        let actual = json!({"account":{"provider":"openai-usage"},"metrics":[{"tag":"balance.available","value":0,"unit":"USD"}]});
        let mut actual_projection = actual.clone();
        project_openai_balance_placeholder(&layout, &mut actual_projection);
        assert_eq!(actual_projection, actual);
        let missing_frame = pixels(layout.clone(), original).unwrap();
        let actual_frame = pixels(layout, actual).unwrap();
        assert_ne!(missing_frame["sha256"], actual_frame["sha256"]);
    }
    fn selection_options() -> Value {
        json!({"mode":"json_select","keep":[["models","*","displayName"],["models","*","quotaInfo"],["error"]],
            "max_output_bytes":16384,"max_download_bytes":262144})
    }
    struct ByteChunks<R>(R, usize);
    impl<R: Read> Read for ByteChunks<R> {
        fn read(&mut self, out: &mut [u8]) -> std::io::Result<usize> {
            let n=out.len().min(self.1); self.0.read(&mut out[..n])
        }
    }
    #[test]
    fn streaming_selection_handles_small_chunks_and_preserves_status() {
        let bytes=br#"{"models":{"one":{"displayName":"M\u00f6del","quotaInfo":{"remainingFraction":0.5},"discard":"hidden"}},"error":{"reason":"kept"}}"#;
        let mut d=Diagnostic::request(&json!({}),Some(1));
        let reply=read_selected_response(ByteChunks(std::io::Cursor::new(bytes),1),403,&selection_options(),&mut d).unwrap();
        assert_eq!(reply["status"],403);assert_eq!(reply["body"]["models"]["one"]["displayName"],"Mödel");
        assert_eq!(reply["body"]["models"]["one"]["quotaInfo"]["remainingFraction"],0.5);
        assert!(reply["body"]["models"]["one"].get("discard").is_none());
        assert_eq!(reply["body"]["error"]["reason"],"kept");
        assert_eq!(d.response_bytes,bytes.len());assert!(d.selection);assert!(d.filtered_bytes.unwrap()<bytes.len());
    }
    #[test]
    fn streaming_selection_rejects_malformed_discarded_json_and_limits() {
        let mut d=Diagnostic::request(&json!({}),Some(1));
        for input in [b"{\"noise\":[1,]}".as_slice(),b"{\"models\":{}".as_slice()] {
            assert_eq!(read_selected_response(ByteChunks(std::io::Cursor::new(input),1),200,&selection_options(),&mut d).unwrap_err(),"HTTP_SELECT_JSON");
            assert_eq!(d.status,Some(200));assert!(d.response_bytes>0);
        }
        let mut options=selection_options(); options["max_download_bytes"]=json!(32);
        let input=json!({"noise":"x".repeat(1000)}).to_string();
        assert_eq!(read_selected_response(std::io::Cursor::new(input),200,&options,&mut d).unwrap_err(),"HTTP_SELECT_DOWNLOAD_LIMIT");
        assert!(d.response_bytes>32);
        options=selection_options();options["max_output_bytes"]=json!(32);
        let input=json!({"models":{"one":{"displayName":"x".repeat(1000)}}}).to_string();
        assert_eq!(read_selected_response(std::io::Cursor::new(input),200,&options,&mut d).unwrap_err(),"HTTP_SELECT_OUTPUT_LIMIT");
        assert_eq!(read_selected_response(std::io::Cursor::new("{}"),200,&json!({"mode":"invalid-secret"}),&mut d).unwrap_err(),"HTTP_SELECT_OPTIONS");
    }
    #[test]
    fn streaming_replay_uses_selector_and_propagates_native_error() {
        let url="https://api.example.com/quota";
        let fixture=Replay {method:"GET".into(),url:url.into(),status:200,
            body:json!({"models":{"one":{"displayName":"Model","quotaInfo":{"remainingFraction":0.75},"discard":"x".repeat(75000)}}})};
        let mut c=context(vec![fixture]);let q=json!({"method":"GET","url":url,"response":selection_options()});
        let reply:Value=serde_json::from_slice(&bridge(&mut c,&q,16384).unwrap()).unwrap();
        assert_eq!(reply["body"]["models"]["one"]["quotaInfo"]["remainingFraction"],0.75);
        assert!(c.diagnostics[0].response_bytes>75000);assert!(c.diagnostics[0].filtered_bytes.unwrap()<200);
        let fixture=Replay {method:"GET".into(),url:url.into(),status:200,body:json!({})};
        let mut c=context(vec![fixture]);let q=CString::new(json!({"method":"GET","url":url,"response":{"mode":"invalid"}}).to_string()).unwrap();
        let mut out=vec![0u8;128];
        assert_eq!(io(&mut c as *mut _ as *mut c_void,q.as_ptr(),out.as_mut_ptr() as *mut c_char,out.len()),1);
        let end=out.iter().position(|x|*x==0).unwrap();
        assert_eq!(serde_json::from_slice::<Value>(&out[..end]).unwrap()["error"],"HTTP_SELECT_OPTIONS");
        assert_eq!(c.diagnostics[0].error,Some("HTTP_SELECT_OPTIONS"));
    }
    fn context(replay: Vec<Replay>) -> Context {
        Context { native:None, start:Instant::now(), replay:Some(replay), cursor:0, credentials:json!({"marker":"unchanged"}),
            client:client_for(crate::proxy::Purpose::Direct).unwrap(),account:None,diagnostics:Vec::new(),diagnostic_step:0 }
    }
    #[test]
    fn diagnostic_endpoint_labels_never_include_secrets() {
        for address in ["https://secret-user:secret-pass@api.deepseek.com/user/balance?token=secret-query",
            "https://api.deepseek.com/secret-path?token=secret-query", "https://secret-host.invalid/secret-path"] {
            let q=json!({"method":"GET","url":address,"body":{"password":"secret-body"},"headers":{"Authorization":"secret-header"}});
            let d=Diagnostic::request(&q,Some(1));
            let encoded=serde_json::to_string(&d).unwrap();
            assert!(!encoded.contains("secret")); assert!(!encoded.contains("token"));
        }
        assert_eq!(Diagnostic::request(&json!({"url":"https://api.deepseek.com/user/balance"}),None).operation,"user_balance");
        assert_eq!(Diagnostic::request(&json!({"url":"https://evil.invalid/user/balance"}),None).operation,"custom_request");
        assert_eq!(Diagnostic::request(&json!({"method":"secret-method"}),None).method,"UNKNOWN");
    }
    #[test]
    fn response_size_limit_and_partial_read_failure_are_diagnosable() {
        let mut d=Diagnostic::request(&json!({}),Some(1));
        assert_eq!(read_response(std::io::Cursor::new(vec![b'x';60001]),200,&mut d).unwrap_err(),"HTTP_RESPONSE_LIMIT");
        assert_eq!(d.response_bytes,60001); assert_eq!(d.status,Some(200));
        struct Fault { timeout:bool,first:bool }
        impl Read for Fault {
            fn read(&mut self,out:&mut [u8])->std::io::Result<usize> {
                if self.first { self.first=false;out[..3].copy_from_slice(b"abc");return Ok(3); }
                Err(std::io::Error::new(if self.timeout { std::io::ErrorKind::TimedOut } else { std::io::ErrorKind::Other },"secret-url-token"))
            }
        }
        for (timeout,expected) in [(false,"HTTP_READ"),(true,"HTTP_READ_TIMEOUT")] {
            assert_eq!(read_response(Fault {timeout,first:true},503,&mut d).unwrap_err(),expected);
            assert_eq!(d.response_bytes,3);assert_eq!(d.status,Some(503));
        }
    }
    #[test]
    fn bridge_limits_and_credential_commit_failure_are_redacted() {
        let q=json!({"method":"GET","url":"https://api.deepseek.com/user/balance?token=secret-query"});
        let fixture=Replay {method:"GET".into(),url:q["url"].as_str().unwrap().into(),status:200,body:json!({"secret-body":"value"})};
        let mut c=context(vec![fixture]);
        assert_eq!(bridge(&mut c,&q,4).unwrap_err(),1);
        assert_eq!(c.diagnostics[0].error,Some("HTTP_RESPONSE_BUFFER_LIMIT"));
        assert_eq!(c.diagnostics[0].status,Some(200));assert!(c.diagnostics[0].response_bytes>0);
        c.account=Some("synthetic-only".into());
        let update=json!({"kind":"credentials","value":{"access_token":"secret-token"}});
        assert_eq!(bridge_with_commit(&mut c,&update,128,|_,_| Err("secret-credential-store-error".into())).unwrap_err(),1);
        assert_eq!(c.credentials["marker"],"unchanged");
        assert_eq!(c.diagnostics[1].error,Some("CREDENTIAL_COMMIT_FAILED"));
        assert_eq!(c.diagnostics[1].step,None); assert_eq!(c.diagnostic_step,1);
        assert!(!serde_json::to_string(&c.diagnostics).unwrap().contains("secret"));
    }
    #[test]
    fn diagnostic_history_is_bounded_and_preserves_http_status() {
        let url="https://api.deepseek.com/user/balance";
        let fixture=Replay {method:"GET".into(),url:url.into(),status:429,body:json!({"secret":"omitted"})};
        let mut c=context(vec![fixture;10]); let q=json!({"method":"GET","url":url});
        for _ in 0..10 { bridge(&mut c,&q,1024).unwrap(); }
        assert_eq!(c.diagnostics.len(),8);assert_eq!(c.diagnostics[0].step,Some(3));
        assert_eq!(c.diagnostics[7].step,Some(10));assert_eq!(c.diagnostics[7].error,Some("HTTP_RATE_LIMITED"));
        assert!(!serde_json::to_string(&c.diagnostics).unwrap().contains("omitted"));
    }
    #[test]
    fn http_validation_and_query_diagnostic_version() {
        let request = json!({"method":"secret-method"});
        assert_eq!(http_traced(&client_for(crate::proxy::Purpose::Direct).unwrap(), &request, &mut Diagnostic::request(&request, None), &mut None)
            .unwrap_err(), "HTTP_METHOD");
        let result=run("return function(c) local r=c.get('https://api.example.com/quota',{});return {value=r.balance,unit='CNY'} end",
            vec![Replay {method:"GET".into(),url:"https://api.example.com/quota".into(),status:200,body:json!({"balance":1})}]);
        assert_eq!(result["diagnostics_version"],1);assert_eq!(result["desktop_version"],env!("CARGO_PKG_VERSION"));
        assert_eq!(result["diagnostics"][0]["host"],"custom_host");assert_eq!(result["diagnostics"][0]["status"],200);
    }
    fn run(script: &str, replay: Vec<Replay>) -> Value {
        execute(Query {
            script: script.into(),
            credentials: json!({}),
            hosts: vec!["api.example.com".into()],
            now: Some(1000),
            replay: Some(replay),
        })
        .unwrap()
        .0
    }
    #[test]
    fn bounded_execution() {
        assert_eq!(
            run("return function(c) while true do end end", vec![])["error"],
            "LUA_INSTRUCTION_LIMIT"
        );
        assert_eq!(
            run(
                "return function(c) return {value=string.rep('x',9999999),unit=''} end",
                vec![]
            )["ok"],
            false
        );
        assert_eq!(
            run(
                "return function(c) return {value=io.open('secret'),unit=''} end",
                vec![]
            )["ok"],
            false
        );
        assert_eq!(
            run(
                "return function(c) return {value=1,unit='%',remaining_percent=101} end",
                vec![]
            )["error"],
            "OUTPUT_SCHEMA"
        );
    }

    #[test]
    fn runtime_output_matches_firmware_capacity_and_preserves_overflow_error() {
        // cJSON escapes each control character as six bytes in the output,
        // while the source strings remain within the metric field limits.
        let script = |size| format!("return function(c) local m={{}} local s=string.rep(string.char(1),{size}) for i=1,32 do m[i]={{tag='q'..i,label=s,pool=s,value=i,unit=''}} end return {{metrics=m}} end");
        let medium = run(&script(48), vec![]);
        assert_eq!(medium["ok"], true, "{}", medium["error"]);
        assert!(medium["data"].to_string().len() > 16_384);
        assert_eq!(run(&script(96), vec![])["error"], "OUTPUT_LIMIT");
    }

    #[test]
    fn native_gate_is_released_for_io_and_restored_before_return() {
        let gate = std::sync::mpsc::channel();
        let mut native = Some(CORE.lock().unwrap());
        std::thread::scope(|threads| {
            threads.spawn(move || {
                let _hold = CORE.lock().unwrap();
                gate.0.send(()).unwrap();
            });
            without_core(&mut native, || gate.1.recv_timeout(Duration::from_secs(2)).unwrap());
        });
        assert!(native.is_some());
        assert!(CORE.try_lock().is_err());
    }

    #[test]
    fn only_expected_api_key_scripts_can_use_unlocked_execution() {
        let mut query = Query { script: include_str!("../../providers/deepseek.lua").into(),
            credentials: json!({"api_key":"fixture"}), hosts: vec![], now: None, replay: None };
        assert!(is_builtin_api_key_query("deepseek", &query));
        assert!(!is_builtin_api_key_query("codex", &query));
        query.credentials["refresh_token"] = json!("fixture");
        assert!(!is_builtin_api_key_query("deepseek", &query));
        query.credentials = json!({"api_key":"fixture"});
        query.script.push_str("\n-- edited");
        assert!(!is_builtin_api_key_query("deepseek", &query));
    }
    #[test]
    fn replay_mapping_and_policy() {
        let script="return function(c) local r=c.get('https://api.example.com/quota',{});return {value=r.balance,unit='CNY'} end";
        let r = run(
            script,
            vec![Replay {
                method: "GET".into(),
                url: "https://api.example.com/quota".into(),
                status: 200,
                body: json!({"balance":12.5}),
            }],
        );
        assert_eq!(r["data"]["value"], 12.5);
        assert_eq!(r["trace"][0]["status"], 200);
        assert_eq!(
            run(
                "return function(c) c.get('https://evil.example/x',{}) end",
                vec![]
            )["error"],
            "HTTP_POLICY"
        );
        assert_eq!(
            run(
                script,
                vec![Replay {
                    method: "GET".into(),
                    url: "https://api.example.com/quota".into(),
                    status: 401,
                    body: json!({})
                }]
            )["error"],
            "AUTH_REQUIRED"
        );
    }
    #[test]
    fn shared_renderer_is_deterministic() {
        let layout = json!({"schema":"aqm.card/v1","width":178,"height":138,"widgets":[{"id":"v","type":"value","x":0,"y":0,"width":170,"height":50,"font":40,"text":"","binding":"value"}]});
        let a = pixels(layout.clone(), json!({"value":42})).unwrap();
        assert_eq!(a, pixels(layout.clone(), json!({"value":42})).unwrap());
        let placeholder = pixels(layout.clone(), json!({"valid": false})).unwrap();
        let failed = pixels(layout.clone(), json!({"valid": false, "status": "HTTP_TRANSPORT"})).unwrap();
        assert_eq!(placeholder["pixels"], failed["pixels"]);
        assert_ne!(
            a["sha256"],
            pixels(layout, json!({"value":43})).unwrap()["sha256"]
        );
    }

    #[test]
    fn shared_renderer_accepts_both_enlarged_card_sizes() {
        use base64::Engine;
        for (width, height) in [(186_usize, 211_usize), (382, 101)] {
            let layout = json!({
                "schema": "aqm.card/v3", "width": width, "height": height,
                "widgets": [{"id":"title","type":"text","x":25,"y":8,"width":130,"height":24,
                    "font":18,"text":"","binding":"provider_name"}]
            });
            let data = json!({
                "valid": false, "status": "QUERY_RUNNING", "account": {"provider":"antigravity"},
                "card_status_icon": true, "card_status_icon_left": true, "card_status_phase": 7
            });
            let frame = pixels(layout, data).unwrap();
            assert_eq!(frame["width"].as_u64(), Some(width as u64));
            assert_eq!(frame["height"].as_u64(), Some(height as u64));
            let bits = base64::engine::general_purpose::STANDARD
                .decode(frame["pixels"].as_str().unwrap()).unwrap();
            assert_eq!(bits.len(), (width * height).div_ceil(8));
            assert!(bits.iter().any(|bit| *bit != 0));
        }
    }

    #[test]
    fn card_status_changes_only_its_position_in_the_title_row() {
        use base64::Engine;
        let layout = json!({
            "schema": "aqm.card/v3", "width": 178, "height": 138,
            "widgets": [
                {"id":"provider","type":"text","x":10,"y":1,"width":77,"height":17,"font":12,"text":"","binding":"provider_name"},
                {"id":"plan","type":"badge","x":100,"y":1,"width":68,"height":16,"font":10,"text":"","binding":"plan_name"},
                {"id":"body","type":"text","x":10,"y":45,"width":130,"height":18,"font":12,"text":"Keep this row","binding":""}
            ]
        });
        let render = |valid, status, phase, left| {
            let mut data = json!({
                "valid": valid, "status": status, "card_status_icon": true, "card_status_phase": phase,
                "account": {"provider":"antigravity"}, "subscription": {"plan":"pro"}
            });
            if left {
                data["card_status_icon_left"] = json!(true);
            }
            let result = pixels(layout.clone(), data).unwrap();
            let encoded = result["pixels"].as_str().unwrap();
            base64::engine::general_purpose::STANDARD.decode(encoded).unwrap()
        };
        let waiting = render(false, "WAITING_FIRST_QUERY", 0, true);
        let refreshing = render(false, "QUERY_RUNNING", 0, true);
        let rotated = render(false, "QUERY_RUNNING", 1, true);
        let cached = render(true, "STALE / OFFLINE CACHE", 0, true);
        let warning = render(false, "HTTP_TIMEOUT", 0, true);
        let live = render(true, "", 0, true);
        assert_ne!(refreshing, rotated);
        let states = [&waiting, &refreshing, &cached, &warning, &live];
        for (i, first) in states.iter().enumerate() {
            for second in states.iter().skip(i + 1) {
                assert_ne!(first, second);
            }
        }
        let pixel = |frame: &[u8], at: usize| (frame[at / 8] >> (7 - at % 8)) & 1;
        // The 11px glyph is placed at (4, 4) by the inset and the 18px font's line height.
        let icon_columns = 4..15;
        let icon_rows = 4..15;
        for frame in [&refreshing, &rotated, &cached, &warning, &live] {
            for at in 0..178 * 138 {
                let (x, y) = (at % 178, at / 178);
                if !icon_columns.contains(&x) || !icon_rows.contains(&y) {
                    assert_eq!(pixel(&waiting, at), pixel(frame, at), "changed pixel ({x}, {y}) is outside the title icon");
                }
            }
        }
        let old_waiting = render(false, "WAITING_FIRST_QUERY", 0, false);
        let old_refreshing = render(false, "QUERY_RUNNING", 0, false);
        assert_ne!(old_waiting, old_refreshing);
        for at in 0..178 * 138 {
            let (x, y) = (at % 178, at / 178);
            if x < 14 || y >= 18 {
                assert_eq!(pixel(&old_waiting, at), pixel(&old_refreshing, at));
            }
        }
    }
}
