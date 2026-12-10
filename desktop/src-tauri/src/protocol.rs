use crate::hid::HidDevice;
use std::time::{Duration, Instant};
pub const REPORT: usize = 64;
pub const PAYLOAD: usize = 48;
pub const MAX_MESSAGE: usize = 32000;
const ACK: u8 = 8;
const START: u8 = 1;
const END: u8 = 2;
const RESPONSE: u8 = 4;
pub fn frame(id: u32, seq: u16, flags: u8, bytes: &[u8]) -> [u8; REPORT] {
    assert!(bytes.len() <= PAYLOAD);
    let mut out = [0u8; REPORT];
    out[..4].copy_from_slice(&[0x41, 0x51, 3, flags]);
    out[4..8].copy_from_slice(&id.to_le_bytes());
    out[8..10].copy_from_slice(&seq.to_le_bytes());
    out[10..12].copy_from_slice(&(bytes.len() as u16).to_le_bytes());
    out[16..16 + bytes.len()].copy_from_slice(bytes);
    let mut hash = crc32fast::Hasher::new();
    hash.update(&out[..12]);
    hash.update(bytes);
    out[12..16].copy_from_slice(&hash.finalize().to_le_bytes());
    out
}
struct Incoming<'a> {
    id: u32,
    seq: u16,
    flags: u8,
    payload: &'a [u8],
}

impl Incoming<'_> {
    fn is_ack(&self) -> bool {
        self.flags == ACK && self.payload.is_empty()
    }

    fn is_response(&self) -> bool {
        self.flags & RESPONSE != 0
            && self.flags & !(START | END | RESPONSE) == 0
            && (self.flags & START != 0) == (self.seq == 0)
            && !self.payload.is_empty()
    }
}

fn parse(bytes: &[u8]) -> Result<Incoming<'_>, String> {
    if bytes.len() != REPORT || bytes[..3] != [0x41, 0x51, 3] {
        return Err("HID_REPORT_INVALID".into());
    }
    let len = u16::from_le_bytes([bytes[10], bytes[11]]) as usize;
    if len > PAYLOAD {
        return Err("HID_SEQUENCE_INVALID".into());
    }
    let mut hash = crc32fast::Hasher::new();
    hash.update(&bytes[..12]);
    hash.update(&bytes[16..16 + len]);
    if hash.finalize() != u32::from_le_bytes(bytes[12..16].try_into().unwrap()) {
        return Err("HID_CRC_INVALID".into());
    }
    Ok(Incoming {
        id: u32::from_le_bytes(bytes[4..8].try_into().unwrap()),
        seq: u16::from_le_bytes(bytes[8..10].try_into().unwrap()),
        flags: bytes[3],
        payload: &bytes[16..16 + len],
    })
}

fn receive(
    read: &mut impl FnMut(&mut [u8], i32) -> Result<usize, String>,
    id: u32,
    seq: u16,
    deadline: Instant,
    expect_ack: bool,
    packet: &mut [u8; REPORT],
) -> Result<(u8, usize), String> {
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(if expect_ack { "HID_ACK_TIMEOUT" } else { "DEVICE_TIMEOUT" }.into());
        }
        let timeout_ms = remaining.as_millis().clamp(1, 1000) as i32;
        let n = read(packet, timeout_ms)?;
        if n == 0 {
            continue;
        }
        let frame = parse(packet.get(..n).ok_or("HID_REPORT_INVALID")?)?;
        // IDs are allocated under the HID bus lock. Accept wrapping order, and
        // drop only intact ACKs/responses for earlier exchanges.
        let age = id.wrapping_sub(frame.id);
        if age != 0 && age < (1 << 31) && (frame.is_ack() || frame.is_response()) {
            continue;
        }
        if frame.id != id || frame.seq != seq {
            return Err("HID_SEQUENCE_INVALID".into());
        }
        if expect_ack && !frame.is_ack() {
            return Err("HID_ACK_INVALID".into());
        }
        if !expect_ack && !frame.is_response() {
            return Err("HID_RESPONSE_INVALID".into());
        }
        return Ok((frame.flags, frame.payload.len()));
    }
}

pub fn exchange(device: &HidDevice, id: u32, body: &[u8], timeout: Duration) -> Result<Vec<u8>, String> {
    exchange_with(id, body, timeout, Duration::from_secs(3),
        |report| device.write(report).map_err(|_| "HID_WRITE_FAILED".into()),
        |packet, ms| device.read_timeout(packet, ms).map_err(|_| "HID_READ_FAILED".into()))
}

