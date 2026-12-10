//! Signed app-only OTA. Images are retained in the backend; no paths or secrets in logs.
use ring::signature::{UnparsedPublicKey, ECDSA_P256_SHA256_FIXED};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::sync::Mutex;
use std::time::{Duration, Instant};

struct Package { lease: String, path: String, image: Vec<u8>, manifest: Value, touched: Instant }
static UPDATE: Mutex<Option<Package>> = Mutex::new(None);
const MIN_IMAGE: usize = 4096;
const MAX_IMAGE: usize = 4 * 1024 * 1024;
const OTA_BLOCK: usize = 4096;
const OTA_LAN_BLOCK: usize = 16 * 1024;
const OTA_HID_PAYLOAD: usize = 56;
const OTA_HID_BEGIN: u8 = 0x30;
const OTA_HID_DATA: u8 = 0x31;
const OTA_HID_END: u8 = 0x32;
const OTA_HID_RESULT: u8 = 0x33;
fn digest(bytes: &[u8]) -> String { crate::lan::hex(&Sha256::digest(bytes)) }
fn text<'a>(v: &'a Value, k: &str) -> Result<&'a str, String> {
    v[k].as_str().filter(|s| !s.is_empty() && s.len() <= 128).ok_or_else(|| format!("OTA_MANIFEST_{k}"))
}
fn validate(manifest: &Value, image: &[u8]) -> Result<(), String> {
    for (key, expected) in [("product","manapool"),("board_id","esp32s3-monitor"),
        ("target","esp32s3"),("baseline_id","aqm-s3-flex-v2"),
        ("layout_id","aqm-app4x2-res7-cfgflex-v2"),("signature_algorithm","ecdsa-p256-sha256")] {
        if text(manifest,key)? != expected { return Err(format!("OTA_MANIFEST_{key}")); }
    }
    for (key, expected) in [("schema", 2), ("ota_protocol", 2), ("config_schema", 1)] {
        if manifest[key].as_u64() != Some(expected) {
            return Err(format!("OTA_MANIFEST_{key}"));
        }
    }
    let version=text(manifest,"version")?;
    if version.len()>31 || !version.bytes().all(|byte| byte.is_ascii_graphic()) { return Err("OTA_VERSION".into()); }
    for key in ["sha256","resource_sha256"] {
        let s=text(manifest,key)?;
        if s.len()!=64 || !s.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)) { return Err("OTA_DIGEST_FORMAT".into()); }
    }
    if image.len()<MIN_IMAGE || image.len()>MAX_IMAGE || manifest["size"].as_u64()!=Some(image.len() as u64) { return Err("OTA_IMAGE_SIZE".into()); }
    if digest(image)!=manifest["sha256"] { return Err("OTA_IMAGE_SHA256".into()); }
    // ESP image header, ESP32-S3 chip id, first segment's app descriptor.
    if image[0]!=0xe9 || image[1]==0 || image[1]>16 || u16::from_le_bytes([image[12],image[13]])!=9
        || image[23]!=1 || image[32..36]!=[0x32,0x54,0xcd,0xab] { return Err("OTA_APP_IMAGE_REQUIRED".into()); }
    let cstr=|slice:&[u8]| String::from_utf8_lossy(&slice[..slice.iter().position(|b| *b==0).unwrap_or(slice.len())]).into_owned();
    if cstr(&image[48..80])!=version || cstr(&image[80..112])!="manapool" { return Err("OTA_APP_DESCRIPTION".into()); }
    let mut cursor=24usize;
    let mut checksum=0xefu8;
    for _ in 0..image[1] {
        let header=image.get(cursor..cursor+8).ok_or("OTA_SEGMENT_HEADER")?;
        let length=u32::from_le_bytes(header[4..8].try_into().unwrap()) as usize;
        let end=cursor.checked_add(8).and_then(|n|n.checked_add(length)).ok_or("OTA_SEGMENT_SIZE")?;
        for b in image.get(cursor+8..end).ok_or("OTA_SEGMENT_SIZE")? { checksum^=b; }
        cursor=end;
    }
    let aligned=(cursor+16)&!15;
    if image.len()!=aligned+32 || image[aligned-1]!=checksum { return Err("OTA_IMAGE_LENGTH_OR_CHECKSUM".into()); }
    if Sha256::digest(&image[..aligned]).as_slice()!=&image[aligned..] { return Err("OTA_APPENDED_HASH".into()); }
    Ok(())
}
const SIGNED_HEADER: usize = 184;
const PUBLIC_KEY_END: usize = SIGNED_HEADER + 65;
const PACKAGE_HEADER: usize = PUBLIC_KEY_END + 64;
const OTA_MAGIC: &[u8; 8] = b"MNPOTA2\0";

