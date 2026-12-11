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
// Mirror platforms.ts and the adapters. Never authorize a user-provided hostname.
fn kiro_region(region: &str) -> bool {
    matches!(region, "us-east-1" | "us-east-2" | "us-west-1" | "us-west-2"
        | "eu-central-1" | "eu-west-1" | "eu-west-2" | "eu-west-3" | "eu-north-1"
        | "ap-southeast-1" | "ap-southeast-2" | "ap-northeast-1" | "ap-northeast-2"
        | "ap-south-1" | "ca-central-1" | "sa-east-1")
}

/// Takes a normalized vault credential. Auth domains are fixed even during
/// a device-owned session, when desktop queries omit the refresh token.
pub fn device_hosts(provider: &str, c: &Value) -> Result<Vec<String>, String> {
    if c["provider"].as_str().is_some_and(|p| p != provider) {
        return Err("PROVIDER_MISMATCH".into());
    }
    let host = match provider {
        "copilot" => "api.github.com",
        "codebuddy" => "www.codebuddy.ai",
        "codebuddy-cn" => "www.codebuddy.cn",
        "workbuddy" => "copilot.tencent.com",
        "grok" => return Ok(vec!["cli-chat-proxy.grok.com".into(), "auth.x.ai".into()]),
        "zcode" => "zcode.z.ai",
        "kiro" => {
            let profile = c["profile_arn"].as_str().filter(|v| !v.is_empty()).ok_or("PROFILE_REQUIRED")?;
            let arn = profile.strip_prefix("arn:").and_then(|v| v.split(':').nth(2));
            let region = c["runtime_region"].as_str().or(arn).ok_or("REGION_MISMATCH")?;
            if arn.is_some_and(|v| v != region) {
                return Err("REGION_MISMATCH".into());
            }
            let mut hosts = Vec::new();
            if kiro_region(region) {
                hosts.push(format!("management.{region}.kiro.dev"));
            }
            match region {
                "us-east-1" | "eu-central-1" => hosts.push(format!("q.{region}.amazonaws.com")),
                "us-gov-east-1" | "us-gov-west-1" => hosts.push(format!("q-fips.{region}.amazonaws.com")),
                "us-iso-east-1" => hosts.push("q.us-iso-east-1.c2s.ic.gov".into()),
                "us-isob-east-1" => hosts.push("q.us-isob-east-1.sc2s.sgov.gov".into()),
                "us-isof-south-1" | "us-isof-east-1" => hosts.push(format!("q.{region}.csp.hci.ic.gov")),
                _ if hosts.is_empty() => return Err("REGION_MISMATCH".into()),
                _ => (),
            }
            match c["auth_method"].as_str() {
                Some("social") => hosts.push("prod.us-east-1.auth.desktop.kiro.dev".into()),
                Some("idc") => match c["idc_region"].as_str() {
                    Some(r) if kiro_region(r) => hosts.push(format!("oidc.{r}.amazonaws.com")),
                    _ if has(c, "refresh_token") => return Err("AUTH_BINDING_REQUIRED".into()),
                    _ => (),
                },
                _ => return Err("AUTH_METHOD_MISMATCH".into()),
            }
            return Ok(hosts);
        }
        "trae" | "trae-solo" | "trae-cn" | "trae-solo-cn" => {
            match (provider.ends_with("-cn"), c["routing_region"].as_str()) {
                (true, Some("CN")) => "api.trae.cn",
                (true, Some("CN-ICUBE")) => "api.trae.com.cn",
                (false, Some("NORMAL")) => "grow-normal.trae.ai",
                (false, Some("US" | "SG")) => "growsg-normal.trae.ai",
                (false, Some("USTTP")) => "grow-normal.traeapi.us",
                _ => return Err("REGION_MISMATCH".into()),
            }
        }
        _ => return Err("PROVIDER_MISMATCH".into()),
    };
    Ok(vec![host.into()])
}

