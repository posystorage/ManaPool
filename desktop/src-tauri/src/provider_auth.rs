//! Normalize bounded provider DTOs; never persist raw Cockpit exports or signing keys.
use serde_json::{json, Map, Value};
pub fn supported(p: &str) -> bool {
    matches!(
        p,
        "copilot"
            | "kiro"
            | "grok"
            | "codebuddy"
            | "codebuddy-cn"
            | "workbuddy"
            | "zcode"
            | "trae"
            | "trae-solo"
            | "trae-cn"
            | "trae-solo-cn"
    )
}
fn has(c: &Value, k: &str) -> bool {
    c[k].as_str().is_some_and(|s| !s.is_empty())
}
// UTC Gregorian calendar, avoiding a device clock/date dependency in the Lua sandbox.
fn query_dates() -> (String, String) {
    let secs = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64;
    let z = secs / 86400 + 719468;
    let era = z / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let mut y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = mp + if mp < 10 { 3 } else { -9 };
    y += if m <= 2 { 1 } else { 0 };
    let time = format!(
        "{:02}:{:02}:{:02}",
        secs % 86400 / 3600,
        secs % 3600 / 60,
        secs % 60
    );
    (
        format!("{y:04}-{m:02}-{d:02} {time}"),
        format!("{:04}-12-31 23:59:59", y + 101),
    )
}
fn field(sources: &[&Value], aliases: &[&str]) -> Result<Option<Value>, String> {
    let mut found = None;
    for source in sources {
        for key in aliases {
            if let Some(v) = source.get(*key).filter(|v| !v.is_null()) {
                let v = match v {
                    Value::String(s) if !s.trim().is_empty() => json!(s.trim()),
                    Value::Number(_) => v.clone(),
                    Value::String(_) => continue,
                    _ => return Err("PROVIDER_AUTH_FIELD_TYPE".into()),
                };
                if found.as_ref().is_some_and(|old| old != &v) {
                    return Err("PROVIDER_AUTH_CONFLICT".into());
                }
                found = Some(v);
            }
        }
    }
    Ok(found)
}
pub fn normalize(p: &str, input: Value) -> Result<Value, String> {
    if !supported(p) || !input.is_object() || input.to_string().len() > 262144 {
        return Err("PROVIDER_AUTH_SCHEMA".into());
    }
    let mut sources = vec![&input];
    for key in [
        "credentials",
        "auth_raw",
        "kiro_auth_token_raw",
        "authToken",
        "trae_auth_raw",
    ] {
        if let Some(v) = input.get(key).filter(|v| v.is_object()) {
            sources.push(v);
        }
    }
    for source in &sources {
        for key in ["provider", "platform"] {
            if let Some(raw) = source[key].as_str() {
                let canonical = raw.replace('_', "-");
                if supported(&canonical) && canonical != p {
                    return Err("PROVIDER_MISMATCH".into());
                }
            }
        }
    }
    let mut out = Map::new();
    for (key, aliases) in [
        (
            "access_token",
            &["access_token", "accessToken", "Token"] as &[&str],
        ),
        (
            "refresh_token",
            &["refresh_token", "refreshToken", "RefreshToken"],
        ),
        ("expires_at", &["expires_at", "expiresAt", "TokenExpireAt"]),
        (
            "client_id",
            &["client_id", "clientId", "clientID", "ClientID"],
        ),
        ("client_secret", &["client_secret", "clientSecret"]),
        ("profile_arn", &["profile_arn", "profileArn"]),
        ("auth_method", &["auth_method", "authMethod"]),
        ("region", &["region"]),
        ("idc_region", &["idc_region", "idcRegion"]),
        ("runtime_region", &["runtime_region", "runtimeRegion"]),
        ("start_url", &["start_url", "startUrl"]),
        ("client_version", &["client_version", "clientVersion"]),
        ("app_version", &["app_version", "appVersion"]),
        ("routing_region", &["routing_region", "routingRegion"]),
        (
            "registration_expires_at",
            &[
                "registration_expires_at",
                "registrationExpiresAt",
                "clientSecretExpiresAt",
            ],
        ),
        ("package_end_time_begin", &["package_end_time_begin"]),
        ("package_end_time_end", &["package_end_time_end"]),
        ("refresh_owner", &["refresh_owner"]),
        ("upstream_provider", &["upstream_provider"]),
        (
            "auth_provider",
            &["auth_provider", "login_provider", "loginProvider"],
        ),
        ("uid", &["uid", "user_id", "userId"]),
        ("enterprise_id", &["enterprise_id", "enterpriseId"]),
        ("tenant_id", &["tenant_id", "tenantId"]),
        ("domain", &["domain"]),
        ("login_host", &["login_host", "loginHost"]),
        ("login_region", &["login_region", "loginRegion"]),
        ("store_region", &["store_region", "storeRegion"]),
        ("ai_region", &["ai_region", "AIRegion"]),
        ("token_type", &["token_type", "tokenType"]),
    ] {
        if let Some(v) = field(&sources, aliases)? {
            out.insert(key.into(), v);
        }
    }
    let mut c = Value::Object(out);
    for key in ["uid", "enterprise_id", "tenant_id"] {
        if c[key].is_number() {
            c[key] = json!(c[key].to_string());
        }
    }
    if !has(&c, "auth_provider") {
        if let Some(raw) = sources
            .iter()
            .filter_map(|s| s["provider"].as_str())
            .find(|v| !supported(&v.replace('_', "-")))
        {
            c["auth_provider"] = json!(raw);
        }
    }
    if c.get("refresh_owner").is_some()
        && !matches!(c["refresh_owner"].as_str(), Some("device" | "desktop"))
    {
        return Err("PROVIDER_REFRESH_OWNER".into());
    }
    for key in ["expires_at", "registration_expires_at"] {
        if let Some(n) = c[key]
            .as_i64()
            .or_else(|| c[key].as_str().and_then(|s| s.parse().ok()))
        {
            c[key] = json!(if n > 100_000_000_000 { n / 1000 } else { n });
        }
    }
    match p {
        "copilot" => {
            if let Some(v) = field(&sources, &["github_access_token", "githubAccessToken"])? {
                c["access_token"] = v;
            }
            c.as_object_mut().unwrap().remove("refresh_token");
            c["auth_mode"] = json!("github_root");
        }
        "grok" => {
            if !has(&c, "client_id") {
                c["client_id"] = json!("b1a00492-073a-47ea-816f-4c329264a828");
            }
            if !has(&c, "client_version") {
                c["client_version"] = json!("1.0.52");
            }
            c["token_url"] = json!("https://auth.x.ai/oauth2/token");
            c["issuer"] = json!("https://auth.x.ai");
        }
        "kiro" => {
            let idc_hint = sources.iter().any(|s| {
                s.get("clientIdHash").is_some()
                    || s.get("idc_region").is_some()
                    || s.get("idcRegion").is_some()
                    || [
                        "provider",
                        "loginProvider",
                        "login_provider",
                        "login_option",
                    ]
                    .iter()
                    .any(|k| {
                        s[*k].as_str().is_some_and(|v| {
                            matches!(
                                v.to_ascii_lowercase().as_str(),
                                "enterprise" | "builderid" | "internal" | "awsidc" | "external_idp"
                            )
                        })
                    })
            }) || has(&c, "client_secret");
            let method = c["auth_method"]
                .as_str()
                .unwrap_or(if idc_hint { "idc" } else { "social" })
                .to_ascii_lowercase();
            let method = match method.as_str() {
                "social" => "social",
                "idc" | "identitycenter" | "identity_center" => "idc",
                _ => return Err("KIRO_AUTH_METHOD".into()),
            };
            if method == "social" && idc_hint {
                return Err("KIRO_AUTH_METHOD_CONFLICT".into());
            }
            c["auth_method"] = json!(method);
            if method == "idc" && !has(&c, "idc_region") && has(&c, "region") {
                c["idc_region"] = c["region"].clone();
            }
            if method == "idc"
                && has(&c, "refresh_token")
                && (!has(&c, "client_id") || !has(&c, "client_secret") || !has(&c, "idc_region"))
            {
                return Err("KIRO_IDC_REGISTRATION_REQUIRED".into());
            }
        }
        "zcode" => {
            if let Some(upstream) = sources
                .iter()
                .filter_map(|s| s["provider"].as_str())
                .find(|v| matches!(*v, "zai" | "bigmodel"))
            {
                c["upstream_provider"] = json!(upstream);
            }
            c["access_token"] =
                field(&sources, &["zcode_jwt_token", "zcodeJwtToken", "jwt_token"])?
                    .ok_or("ZCODE_JWT_REQUIRED")?;
            c["zcode_jwt_token"] = c["access_token"].clone();
            c.as_object_mut().unwrap().remove("refresh_token");
            c["auth_mode"] = json!("access_token_only");
            if !has(&c, "app_version") {
                c["app_version"] = json!("3.10.2");
            }
        }
        p if p.starts_with("trae") => {
            c.as_object_mut().unwrap().remove("refresh_token");
            c.as_object_mut().unwrap().remove("client_secret");
            c["auth_mode"] = json!("access_token_only");
            c["product"] = json!(if p.contains("solo") { "solo" } else { "trae" });
            let route = c["routing_region"]
                .as_str()
                .or(c["login_region"].as_str())
                .or(c["store_region"].as_str())
                .map(|s| s.to_ascii_uppercase());
            if let Some(route) = route {
                let route = match route.as_str() {
                    "CN_ICUBE" => "CN-ICUBE",
                    r => r,
                };
                if !(if p.ends_with("-cn") {
                    matches!(route, "CN" | "CN-ICUBE")
                } else {
                    matches!(route, "NORMAL" | "SG" | "US" | "USTTP")
                }) {
                    return Err("TRAE_REGION_PRODUCT_MISMATCH".into());
                }
                c["routing_region"] = json!(route);
            }
            c["region"] = json!(if p.ends_with("-cn") {
                "cn"
            } else {
                "international"
            });
            if !has(&c, "client_id") {
                c["client_id"] = json!(if p.contains("solo") {
                    "en1oxy7wnw8j9n"
                } else {
                    "ono9krqynydwx5"
                });
            }
        }
        _ => {
            c["product"] = json!(if p == "workbuddy" { "workbuddy" } else { "ide" });
            c["region"] = json!(if p == "codebuddy-cn" {
                "cn"
            } else {
                "international"
            });
            if p != "workbuddy" {
                let (begin, end) = query_dates();
                if !has(&c, "package_end_time_begin") {
                    c["package_end_time_begin"] = json!(begin);
                }
                if !has(&c, "package_end_time_end") {
                    c["package_end_time_end"] = json!(end);
                }
            }
        }
    }
    c["provider"] = json!(p);
    if !has(&c, "access_token") && !(matches!(p, "grok" | "kiro") && has(&c, "refresh_token")) {
        return Err("PROVIDER_ACCESS_TOKEN_REQUIRED".into());
    }
    if c.to_string().len() > 4096 {
        return Err("CREDENTIAL_SCHEMA".into());
    }
    Ok(c)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn every_platform_dto_is_idempotent_and_resume_preserves_ownership() {
        for p in [
            "copilot",
            "kiro",
            "grok",
            "codebuddy",
            "codebuddy-cn",
            "workbuddy",
            "zcode",
            "trae",
            "trae-solo",
            "trae-cn",
            "trae-solo-cn",
        ] {
            let input = if p == "zcode" {
                json!({"zcode_jwt_token":"synthetic","refresh_owner":"device"})
            } else {
                json!({"accessToken":"synthetic","expiresAt":2000000000000i64,"refresh_owner":"device"})
            };
            let first = normalize(p, input).unwrap();
            let second = normalize(p, first.clone()).unwrap();
            assert_eq!(first, second, "{p}");
            assert_eq!(second["provider"], p);
            assert_eq!(second["refresh_owner"], "device");
        }
        assert!(normalize(
            "trae-cn",
            json!({"access_token":"synthetic","provider":"trae"})
        )
        .is_err());
        let enterprise = normalize(
            "codebuddy",
            json!({"access_token":"synthetic","uid":123,"enterpriseId":456}),
        )
        .unwrap();
        assert_eq!(enterprise["uid"], "123");
        assert_eq!(enterprise["enterprise_id"], "456");
        assert_eq!(
            normalize("codebuddy", enterprise.clone()).unwrap(),
            enterprise
        );
        assert!(normalize(
            "codebuddy-cn",
            json!({"access_token":"synthetic","platform":"codebuddy"})
        )
        .is_err());
        assert!(normalize(
            "kiro",
            json!({"refresh_token":"synthetic","clientIdHash":"cache-index"})
        )
        .is_err());
        let c=normalize("kiro",json!({"kiro_auth_token_raw":{"accessToken":"a","refreshToken":"r","authMethod":"IdC","region":"us-east-1","clientId":"registered","clientSecret":"s","profileArn":"arn:aws:codewhisperer:us-east-1:123:profile/p","clientSecretExpiresAt":2000000000000i64}})).unwrap();
        assert_eq!(c["idc_region"], "us-east-1");
        assert_eq!(c["registration_expires_at"], 2000000000);
        assert_eq!(normalize("kiro", c.clone()).unwrap(), c);
    }
    #[test]
    fn token_roles_are_distinct() {
        let c = normalize(
            "copilot",
            json!({"github_access_token":"root","access_token":"short"}),
        )
        .unwrap();
        assert_eq!(c["access_token"], "root");
        assert!(normalize("zcode", json!({"access_token":"upstream"})).is_err());
        let c = normalize(
            "zcode",
            json!({"zcode_jwt_token":"jwt","refresh_token":"rt"}),
        )
        .unwrap();
        assert_eq!(c["access_token"], "jwt");
        assert!(c.get("refresh_token").is_none());
    }
    #[test]
    fn bounded_context_without_unsupported_renewal() {
        let c=normalize("trae-solo-cn",json!({"Token":"at","RefreshToken":"rt","privateKeyPEM":"private","TokenExpireAt":2000000000000i64})).unwrap();
        assert_eq!(c["expires_at"], 2000000000);
        assert_eq!(c["product"], "solo");
        assert!(c.get("refresh_token").is_none());
        assert!(c.get("privateKeyPEM").is_none());
        assert!(normalize("grok", json!({"access_token":"a","accessToken":"b"})).is_err());
        assert!(normalize(
            "kiro",
            json!({"refresh_token":"r","auth_method":"idc","clientIdHash":"cache-only"})
        )
        .is_err());
    }
}