// Fixed-width fields must be ASCII, NUL-terminated, and zero-padded.
fn package_text(bytes: &[u8], key: &str) -> Result<String, String> {
    let end = bytes.iter().position(|b| *b == 0).ok_or_else(|| format!("OTA_PACKAGE_{key}"))?;
    if end == 0 || !bytes[..end].iter().all(u8::is_ascii_graphic) || bytes[end..].iter().any(|b| *b != 0) {
        return Err(format!("OTA_PACKAGE_{key}"));
    }
    String::from_utf8(bytes[..end].to_vec()).map_err(|_| format!("OTA_PACKAGE_{key}"))
}

fn parse_package(package: &[u8]) -> Result<(Value, Vec<u8>), String> {
    if package.len() < PACKAGE_HEADER || &package[..8] != OTA_MAGIC {
        return Err("OTA_PACKAGE_HEADER".into());
    }
    let size = u32::from_le_bytes(package[8..12].try_into().unwrap()) as usize;
    if size > MAX_IMAGE || package.len().checked_sub(PACKAGE_HEADER) != Some(size) {
        return Err("OTA_IMAGE_SIZE".into());
    }
    let public_key = &package[SIGNED_HEADER..PUBLIC_KEY_END];
    let signature = &package[PUBLIC_KEY_END..PACKAGE_HEADER];
    UnparsedPublicKey::new(&ECDSA_P256_SHA256_FIXED, public_key)
        .verify(&package[..SIGNED_HEADER], signature)
        .map_err(|_| "OTA_SIGNATURE_INVALID")?;
    let manifest = json!({
        "schema": 2,
        "product": "manapool",
        "signature_algorithm": "ecdsa-p256-sha256",
        "signing_key_sha256": digest(public_key),
        "signature": crate::lan::hex(signature),
        "version": package_text(&package[12..44], "version")?,
        "size": size,
        "sha256": crate::lan::hex(&package[44..76]),
        "resource_sha256": crate::lan::hex(&package[76..108]),
        "board_id": package_text(&package[108..124], "board_id")?,
        "target": package_text(&package[124..132], "target")?,
        "baseline_id": package_text(&package[132..148], "baseline_id")?,
        "layout_id": package_text(&package[148..180], "layout_id")?,
        "config_schema": u16::from_le_bytes(package[180..182].try_into().unwrap()),
        "ota_protocol": u16::from_le_bytes(package[182..184].try_into().unwrap())
    });
    let image = &package[PACKAGE_HEADER..];
    validate(&manifest, image)?;
    Ok((manifest, image.to_vec()))
}
fn expire(slot: &mut Option<Package>) {
    if slot.as_ref().is_some_and(|p|p.touched.elapsed()>Duration::from_secs(180)) { *slot=None; }
}
pub fn guard(request: &Value) -> Result<(), String> {
    let mut slot=UPDATE.lock().map_err(|_|"OTA_LOCK")?; expire(&mut slot);
    if slot.is_some() && !matches!(request["op"].as_str(),Some("hello"|"status")) { return Err("固件升级期间暂停设备配置操作".into()); }
    Ok(())
}
#[tauri::command]
pub fn firmware_prepare(path:String, image:Vec<u8>) -> Result<Value,String> {
    if path.is_empty() { return Err("OTA_DEVICE_REQUIRED".into()); }
    let (manifest,image)=parse_package(&image)?;
    let mut slot=UPDATE.lock().map_err(|_|"OTA_LOCK")?; expire(&mut slot);
    if slot.is_some() { return Err("OTA_ALREADY_ACTIVE".into()); }
    let lease=format!("{:032x}",rand::random::<u128>());
    let result=json!({"lease":lease,"size":image.len(),"sha256":digest(&image),"image_sha256":crate::lan::hex(&image[image.len()-32..]),"manifest":manifest.clone()});
    *slot=Some(Package{lease,path,image,manifest,touched:Instant::now()}); Ok(result)
}
#[tauri::command]
pub fn firmware_chunk(lease:String, offset:usize) -> Result<Value,String> {
    let mut slot=UPDATE.lock().map_err(|_|"OTA_LOCK")?;
    let p=slot.as_mut().filter(|p|p.lease==lease).ok_or("OTA_LEASE")?;
    if offset>=p.image.len() || offset%4096!=0 { return Err("OTA_OFFSET".into()); }
    p.touched=Instant::now();
    let data=&p.image[offset..(offset+4096).min(p.image.len())];
    Ok(json!({"offset":offset,"length":data.len(),"sha256":digest(data),"data":crate::lan::hex(data)}))
}