fn exchange_with(
    id: u32,
    body: &[u8],
    timeout: Duration,
    ack_timeout: Duration,
    mut write: impl FnMut(&[u8]) -> Result<usize, String>,
    mut read: impl FnMut(&mut [u8], i32) -> Result<usize, String>,
) -> Result<Vec<u8>, String> {
    if body.is_empty() || body.len() > MAX_MESSAGE {
        return Err("MESSAGE_TOO_LARGE".into());
    }
    let count = body.len().div_ceil(PAYLOAD);
    for (i, part) in body.chunks(PAYLOAD).enumerate() {
        let flags = (if i == 0 { START } else { 0 }) | (if i + 1 == count { END } else { 0 });
        let packet = frame(id, i as u16, flags, part);
        // No report ID in descriptor. HIDAPI still requires an initial zero on writes.
        let mut report = [0u8; 65];
        report[1..].copy_from_slice(&packet);
        if write(&report)? != 65 {
            return Err("HID_SHORT_WRITE".into());
        }
        receive(&mut read, id, i as u16, Instant::now() + ack_timeout, true, &mut [0; REPORT])?;
    }
    let deadline = Instant::now() + timeout;
    let mut result = Vec::new();
    let mut seq = 0;
    loop {
        let mut packet = [0u8; REPORT];
        let (flags, size) = receive(&mut read, id, seq, deadline, false, &mut packet)?;
        if result.len() + size > MAX_MESSAGE {
            return Err("RESPONSE_TOO_LARGE".into());
        }
        result.extend_from_slice(&packet[16..16 + size]);
        if flags & END != 0 {
            return Ok(result);
        }
        seq += 1;
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn round_trip_and_corruption() {
        let a = frame(42, 3, 6, b"hello");
        let parsed = parse(&a).unwrap();
        assert_eq!((parsed.id, parsed.seq, parsed.flags, parsed.payload), (42, 3, 6, &b"hello"[..]));
        let mut b = a;
        b[16] ^= 1;
        assert!(parse(&b).is_err());
        assert!(parse(&a[..63]).is_err());
    }
    #[test]
    fn bounds() {
        let mut a = frame(1, 0, 3, b"x");
        a[10] = 49;
        assert!(parse(&a).is_err());
    }

    #[test]
    fn exchange_ignores_valid_older_frames_during_ack_and_response() {
        let mut writes = Vec::new();
        let mut incoming = [
            frame(u32::MAX, 1, ACK, b""),
            frame(0, 0, ACK, b""),
            frame(0, 1, ACK, b""),
            frame(u32::MAX, 0, START | RESPONSE, b"stale"),
            frame(0, 0, START | RESPONSE, b"first"),
            frame(0, 1, END | RESPONSE, b"second"),
        ].into_iter();
        let body = [42; PAYLOAD + 1];
        let result = exchange_with(0, &body, Duration::from_secs(1), Duration::from_secs(1),
            |report| { writes.push(report.to_vec()); Ok(report.len()) },
            |packet, _| { packet.copy_from_slice(&incoming.next().unwrap()); Ok(REPORT) });
        assert_eq!(result.unwrap(), b"firstsecond");
        assert_eq!(writes, [
            [&[0], &frame(0, 0, START, &body[..PAYLOAD])[..]].concat(),
            [&[0], &frame(0, 1, END, &body[PAYLOAD..])[..]].concat(),
        ]);
    }

    #[test]
    fn exchange_reports_ack_timeout_and_rejects_corrupt_or_wrong_sequence() {
        let result = exchange_with(12, b"request", Duration::from_secs(1),
            Duration::ZERO, |report| Ok(report.len()), |_, _| Ok(0));
        assert_eq!(result.unwrap_err(), "HID_ACK_TIMEOUT");
        let mut corrupt = frame(11, 0, ACK, b"");
        corrupt[12] ^= 1;
        for (incoming, error) in [
            (corrupt, "HID_CRC_INVALID"),
            (frame(13, 0, ACK, b""), "HID_SEQUENCE_INVALID"),
            (frame(12, 1, ACK, b""), "HID_SEQUENCE_INVALID"),
            (frame(12, 0, START | END | RESPONSE, b"reply"), "HID_ACK_INVALID"),
        ] {
            let result = exchange_with(12, b"request", Duration::from_secs(1),
                Duration::from_secs(1), |report| Ok(report.len()),
                |packet, _| { packet.copy_from_slice(&incoming); Ok(REPORT) });
            assert_eq!(result.unwrap_err(), error);
        }
    }
}
