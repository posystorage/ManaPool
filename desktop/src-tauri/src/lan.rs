use crate::vault;
use aes_gcm::{
    aead::{Aead, Payload},
    Aes256Gcm, KeyInit, Nonce,
};
use base64::{engine::general_purpose::STANDARD, Engine};
use rand::RngCore;
use reqwest::blocking::{Body, Client, RequestBuilder};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::{
    io::{self, Cursor, Read},
    net::{IpAddr, UdpSocket},
    sync::{Arc, Mutex, MutexGuard, OnceLock},
    time::{Duration, Instant},
};
static LAN: Mutex<Option<LanSession>> = Mutex::new(None);
static CLIENT: OnceLock<Client> = OnceLock::new();
const BODY_SEGMENT: usize = 1024;
const UNCERTAIN_RESULT: &str = "LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY";

struct LanSession {
    host: String,
    id: String,
    key: Vec<u8>,
    boot: Vec<u8>,
    boothex: String,
    counter: u64,
    binary_available: bool,
    binary_ready: bool,
    paced: bool,
}

fn lock_session(cache: &Mutex<Option<LanSession>>) -> MutexGuard<'_, Option<LanSession>> {
    recover_session(cache, cache.lock())
}

fn recover_session<'a>(
    cache: &Mutex<Option<LanSession>>,
    locked: std::sync::LockResult<MutexGuard<'a, Option<LanSession>>>,
) -> MutexGuard<'a, Option<LanSession>> {
    match locked {
        Ok(session) => session,
        Err(poisoned) => {
            let mut session = poisoned.into_inner();
            // The peer may have consumed a counter before the panic. Require a
            // fresh hello before sending another command.
            *session = None;
            cache.clear_poison();
            session
        }
    }
}

fn probe_session(cache: &Mutex<Option<LanSession>>) -> Result<MutexGuard<'_, Option<LanSession>>, String> {
    match cache.try_lock() {
        Ok(session) => Ok(session),
        Err(std::sync::TryLockError::WouldBlock) => Err("LAN_BUSY".into()),
        Err(std::sync::TryLockError::Poisoned(error)) => Ok(recover_session(cache, Err(error))),
    }
}

fn confirmed_session(
    previous: Option<LanSession>,
    mut next: LanSession,
    op: Option<&str>,
    command_ok: bool,
) -> LanSession {
    let same_session = previous.as_ref().filter(|session| {
        session.host == next.host && session.id == next.id && session.boot == next.boot
            && session.key == next.key && session.counter < next.counter
    });
    next.binary_ready = next.binary_available
        && (matches!(op, Some("ota.begin" | "ota.status"))
            || same_session.is_some_and(|session| session.binary_ready));
    next.paced = next.binary_ready
        && same_session.is_some_and(|session| session.paced)
        && !(op == Some("ota.begin") && command_ok);
    next
}

// Keep Content-Length while allowing the TCP sender to drain between writes.
// This also works with the original ESP HTTP handler (no chunked encoding).
struct PacedBody(Cursor<Vec<u8>>);

impl Read for PacedBody {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if self.0.position() != 0 && self.0.position() < self.0.get_ref().len() as u64 {
            std::thread::sleep(Duration::from_millis(15));
        }
        let count = out.len().min(BODY_SEGMENT);
        self.0.read(&mut out[..count])
    }
}

// Blocking reqwest calls Read when its body producer needs the next chunk.
// This timestamp tracks the final chunk handed to that producer, not delivery
// to the OS or arrival at the ESP32.
struct TracedPacedBody {
    body: PacedBody,
    started: Instant,
    last_body_read_us: Arc<OnceLock<u64>>,
}