fn usb_report(command: u8, block_index: u16) -> [u8; 64] {
    let mut report = [0; 64];
    report[..4].copy_from_slice(&[b'A', b'Q', 2, command]);
    report[4..6].copy_from_slice(&block_index.to_le_bytes());
    report
}

fn usb_result_error(code: u8) -> Option<String> {
    let reason = match code {
        0 => return None,
        1 => "OTA_USB_BLOCK_REJECTED",
        2 => "OTA_USB_SESSION_OR_OWNER",
        3 => "OTA_USB_BLOCK_POSITION",
        4 => "OTA_USB_BLOCK_SEQUENCE",
        5 => "OTA_USB_BLOCK_CRC32",
        6 => "OTA_USB_BLOCK_BUSY",
        7 => "OTA_USB_FLASH_WRITE",
        8 => "OTA_USB_FLASH_TIMEOUT",
        9 => "OTA_USB_BLOCK_END_FORMAT",
        other => return Some(format!("OTA_USB_RESULT_CODE:{other}")),
    };
    Some(reason.into())
}

fn send_usb_block(
    token: &[u8; 32],
    offset: usize,
    data: &[u8],
    mut write: impl FnMut(&[u8; 64]) -> Result<(), String>,
) -> Result<u16, String> {
    let index = (offset / OTA_BLOCK) as u16;
    let mut begin = usb_report(OTA_HID_BEGIN, index);
    begin[6..8].copy_from_slice(&(data.len() as u16).to_le_bytes());
    begin[8..12].copy_from_slice(&(offset as u32).to_le_bytes());
    begin[12..16].copy_from_slice(&crc32fast::hash(data).to_le_bytes());
    begin[16..48].copy_from_slice(token);
    write(&begin)?;

    for (sequence, bytes) in data.chunks(OTA_HID_PAYLOAD).enumerate() {
        let mut report = usb_report(OTA_HID_DATA, index);
        report[6] = sequence as u8;
        report[7] = bytes.len() as u8;
        report[8..8 + bytes.len()].copy_from_slice(bytes);
        write(&report)?;
    }

    let mut end = usb_report(OTA_HID_END, index);
    end[8..40].copy_from_slice(token);
    write(&end)?;
    Ok(index)
}