/// Live runs obtain routing from the protected credential, never from a
/// stale editor draft or a caller-supplied list. Imports must prove that the
/// shipped adapter can read quota before committing a replacement.
pub fn bind_query(
    provider: &str,
    credentials: &Value,
    query: &mut crate::engine::Query,
    importing: bool,
) -> Result<(), String> {
    if !supported(provider) {
        return Ok(());
    }
    query.hosts = device_hosts(provider, credentials)?;
    if importing {
        query.script = match provider {
            "copilot" => include_str!("../../providers/copilot.lua"),
            "kiro" => include_str!("../../providers/kiro.lua"),
            "grok" => include_str!("../../providers/grok.lua"),
            "codebuddy" | "codebuddy-cn" | "workbuddy" => include_str!("../../providers/codebuddy.lua"),
            "zcode" => include_str!("../../providers/zcode.lua"),
            "trae" | "trae-solo" | "trae-cn" | "trae-solo-cn" => include_str!("../../providers/trae.lua"),
            _ => return Err("PROVIDER_MISMATCH".into()),
        }.to_owned();
    }
    Ok(())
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
        "auth_token",
        "trae_auth_raw",
    ] {
        if let Some(v) = input.get(key).filter(|v| v.is_object()) {
            sources.push(v);
        }
    }
    if p == "kiro" {
        let registration: Vec<_> = sources.iter().copied().flat_map(|source| {
            ["clientRegistration", "client_registration", "registration"].into_iter()
                .filter_map(move |k| source.get(k).filter(|v| v.is_object()))
        }).collect();
        sources.extend(registration);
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
        ("expires_at", &["expires_at", "expiresAt", "TokenExpireAt", "token_expire_at"]),
        (
            "client_id",
            &["client_id", "clientId", "clientID", "ClientID", "auth_client_id", "authClientId", "oidc_client_id"],
        ),
        ("client_secret", &["client_secret", "clientSecret"]),
        ("profile_arn", &["profile_arn", "profileArn"]),
        ("auth_method", &["auth_method", "authMethod"]),
        ("region", &["region"]),
        ("idc_region", &["idc_region", "idcRegion", "auth_region", "authRegion"]),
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
                "clientSecretExpiresAt", "client_secret_expires_at",
                "clientRegistrationExpiresAt", "client_registration_expires_at",
            ],
        ),
        ("utc_offset_minutes", &["utc_offset_minutes", "utcOffsetMinutes"]),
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
        ("client_language", &["client_language", "clientLanguage"]),
        ("client_timezone", &["client_timezone", "clientTimezone"]),
        ("os_category", &["os_category", "osCategory"]),
        ("os_version", &["os_version", "osVersion"]),
        ("device_mid", &["device_mid", "deviceMid"]),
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
    for key in ["access_token", "refresh_token", "client_id", "client_secret", "profile_arn", "auth_method", "runtime_region", "idc_region", "domain"] {
        if c.get(key).is_some() && !has(&c, key) {
            return Err("PROVIDER_AUTH_FIELD_TYPE".into());
        }
    }
    for key in ["expires_at", "registration_expires_at"] {
        if let Some(n) = c[key]
            .as_i64()
            .or_else(|| c[key].as_str().and_then(|s| s.parse().ok()))
        {
            if n < 0 {
                return Err("PROVIDER_AUTH_FIELD_TYPE".into());
            }
            c[key] = json!(if n > 100_000_000_000 { n / 1000 } else { n });
        } else if c.get(key).is_some() {
            return Err("PROVIDER_AUTH_FIELD_TYPE".into());
        }
    }
    match p {
        "copilot" => {
            if let Some(v) = field(&sources, &["github_access_token", "githubAccessToken"])? {
                if has(&c, "access_token") && c["access_token"] != v {
                    c.as_object_mut().unwrap().remove("expires_at");
                }
                c["access_token"] = v;
            }
            c.as_object_mut().unwrap().remove("refresh_token");
            c["auth_mode"] = json!("github_root");
        }
        "grok" => {
            let endpoint = field(&sources, &["token_url", "token_endpoint", "tokenEndpoint"])?;
            let issuer = field(&sources, &["issuer", "oidc_issuer"])?;
            if endpoint.as_ref().is_some_and(|v| v != "https://auth.x.ai/oauth2/token")
                || issuer.as_ref().is_some_and(|v| v != "https://auth.x.ai")
            {
                return Err("AUTH_BINDING_REQUIRED".into());
            }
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
                    || s.get("client_id_hash").is_some()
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
                "idc" | "identitycenter" | "identity_center" | "enterprise" | "builderid" => "idc",
                _ => return Err("KIRO_AUTH_METHOD".into()),
            };
            if method == "social" && idc_hint {
                return Err("KIRO_AUTH_METHOD_CONFLICT".into());
            }
            c["auth_method"] = json!(method);
            if method == "social" {
                c.as_object_mut().unwrap().remove("idc_region");
            }
            if method == "idc" && !has(&c, "idc_region") && has(&c, "region") {
                c["idc_region"] = c["region"].clone();
            }
            if method == "idc"
                && has(&c, "refresh_token")
                && (!has(&c, "client_id") || !has(&c, "client_secret") || !kiro_region(c["idc_region"].as_str().unwrap_or_default()))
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
            if let Some(jwt) = field(&sources, &["zcode_jwt_token", "zcodeJwtToken", "jwt_token"])? {
                if has(&c, "access_token") && c["access_token"] != jwt {
                    c.as_object_mut().unwrap().remove("expires_at");
                }
                c["access_token"] = jwt;
            } else if c["auth_method"] != "zcode-jwt" || input["provider"] != "zcode" {
                return Err("ZCODE_JWT_REQUIRED".into());
            }
            c["auth_method"] = json!("zcode-jwt");
            c.as_object_mut().unwrap().remove("refresh_token");
            c["auth_mode"] = json!("access_token_only");
            for source in &sources {
                if let Some(platform) = source["platform"].as_str().filter(|v| !supported(v)) {
                    c["platform"] = json!(platform);
                }
            }
            if !has(&c, "app_version") {
                c["app_version"] = json!("3.10.2");
            }
        }
        p if p.starts_with("trae") => {
            c.as_object_mut().unwrap().remove("refresh_token");
            c.as_object_mut().unwrap().remove("client_secret");
            c["auth_mode"] = json!("access_token_only");
            c["product"] = json!(if p.contains("solo") { "solo" } else { "trae" });
            let other_client = if p.contains("solo") { "ono9krqynydwx5" } else { "en1oxy7wnw8j9n" };
            if c["client_id"] == other_client || sources.iter().any(|s| s["product"].is_string() && s["product"] != c["product"]) {
                return Err("TRAE_REGION_PRODUCT_MISMATCH".into());
            }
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
            if c.get("utc_offset_minutes").is_some() && !c["utc_offset_minutes"].as_i64().is_some_and(|v| (-720..=840).contains(&v)) {
                return Err("PROVIDER_AUTH_FIELD_TYPE".into());
            }
        }
    }
    if p != "kiro" || !has(&c, "refresh_token") {
        c.as_object_mut().unwrap().remove("client_secret");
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