impl Read for TracedPacedBody {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        let count = self.body.read(out)?;
        if count != 0 && self.body.0.position() == self.body.0.get_ref().len() as u64 {
            let _ = self.last_body_read_us.set(elapsed_us(self.started));
        }
        Ok(count)
    }
}
pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}
pub fn unhex(s: &str) -> Result<Vec<u8>, String> {
    if s.len() % 2 != 0 || s.len() > 131072 || !s.is_ascii() {
        return Err("HEX".into());
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).map_err(|_| "HEX".into()))
        .collect()
}
fn crypt(
    encrypt: bool,
    key: &[u8],
    boot: &[u8],
    counter: u64,
    id: &str,
    reply: bool,
    input: &[u8],
    nonce: &[u8; 12],
) -> Result<Vec<u8>, String> {
    if key.len() != 32 || boot.len() != 16 || counter == 0 || counter > 9007199254740991 {
        return Err("LAN_ENVELOPE".into());
    }
    let mut seed = key.to_vec();
    seed.extend_from_slice(boot);
    seed.push(u8::from(reply));
    let derived = Sha256::digest(&seed);
    let cipher = Aes256Gcm::new_from_slice(&derived).map_err(|_| "LAN_KEY")?;
    let aad = format!(
        "aqm-lan/3:{id}:{}:{counter}",
        if reply { "response" } else { "request" }
    );
    let p = Payload {
        msg: input,
        aad: aad.as_bytes(),
    };
    if encrypt {
        cipher.encrypt(Nonce::from_slice(nonce), p)
    } else {
        cipher.decrypt(Nonce::from_slice(nonce), p)
    }
    .map_err(|_| "LAN_AUTHENTICATION".into())
}
fn local_host(host: &str) -> Result<String, String> {
    let ip: IpAddr = host.parse().map_err(|_| "请输入局域网 IP 地址")?;
    match ip {
        IpAddr::V4(v) if v.is_private() || v.is_link_local() || v.is_loopback() => {
            Ok(v.to_string())
        }
        _ => Err("LAN_IPV4_PRIVATE_ONLY".into()),
    }
}
fn client() -> Result<&'static Client, String> {
    if let Some(client) = CLIENT.get() {
        return Ok(client);
    }
    let client = Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(3))
        .timeout(Duration::from_secs(20))
        .pool_idle_timeout(Duration::from_secs(5))
        .pool_max_idle_per_host(1)
        .tcp_nodelay(true)
        .build()
        .map_err(|_| "LAN_CLIENT")?;
    Ok(CLIENT.get_or_init(|| client))
}
fn read(response: reqwest::blocking::Response) -> Result<Value, String> {
    if !response.status().is_success() {
        return Err("LAN_REJECTED_RECONNECT_REQUIRED".into());
    }
    let mut bytes = Vec::new();
    response
        .take(131073)
        .read_to_end(&mut bytes)
        .map_err(|_| "LAN_RESPONSE")?;
    if bytes.len() > 131072 {
        return Err("LAN_RESPONSE_LIMIT".into());
    }
    serde_json::from_slice(&bytes).map_err(|_| "LAN_JSON".into())
}

fn read_command_response(
    response: reqwest::blocking::Response,
    key: &[u8],
    boot: &[u8],
    boothex: &str,
    id: &str,
    counter: u64,
    nonce: &[u8; 12],
) -> Result<Value, String> {
    if response.status() == reqwest::StatusCode::REQUEST_TIMEOUT {
        return Err("LAN_REQUEST_BODY_TIMEOUT".into());
    }
    let envelope = read(response).map_err(|_| UNCERTAIN_RESULT)?;
    if envelope["boot"] != boothex || envelope["counter"] != counter {
        return Err(UNCERTAIN_RESULT.into());
    }
    let ciphertext = envelope["ciphertext"].as_str().ok_or(UNCERTAIN_RESULT)?;
    let ciphertext = unhex(ciphertext).map_err(|_| UNCERTAIN_RESULT)?;
    let plain = crypt(false, key, boot, counter, id, true, &ciphertext, nonce)
        .map_err(|_| UNCERTAIN_RESULT)?;
    serde_json::from_slice(&plain).map_err(|_| UNCERTAIN_RESULT.into())
}