#[tauri::command]
pub async fn firmware_usb_block(lease: String, session: String, offset: usize) -> Result<Value, String> {
    let token: [u8; 32] = session.as_bytes().try_into().map_err(|_| "OTA_SESSION_FORMAT")?;
    if !token.iter().all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(byte)) {
        return Err("OTA_SESSION_FORMAT".into());
    }
    let (path, data) = {
        let mut slot = UPDATE.lock().map_err(|_| "OTA_LOCK")?;
        expire(&mut slot);
        let package = slot.as_mut().filter(|p| p.lease == lease).ok_or("OTA_LEASE")?;
        if package.path.starts_with("lan://") {
            return Err("OTA_USB_REQUIRED".into());
        }
        if offset >= package.image.len() || offset % OTA_BLOCK != 0 {
            return Err("OTA_OFFSET".into());
        }
        package.touched = Instant::now();
        let end = (offset + OTA_BLOCK).min(package.image.len());
        (package.path.clone(), package.image[offset..end].to_vec())
    };
    tauri::async_runtime::spawn_blocking(move || {
        crate::with_hid_device(&path, |device| {
            let index = send_usb_block(&token, offset, &data, |report| {
                // The leading zero is the HIDAPI report ID; the device sees 64 bytes.
                let mut wire = [0; 65];
                wire[1..].copy_from_slice(report);
                if device.write(&wire).map_err(|_| "OTA_USB_WRITE")? != wire.len() {
                    return Err("OTA_USB_SHORT_WRITE".into());
                }
                Ok(())
            })?;

            let mut report = [0; 64];
            let size = device.read_timeout(&mut report, 12_000).map_err(|_| "OTA_USB_READ")?;
            if size == 0 {
                return Err("OTA_USB_RESULT_TIMEOUT".into());
            }
            if size != report.len() || report[..6] != usb_report(OTA_HID_RESULT, index)[..6] || report[7] != 0 {
                return Err("OTA_USB_RESULT_FORMAT".into());
            }
            if let Some(error) = usb_result_error(report[6]) {
                return Ok(json!({"ok": false, "error": error}));
            }
            let next = u32::from_le_bytes(report[8..12].try_into().unwrap()) as usize;
            if next != offset + data.len() {
                return Err("OTA_USB_RESULT_OFFSET".into());
            }
            Ok(json!({"ok": true, "result": {"next_offset": next}}))
        })
    }).await.map_err(|_| "OTA_USB_TASK")?
}
#[tauri::command]
pub async fn firmware_lan_block(lease: String, session: String, offset: usize) -> Result<Value, String> {
    let started = Instant::now();
    let token = session.as_bytes();
    if token.len() != 32 || !token.iter().all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(byte)) {
        return Err("OTA_SESSION_FORMAT".into());
    }
    let (path, payload) = {
        let mut slot = UPDATE.lock().map_err(|_| "OTA_LOCK")?;
        expire(&mut slot);
        let package = slot.as_mut().filter(|p| p.lease == lease).ok_or("OTA_LEASE")?;
        if !package.path.starts_with("lan://") {
            return Err("OTA_LAN_REQUIRED".into());
        }
        if offset >= package.image.len() || offset % OTA_LAN_BLOCK != 0 {
            return Err("OTA_OFFSET".into());
        }
        package.touched = Instant::now();
        let end = (offset + OTA_LAN_BLOCK).min(package.image.len());
        let data = &package.image[offset..end];
        let mut payload = Vec::with_capacity(40 + data.len());
        payload.extend_from_slice(token);
        payload.extend_from_slice(&(offset as u32).to_le_bytes());
        payload.extend_from_slice(&crc32fast::hash(data).to_le_bytes());
        payload.extend_from_slice(data);
        (package.path.clone(), payload)
    };
    tauri::async_runtime::spawn_blocking(move || {
        let (id, host) = path.strip_prefix("lan://")
            .and_then(|lan| lan.split_once('@')).ok_or("OTA_LAN_ADDRESS")?;
        let dispatch_us = crate::lan::elapsed_us(started);
        let mut timing = crate::lan::OtaLanTiming::default();
        let mut response = match crate::lan::ota_block(host, id, &payload, &mut timing) {
            Ok(result) => result,
            Err(error) => json!({"ok": false, "error": error}),
        };
        if let Some(object) = response.as_object_mut() {
            object.insert("desktop_timing".into(), json!({
                "offset": offset,
                "length": payload.len() - 40,
                "dispatch_us": dispatch_us,
                "transport": timing,
            }));
        }
        Ok(response)
    }).await.map_err(|_| "OTA_LAN_TASK")?
}