// A discovery hello shares one budget across session refresh and retries.
// Interactive requests and OTA retain the client's normal timeout.
fn timed_request(builder: RequestBuilder, deadline: Option<Instant>) -> Result<RequestBuilder, String> {
    let Some(end) = deadline else { return Ok(builder) };
    let remaining = end.saturating_duration_since(Instant::now());
    if remaining.is_zero() {
        return Err("LAN_OFFLINE".into());
    }
    Ok(builder.timeout(remaining))
}

fn transport_hello(client: &Client, host: &str, id: &str, deadline: Option<Instant>) -> Result<Value, String> {
    let response = timed_request(client.get(format!("http://{host}:8765/v3/hello")), deadline)?
        .send().map_err(|_| "LAN_OFFLINE")?;
    let hello = read(response)?;
    if hello["device_id"] != id || hello["protocol"] != 3 {
        return Err("LAN_DEVICE_ID".into());
    }
    Ok(hello)
}

fn pair_key(id: &str) -> Result<Vec<u8>, String> {
    let pair = vault::get(&format!("lan:{id}"))?;
    unhex(pair["key"].as_str().ok_or("LAN_PAIRING")?)
}

fn load_session(c: &Client, host: &str, id: &str, key: Vec<u8>, deadline: Option<Instant>) -> Result<LanSession, String> {
    let hello = transport_hello(c, host, id, deadline)?;
    let boothex = hello["boot"].as_str().ok_or("LAN_BOOT")?.to_owned();
    let boot = unhex(&boothex)?;
    let counter = hello["counter"].as_u64().ok_or("LAN_COUNTER")?;
    Ok(LanSession {
        host: host.into(),
        id: id.into(),
        key,
        boot,
        boothex,
        counter,
        binary_available: hello["lan_binary_v1"] == true,
        binary_ready: false,
        paced: false,
    })
}

fn can_reuse_session(op: Option<&str>) -> bool {
    // cards.get may migrate a legacy layout on first read. A 403 is issued
    // before dispatch, so the stale-session retry cannot repeat the migration.
    matches!(op, Some("desktop.presence" | "hello" | "status" | "account.list" | "display.get" | "cards.get" | "record.get" | "query.result"))
}

fn send_command(
    c: &Client,
    session: &LanSession,
    body: &[u8],
    nonce: &[u8; 12],
    counter: u64,
    deadline: Option<Instant>,
) -> Result<reqwest::blocking::Response, String> {
    let LanSession { host, id, key, boot, boothex, .. } = session;
    let cipher = crypt(true, key, boot, counter, id, false, body, nonce)?;
    let mut envelope = json!({"device_id":id,"boot":boothex,"counter":counter,"nonce":hex(nonce)});
    envelope["ciphertext_b64"] = json!(STANDARD.encode(&cipher));
    let bytes = serde_json::to_vec(&envelope).map_err(|_| "JSON")?;
    let request_body = if bytes.len() > BODY_SEGMENT {
        let length = bytes.len() as u64;
        Body::sized(PacedBody(Cursor::new(bytes)), length)
    } else {
        Body::from(bytes)
    };
    let post = || timed_request(c.post(format!("http://{host}:8765/v3/command"))
        .header(reqwest::header::CONTENT_TYPE, "application/json"), deadline);
    let mut response = post()?.body(request_body).send().map_err(|_| UNCERTAIN_RESULT)?;
    // A body-timeout response from this endpoint precedes dispatch, so it is
    // safe to retransmit this same encrypted request once.
    if response.status() == reqwest::StatusCode::REQUEST_TIMEOUT {
        let bytes = serde_json::to_vec(&envelope).map_err(|_| "JSON")?;
        let length = bytes.len() as u64;
        drop(response);
        response = post()?.body(Body::sized(PacedBody(Cursor::new(bytes)), length))
            .send().map_err(|_| UNCERTAIN_RESULT)?;
    }
    Ok(response)
}

pub fn exchange(host: &str, id: &str, request: &Value) -> Result<Value, String> {
    crate::account_list::exchange(request, |page| exchange_once(host, id, page, None))
}

fn exchange_once(host: &str, id: &str, request: &Value, deadline: Option<Instant>) -> Result<Value, String> {
    let host = local_host(host)?;
    let body = serde_json::to_vec(request).map_err(|_| "JSON")?;
    if body.len() > 32000 {
        return Err("MESSAGE_LIMIT".into());
    }
    let mut cached = if let Some(end) = deadline {
        if Instant::now() >= end {
            return Err("LAN_OFFLINE".into());
        }
        probe_session(&LAN)?
    } else {
        lock_session(&LAN)
    };
    let mut previous = cached.take();
    let key = pair_key(id)?;
    let c = client()?;
    let op = request["op"].as_str();
    let mut nonce = [0u8; 12];
    rand::thread_rng().fill_bytes(&mut nonce);
    if let Some(session) = previous.as_mut().filter(|s| {
        can_reuse_session(op) && s.host == host && s.id == id && s.key == key
    }) {
        let counter = session.counter.checked_add(1).ok_or("LAN_COUNTER")?;
        let response = send_command(c, session, &body, &nonce, counter, deadline)?;
        // A reboot or another client advancing the counter can cause a 403.
        // Only reads and the idempotent heartbeat can retry here.
        if response.status() != reqwest::StatusCode::FORBIDDEN {
            let result = read_command_response(response, &key, &session.boot, &session.boothex, id, counter, &nonce)?;
            session.counter = counter;
            *cached = previous;
            return Ok(result);
        }
        drop(response);
        rand::thread_rng().fill_bytes(&mut nonce);
    }
    let mut session = load_session(c, &host, id, key, deadline)?;
    let counter = session.counter.checked_add(1).ok_or("LAN_COUNTER")?;
    let response = send_command(c, &session, &body, &nonce, counter, deadline)?;
    let result = read_command_response(response, &session.key, &session.boot, &session.boothex, id, counter, &nonce)?;
    session.counter = counter;
    *cached = Some(confirmed_session(previous, session, op, result["ok"] == true));
    Ok(result)
}

fn binary_body(session: &LanSession, counter: u64, nonce: &[u8; 12], payload: &[u8]) -> Result<Vec<u8>, String> {
    let ciphertext = crypt(true, &session.key, &session.boot, counter, &session.id, false, payload, nonce)?;
    let mut body = Vec::with_capacity(36 + ciphertext.len());
    body.extend_from_slice(&session.boot);
    body.extend_from_slice(&counter.to_le_bytes());
    body.extend_from_slice(nonce);
    body.extend_from_slice(&ciphertext);
    Ok(body)
}

#[derive(serde::Serialize)]
pub struct OtaHttpAttempt {
    paced: bool,
    status: Option<u16>,
    request_to_headers_us: u64,
    last_body_read_us: Option<u64>,
    response_validation_us: Option<u64>,
}

#[derive(Default, serde::Serialize)]
pub struct OtaLanTiming {
    pub lock_us: u64,
    pub hello_us: Option<u64>,
    pub encode_us: u64,
    pub total_us: u64,
    pub attempts: Vec<OtaHttpAttempt>,
}

pub(crate) fn elapsed_us(start: Instant) -> u64 {
    start.elapsed().as_micros() as u64
}

pub fn ota_block(host: &str, id: &str, payload: &[u8], timing: &mut OtaLanTiming) -> Result<Value, String> {
    let started = Instant::now();
    let result = send_ota_block(host, id, payload, timing);
    timing.total_us = elapsed_us(started);
    result
}