#[tauri::command]
pub async fn firmware_request(lease:String, mut request:Value) -> Result<Value,String> {
    let path={ let mut slot=UPDATE.lock().map_err(|_|"OTA_LOCK")?;
        let p=slot.as_mut().filter(|p|p.lease==lease).ok_or("OTA_LEASE")?;
        if !matches!(request["op"].as_str(),Some("hello"|"status"|"ota.begin"|"ota.status"|"ota.write"|"ota.finalize"|"ota.activate"|"ota.abort")) { return Err("OTA_COMMAND".into()); }
        if request["op"].as_str()==Some("ota.begin") { request["manifest"]=p.manifest.clone(); }
        p.touched=Instant::now(); p.path.clone() };
    tauri::async_runtime::spawn_blocking(move || {
        if let Some(lan)=path.strip_prefix("lan://") {
            let (id,host)=lan.split_once('@').ok_or("OTA_LAN_ADDRESS")?;
            crate::lan::exchange(host,id,&request)
        } else { crate::hid_exchange(&path,&request) }
    }).await.map_err(|_|"OTA_TASK")?
}
#[tauri::command]
pub fn firmware_release(lease:String) -> Result<(),String> {
    let mut slot=UPDATE.lock().map_err(|_|"OTA_LOCK")?;
    if slot.as_ref().is_some_and(|p|p.lease!=lease) { return Err("OTA_LEASE".into()); }
    *slot=None; Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn usb_block_results_preserve_the_device_failure_reason() {
        let expected = [
            "OTA_USB_BLOCK_REJECTED", "OTA_USB_SESSION_OR_OWNER", "OTA_USB_BLOCK_POSITION",
            "OTA_USB_BLOCK_SEQUENCE", "OTA_USB_BLOCK_CRC32", "OTA_USB_BLOCK_BUSY",
            "OTA_USB_FLASH_WRITE", "OTA_USB_FLASH_TIMEOUT", "OTA_USB_BLOCK_END_FORMAT",
        ];
        assert_eq!(usb_result_error(0), None);
        for (index, reason) in expected.iter().enumerate() {
            assert_eq!(usb_result_error(index as u8 + 1).as_deref(), Some(*reason));
        }
        assert_eq!(usb_result_error(42).as_deref(), Some("OTA_USB_RESULT_CODE:42"));
    }
    #[test]
    fn usb_stream_sends_begin_raw_reports_and_end_without_reads() {
        let token = *b"0123456789abcdef0123456789abcdef";
        let data: Vec<u8> = (0..OTA_BLOCK).map(|index| index as u8).collect();
        let mut reports = Vec::new();
        let index = send_usb_block(&token, 4096, &data, |report| {
            reports.push(*report);
            Ok(())
        }).unwrap();
        assert_eq!(index, 1);
        assert_eq!(reports.len(), 76);
        let begin = reports.first().unwrap();
        assert_eq!(&begin[..8], b"AQ\x02\x30\x01\x00\x00\x10");
        assert_eq!(&begin[8..12], &4096u32.to_le_bytes());
        assert_eq!(&begin[12..16], &crc32fast::hash(&data).to_le_bytes());
        assert_eq!(&begin[16..48], &token);
        for (index, (report, bytes)) in reports[1..75].iter().zip(data.chunks(56)).enumerate() {
            assert_eq!(&report[..6], b"AQ\x02\x31\x01\x00");
            assert_eq!(report[6], index as u8);
            assert_eq!(report[7] as usize, bytes.len());
            assert_eq!(&report[8..8 + bytes.len()], bytes);
            assert!(report[8 + bytes.len()..].iter().all(|byte| *byte == 0));
        }
        let end = reports.last().unwrap();
        assert_eq!(&end[..8], b"AQ\x02\x32\x01\x00\x00\x00");
        assert_eq!(&end[8..40], &token);
    }
    fn fixture()->(Value,Vec<u8>) {
        let mut b=vec![0u8;4144];b[0]=0xe9;b[1]=1;b[12]=9;b[23]=1;
        b[28..32].copy_from_slice(&4096u32.to_le_bytes()); b[32..36].copy_from_slice(&[0x32,0x54,0xcd,0xab]);
        b[48..53].copy_from_slice(b"1.0.0");b[80..88].copy_from_slice(b"manapool");
        b[4143]=b[32..4128].iter().fold(0xef,|a,b|a^b);
        let hash=Sha256::digest(&b);b.extend_from_slice(&hash);
        let m=json!({"schema":2,"ota_protocol":2,"config_schema":1,"product":"manapool","board_id":"esp32s3-monitor","target":"esp32s3","baseline_id":"aqm-s3-flex-v2","layout_id":"aqm-app4x2-res7-cfgflex-v2","signature_algorithm":"ecdsa-p256-sha256","version":"1.0.0","size":b.len(),"sha256":digest(&b),"resource_sha256":"a".repeat(64)});(m,b)
    }
    #[test] fn checks_actual_image_not_just_manifest_hash(){
        let (mut m,mut b)=fixture(); assert!(validate(&m,&b).is_ok());
        b[100]^=1;m["sha256"]=json!(digest(&b));assert!(validate(&m,&b).is_err());
        let (mut m,mut b)=fixture();b.push(0);m["size"]=json!(b.len());m["sha256"]=json!(digest(&b));assert!(validate(&m,&b).is_err());
    }
    #[test] fn rejects_target_and_version_mismatch(){let (mut m,b)=fixture();m["version"]=json!("2.0.0");assert!(validate(&m,&b).is_err());let (mut m,b)=fixture();m["target"]=json!("esp32");assert!(validate(&m,&b).is_err());}
    fn package(image: &[u8]) -> Vec<u8> {
        let mut result = vec![0u8; PACKAGE_HEADER];
        result[..8].copy_from_slice(OTA_MAGIC);
        result[8..12].copy_from_slice(&(image.len() as u32).to_le_bytes());
        result[12..17].copy_from_slice(b"1.0.0");
        result[44..76].copy_from_slice(&Sha256::digest(image));
        result[76..108].fill(0xaa);
        result[108..123].copy_from_slice(b"esp32s3-monitor");
        result[124..131].copy_from_slice(b"esp32s3");
        result[132..146].copy_from_slice(b"aqm-s3-flex-v2");
        result[148..174].copy_from_slice(b"aqm-app4x2-res7-cfgflex-v2");
        result[180..182].copy_from_slice(&1u16.to_le_bytes());
        result[182..184].copy_from_slice(&2u16.to_le_bytes());
        let random = ring::rand::SystemRandom::new();
        let algorithm = &ring::signature::ECDSA_P256_SHA256_FIXED_SIGNING;
        let pkcs8 = ring::signature::EcdsaKeyPair::generate_pkcs8(algorithm, &random).unwrap();
        let key = ring::signature::EcdsaKeyPair::from_pkcs8(algorithm, pkcs8.as_ref(), &random).unwrap();
        let signature = key.sign(&random, &result[..SIGNED_HEADER]).unwrap();
        use ring::signature::KeyPair;
        result[SIGNED_HEADER..PUBLIC_KEY_END].copy_from_slice(key.public_key().as_ref());
        result[PUBLIC_KEY_END..PACKAGE_HEADER].copy_from_slice(signature.as_ref());
        result.extend_from_slice(image);
        result
    }
    #[test]
    fn parses_package_and_rejects_corruption() {
        let (_, image) = fixture();
        let bytes = package(&image);
        let (manifest, parsed) = parse_package(&bytes).unwrap();
        assert_eq!(parsed, image);
        assert_eq!(manifest["resource_sha256"], "aa".repeat(32));
        assert_eq!(manifest["signing_key_sha256"], digest(&bytes[SIGNED_HEADER..PUBLIC_KEY_END]));
        assert_eq!(manifest["signature"], crate::lan::hex(&bytes[PUBLIC_KEY_END..PACKAGE_HEADER]));
        assert!(parse_package(&bytes[..SIGNED_HEADER]).is_err());
        assert!(parse_package(&bytes[..bytes.len()-1]).is_err());
        let mut bad = bytes.clone();
        bad[..8].copy_from_slice(b"AQMOTA1\0");
        assert_eq!(parse_package(&bad).unwrap_err(), "OTA_PACKAGE_HEADER");
        for offset in [76, SIGNED_HEADER + 1, PUBLIC_KEY_END] {
            let mut bad = bytes.clone();
            bad[offset] ^= 1;
            assert_eq!(parse_package(&bad).unwrap_err(), "OTA_SIGNATURE_INVALID");
        }
        let mut bad = bytes.clone();
        bad[PACKAGE_HEADER + 1] ^= 1;
        assert_eq!(parse_package(&bad).unwrap_err(), "OTA_IMAGE_SHA256");
        let mut bad = bytes.clone(); bad[44] ^= 1;
        assert!(parse_package(&bad).is_err());
        let mut bad = bytes.clone(); bad[12] = b'2';
        assert!(parse_package(&bad).is_err());
        let mut bad = bytes.clone(); bad[124] = b'x';
        assert!(parse_package(&bad).is_err());
        let mut bad = bytes.clone(); bad[20] = b'x';
        assert!(parse_package(&bad).is_err());
    }
    #[test]
    #[ignore = "Requires explicitly selected local package; no device or network access"]
    fn validates_built_baseline_package() {
        let path = std::env::var("AQM_OTA_TEST_PACKAGE").expect("Set AQM_OTA_TEST_PACKAGE to the generated package file");
        let mut bytes = std::fs::read(path).unwrap();
        parse_package(&bytes).expect("Built OTA package and ESP32 application must pass the desktop validator");
        bytes[PUBLIC_KEY_END] ^= 1;
        assert_eq!(parse_package(&bytes).unwrap_err(), "OTA_SIGNATURE_INVALID");
        bytes[PUBLIC_KEY_END] ^= 1;
        bytes[PACKAGE_HEADER] ^= 1;
        assert_eq!(parse_package(&bytes).unwrap_err(), "OTA_IMAGE_SHA256");
    }
}