fn send_ota_block(host: &str, id: &str, payload: &[u8], timing: &mut OtaLanTiming) -> Result<Value, String> {
    let waiting_for_lock = Instant::now();
    let mut cached = lock_session(&LAN);
    timing.lock_us = elapsed_us(waiting_for_lock);
    let host = local_host(host)?;
    let c = client()?;
    let mut session = match cached.take() {
        Some(session) if session.host == host && session.id == id && session.binary_ready => session,
        _ => {
            let refreshing = Instant::now();
            let key = pair_key(id)?;
            let session = load_session(c, &host, id, key, None);
            timing.hello_us = Some(elapsed_us(refreshing));
            let mut session = session?;
            if !session.binary_available {
                return Err("OTA_LAN_BINARY_UNAVAILABLE".into());
            }
            session.binary_ready = true;
            session
        }
    };
    let encoding = Instant::now();
    let counter = session.counter.checked_add(1).ok_or("LAN_COUNTER")?;
    let mut nonce = [0; 12];
    rand::thread_rng().fill_bytes(&mut nonce);
    let bytes = binary_body(&session, counter, &nonce, payload)?;
    timing.encode_us = elapsed_us(encoding);
    let post = || c.post(format!("http://{}:8765/v3/ota/block", session.host))
        .header(reqwest::header::CONTENT_TYPE, "application/octet-stream");
    let mut send = |bytes: Vec<u8>, paced: bool| {
        let sending = Instant::now();
        let last_body_read_us = Arc::new(OnceLock::new());
        let body = if paced {
            let length = bytes.len() as u64;
            let reader = TracedPacedBody {
                body: PacedBody(Cursor::new(bytes)),
                started: sending,
                last_body_read_us: Arc::clone(&last_body_read_us),
            };
            Body::sized(reader, length)
        } else {
            // Preserve reqwest's original buffered-body fast path.
            Body::from(bytes)
        };
        let result = post().body(body).send();
        timing.attempts.push(OtaHttpAttempt {
            paced,
            status: result.as_ref().ok().map(|response| response.status().as_u16()),
            request_to_headers_us: elapsed_us(sending),
            last_body_read_us: last_body_read_us.get().copied(),
            response_validation_us: None,
        });
        result.map_err(|_| UNCERTAIN_RESULT)
    };
    let mut response = send(bytes, session.paced)?;
    if !session.paced && response.status() == reqwest::StatusCode::REQUEST_TIMEOUT {
        drop(response);
        let bytes = binary_body(&session, counter, &nonce, payload)?;
        response = send(bytes, true)?;
        session.paced = true;
    }
    let explicit_timeout = response.status() == reqwest::StatusCode::REQUEST_TIMEOUT;
    let receiving_reply = Instant::now();
    let result = read_command_response(response, &session.key, &session.boot, &session.boothex, id, counter, &nonce);
    if let Some(attempt) = timing.attempts.last_mut() {
        attempt.response_validation_us = Some(elapsed_us(receiving_reply));
    }
    if result.is_ok() || explicit_timeout {
        // A 408 precedes dispatch and keeps the prior confirmed counter. An
        // authenticated reply proves consumption even if the command failed.
        if result.is_ok() {
            session.counter = counter;
        }
        *cached = Some(session);
    }
    result
}

#[tauri::command]
pub fn lan_store_pair(device_id: String, key: String) -> Result<(), String> {
    if !device_id.starts_with("AQM-") || device_id.len() != 16 || unhex(&key)?.len() != 32 {
        return Err("LAN_PAIRING".into());
    }
    let mut cached = lock_session(&LAN);
    if cached.as_ref().is_some_and(|session| session.id == device_id) {
        *cached = None;
    }
    vault::put(&format!("lan:{device_id}"), &json!({"key":key}))
}
#[tauri::command]
pub async fn lan_request(host: String, device_id: String, request: Value, probe: Option<bool>) -> Result<Value, String> {
    crate::credential_device::front_end_request(&request)?;
    let deadline = (probe == Some(true) && request["op"] == "hello")
        .then(|| Instant::now() + Duration::from_secs(3));
    tauri::async_runtime::spawn_blocking(move || {
        crate::firmware_update::guard(&request)?;
        if deadline.is_some() {
            exchange_once(&host, &device_id, &request, deadline)
        } else {
            exchange(&host, &device_id, &request)
        }
    })
        .await
        .map_err(|_| "LAN_TASK")?
}
#[tauri::command]
pub async fn lan_discover() -> Result<Value, String> {
    tauri::async_runtime::spawn_blocking(|| {
        let socket = UdpSocket::bind("0.0.0.0:0").map_err(|_| "LAN_DISCOVERY")?;
        socket.set_broadcast(true).map_err(|_| "LAN_DISCOVERY")?;
        socket
            .set_read_timeout(Some(Duration::from_millis(150)))
            .map_err(|_| "LAN_DISCOVERY")?;
        let start = Instant::now();
        let mut next_probe = Duration::ZERO;
        let mut found = Vec::<Value>::new();
        // Finish before the next 2-second desktop discovery tick.
        while start.elapsed() < Duration::from_millis(1250) {
            if start.elapsed() >= next_probe {
                socket
                    .send_to(b"AQM_DISCOVER3", "255.255.255.255:8766")
                    .map_err(|_| "LAN_DISCOVERY")?;
                next_probe += Duration::from_millis(400);
            }
            let mut bytes = [0u8; 1024];
            if let Ok((n, peer)) = socket.recv_from(&mut bytes) {
                if let Ok(mut h) = serde_json::from_slice::<Value>(&bytes[..n]) {
                    if h["device_id"]
                        .as_str()
                        .is_some_and(|s| s.starts_with("AQM-"))
                        && h["protocol"] == 3
                        && !found.iter().any(|x| x["device_id"] == h["device_id"])
                    {
                        h["host"] = json!(peer.ip().to_string());
                        h["untrusted_discovery"] = json!(true);
                        found.push(h);
                    }
                }
            }
        }
        Ok(json!(found))
    })
    .await
    .map_err(|_| "LAN_TASK")?
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn discovery_does_not_queue_behind_a_slow_lan_operation() {
        let cache = Mutex::new(None);
        let guard = lock_session(&cache);
        assert!(matches!(probe_session(&cache), Err(e) if e == "LAN_BUSY"));
        drop(guard);
        assert!(probe_session(&cache).unwrap().is_none());
    }

    #[test]
    fn probe_deadline_limits_retries_without_overriding_normal_requests() {
        let client = client().unwrap();
        let request = || client.get("http://127.0.0.1/");
        let end = Instant::now() + Duration::from_secs(3);
        let first = timed_request(request(), Some(end)).unwrap().build().unwrap();
        let next = timed_request(request(), Some(end)).unwrap().build().unwrap();
        assert!(*first.timeout().unwrap() <= Duration::from_secs(3));
        assert!(next.timeout().unwrap() <= first.timeout().unwrap());
        assert_eq!(timed_request(request(), Some(Instant::now())).unwrap_err(), "LAN_OFFLINE");
        assert!(timed_request(request(), None).unwrap().build().unwrap().timeout().is_none());
    }
    #[test]
    fn aead_binds_counter_identity_boot_and_direction() {
        let key = [7u8; 32];
        let boot = [3u8; 16];
        let nonce = [5u8; 12];
        let c = crypt(true, &key, &boot, 1, "AQM-test", false, b"payload", &nonce).unwrap();
        assert_eq!(hex(&c), "87b510de5cd65e63ac38b5c964d1f439e3e5dda94e159f");
        assert_eq!(
            crypt(false, &key, &boot, 1, "AQM-test", false, &c, &nonce).unwrap(),
            b"payload"
        );
        for (id, counter, reply) in [
            ("AQM-other", 1, false),
            ("AQM-test", 2, false),
            ("AQM-test", 1, true),
        ] {
            assert!(crypt(false, &key, &boot, counter, id, reply, &c, &nonce).is_err());
        }
        let mut bad = c.clone();
        bad[0] ^= 1;
        assert!(crypt(false, &key, &boot, 1, "AQM-test", false, &bad, &nonce).is_err());
        assert!(crypt(false, &key, &[4u8; 16], 1, "AQM-test", false, &c, &nonce).is_err());
        assert_ne!(
            crypt(true, &key, &boot, 1, "AQM-test", false, b"payload", &[6u8; 12]).unwrap(),
            c
        );
        assert_eq!(crate::engine::digest(&c).len(), 64);
    }

    #[test]
    fn binary_ota_sends_one_fixed_header_and_aead_payload() {
        let session = LanSession {
            host: "127.0.0.1".into(), id: "AQM-test".into(), key: vec![7; 32],
            boot: vec![3; 16], boothex: hex(&[3; 16]), counter: 256, paced: false,
            binary_available: true, binary_ready: true,
        };
        let nonce = [5; 12];
        let payload = vec![0xab; 16 * 1024 + 40];
        let wire = binary_body(&session, 257, &nonce, &payload).unwrap();
        assert_eq!(wire.len(), 16 * 1024 + 92);
        assert_eq!(&wire[..16], &[3; 16]);
        assert_eq!(&wire[16..24], &257u64.to_le_bytes());
        assert_eq!(&wire[24..36], &nonce);
        assert_eq!(crypt(false, &session.key, &session.boot, 257, &session.id, false, &wire[36..], &nonce).unwrap(), payload);
    }

    fn test_session() -> LanSession {
        LanSession {
            host: "127.0.0.1".into(), id: "AQM-test".into(), key: vec![7; 32],
            boot: vec![3; 16], boothex: hex(&[3; 16]), counter: 256, paced: true,
            binary_available: true, binary_ready: true,
        }
    }

    #[test]
    fn paced_ota_survives_ordinary_commands_but_resets_for_new_session() {
        for op in ["hello", "status", "ota.status"] {
            let mut next = test_session();
            next.counter = 257;
            let session = confirmed_session(Some(test_session()), next, Some(op), true);
            assert_eq!(session.counter, 257);
            assert!(session.binary_ready);
            assert!(session.paced);
        }
        let mut next = test_session();
        next.counter = 257;
        assert!(!confirmed_session(Some(test_session()), next, Some("ota.begin"), true).paced);
        assert!(!confirmed_session(Some(test_session()), test_session(), Some("hello"), true).binary_ready);
        let mut changed_boot = test_session();
        changed_boot.boot = vec![4; 16];
        let session = confirmed_session(Some(test_session()), changed_boot, Some("status"), true);
        assert!(!session.binary_ready);
        assert_eq!(session.boot, vec![4; 16]);
        assert!(!confirmed_session(None, test_session(), Some("status"), true).binary_ready);
        let mut legacy = test_session();
        legacy.binary_available = false;
        assert!(!confirmed_session(None, legacy, Some("ota.status"), true).binary_ready);
    }

    #[test]
    fn only_reads_and_presence_can_skip_hello_and_retry_a_stale_session() {
        for op in ["desktop.presence", "hello", "status", "account.list", "display.get", "cards.get", "record.get", "query.result"] {
            assert!(can_reuse_session(Some(op)));
        }
        for op in ["desktop.connect", "desktop.disconnect", "account.put", "cards.put", "record.put", "query.start", "wifi.connect", "credential.transfer", "ota.begin"] {
            assert!(!can_reuse_session(Some(op)));
        }
        assert!(!can_reuse_session(None));
    }

    #[test]
    fn poisoned_cache_discards_unconfirmed_session() {
        let cache = Arc::new(Mutex::new(Some(test_session())));
        let poisoned = Arc::clone(&cache);
        assert!(std::thread::spawn(move || {
            let _session = poisoned.lock().unwrap();
            panic!("synthetic LAN session failure");
        }).join().is_err());
        assert!(lock_session(&cache).is_none());
        assert!(!cache.is_poisoned());
    }
}
