use crate::engine::{execute, Query, Replay};
use serde_json::{json, Value};
fn fixture(method: &str, url: &str, status: u16, body: Value) -> Replay {
    Replay {
        method: method.into(),
        url: url.into(),
        status,
        body,
    }
}
fn query(script: &str, credentials: Value, replay: Vec<Replay>) -> (Value, Value) {
    execute(Query {
        script: script.into(),
        credentials,
        hosts: vec![
            "api.deepseek.com",
            "api.openai.com",
            "api.kimi.com",
            "api.moonshot.cn",
            "chatgpt.com",
            "auth.openai.com",
            "api.anthropic.com",
            "platform.claude.com",
            "cloudcode-pa.googleapis.com",
            "daily-cloudcode-pa.googleapis.com",
            "oauth2.googleapis.com",
        ]
        .into_iter()
        .map(String::from)
        .collect(),
        now: Some(1790985600),
        replay: Some(replay),
    })
    .unwrap()
}
const DEEPSEEK: &str = include_str!("../../providers/deepseek.lua");
const KIMI_CODE: &str = include_str!("../../providers/kimi-code.lua");
const KIMI_API: &str = include_str!("../../providers/kimi-api.lua");
const OPENAI_USAGE: &str = include_str!("../../../shared/runtime/openai-usage.lua");

#[test]
fn openai_organization_usage_pages_currencies_and_missing_data() {
    let costs = "https://api.openai.com/v1/organization/costs?start_time=1790812800&end_time=1791072000&bucket_width=1d&limit=31";
    let completions = "https://api.openai.com/v1/organization/usage/completions?start_time=1790812800&end_time=1791072000&bucket_width=1d&limit=31";
    let page = |results: Value, more: bool, next: Value| json!({"data":[{"start_time":1790812800,"end_time":1790899200,"results":results}],"has_more":more,"next_page":next});
    let first = page(json!([{"amount":{"value":1.25,"currency":"usd"}}]), true, json!("next/+"));
    let mut last = page(json!([{"amount":{"value":2.0,"currency":"usd"}},{"amount":{"value":3.0,"currency":"eur"}}]), false, Value::Null);
    last["data"][0]["start_time"] = json!(1790899200);
    last["data"][0]["end_time"] = json!(1790985600);
    let usage = page(json!([{"input_tokens":10,"output_tokens":4,"num_model_requests":2}]), false, Value::Null);
    let replay = vec![fixture("GET",costs,200,first.clone()), fixture("GET",&format!("{costs}&page=next%2F%2B"),200,last), fixture("GET",completions,200,usage.clone())];
    let report = query(OPENAI_USAGE,json!({"api_key":"fixture"}),replay).0;
    assert_eq!(report["ok"],true,"{report}");
    assert_eq!(metric(&report,"cost.USD")["value"],3.25);
    assert_eq!(metric(&report,"cost.EUR")["value"],3.0);
    assert_eq!(metric(&report,"completions.input")["value"],10);
    let report = query(OPENAI_USAGE,json!({"api_key":"fixture"}),vec![fixture("GET",costs,200,first),fixture("GET",&format!("{costs}&page=next%2F%2B"),500,json!({}))]).0;
    assert_ne!(report["ok"],true,"{report}");
    let invalid = page(json!([{"amount":{"value":1}}]),false,Value::Null);
    let report = query(OPENAI_USAGE,json!({"api_key":"fixture"}),vec![fixture("GET",costs,200,invalid)]).0;
    assert_ne!(report["ok"],true,"{report}");
    let empty = json!({"data":[],"has_more":false,"next_page":null});
    let report = query(OPENAI_USAGE,json!({"api_key":"fixture"}),vec![fixture("GET",costs,200,empty.clone()),fixture("GET",completions,200,empty)]).0;
    assert_eq!(report["ok"],true,"{report}");
    assert_eq!(metric(&report,"cost.none")["value"],"无已报告费用");
    assert_eq!(metric(&report,"completions.requests")["value"],0);
    let report = query(OPENAI_USAGE,json!({"api_key":"fixture"}),vec![fixture("GET",costs,401,json!({}))]).0;
    assert_eq!(report["error"],"AUTH_REQUIRED","{report}");
    assert!(crate::accounts::valid_provider("openai-usage"));
    assert!(crate::accounts::device_provider("openai-usage"));
    assert!(crate::vault::validate_import("openai-usage",&json!({"api_key":"fixture"})).is_ok());
}

#[test]
fn openai_organization_admin_key_query_cannot_redirect_or_replace_script() {
    let mut q = Query { script:"return function(ctx) return {} end".into(), credentials:json!({}), hosts:vec!["attacker.invalid".into()], now:None, replay:None };
    crate::engine::restrict_provider_query("openai-usage", &mut q);
    assert_eq!(q.hosts, vec!["api.openai.com"]);
    assert_eq!(q.script, OPENAI_USAGE);
}

#[test]
fn kimi_code_reports_real_counters_and_preserves_unlabelled_summary() {
    let r = query(KIMI_CODE, json!({"api_key":"fixture"}), vec![fixture("GET", "https://api.kimi.com/coding/v1/usages", 200,
        json!({"usage":{"limit":"100","used":"29","remaining":"71","resetTime":"2026-12-09T00:00:00Z"},
            "limits":[{"window":{"duration":300,"timeUnit":"TIME_UNIT_MINUTE"},"detail":{"limit":"100","used":"88","remaining":"12"}}],
            "user":{"membership":{"level":"LEVEL_BASIC"}}}))]).0;
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(metric(&r,"usage")["remaining_percent"].as_f64(), Some(71.0));
    assert_eq!(metric(&r,"window.18000")["remaining_percent"].as_f64(), Some(12.0));
    assert_eq!(metric(&r,"window.18000")["period_seconds"].as_f64(), Some(18000.0));
    assert_eq!(r["data"]["subscription"]["plan"], "LEVEL_BASIC");
}

#[test]
fn kimi_code_refuses_missing_or_contradictory_counters() {
    for body in [json!({"usage":{"limit":"100"}}), json!({"usage":{"limit":"100","used":"20","remaining":"90"}})] {
        let r=query(KIMI_CODE,json!({"api_key":"fixture"}),vec![fixture("GET","https://api.kimi.com/coding/v1/usages",200,body)]).0;
        assert_ne!(r["ok"],true,"{r}");
    }
}

#[test]
fn kimi_api_preserves_cash_debt_and_official_available_balance() {
    let r=query(KIMI_API,json!({"api_key":"fixture"}),vec![fixture("GET","https://api.moonshot.cn/v1/users/me/balance",200,
        json!({"code":0,"status":true,"data":{"available_balance":20,"voucher_balance":20,"cash_balance":-3}}))]).0;
    assert_eq!(r["ok"],true,"{r}");
    assert_eq!(metric(&r,"balance.CNY.total_balance")["value"].as_f64(),Some(20.0));
    assert_eq!(metric(&r,"balance.CNY.topped_up_balance")["value"].as_f64(),Some(-3.0));
}

#[test]
fn kimi_accounts_require_api_keys() {
    for provider in ["kimi-code", "kimi-api"] {
        assert!(crate::accounts::device_provider(provider));
        assert!(crate::vault::validate_import(provider, &json!({"api_key":"fixture"})).is_ok());
        assert!(crate::vault::validate_import(provider, &json!({"access_token":"fixture"})).is_err());
    }
}
const NEWAPI: &str = include_str!("../../providers/newapi.lua");
const SUB2API: &str = include_str!("../../providers/sub2api.lua");
fn newapi_replay(display: Value) -> Vec<Replay> {
    vec![fixture("GET","https://api.deepseek.com/v1/dashboard/billing/subscription",200,json!({"hard_limit_usd":90})),
         fixture("GET","https://api.deepseek.com/v1/dashboard/billing/usage",200,json!({"total_usage":2000})),
         fixture("GET","https://api.deepseek.com/api/usage/token/",200,display)]
}
#[test]
fn newapi_display_currency_overrides_raw_quota_and_unlimited_key() {
    let r=query(NEWAPI,json!({"api_key":"fixture","base_url":"https://api.deepseek.com/v1/"}),newapi_replay(json!({"data":{"unlimited_quota":true,"total_available":700000000,"display":{"total":180,"used":40,"remaining":140,"unit":" CNY "}}}))).0;
    assert_eq!(r["ok"],true,"{r}");
    let m=metric(&r,"balance.CNY.total_balance");
    assert_eq!(m["value"],140);assert_eq!(m["unit"],"CNY");assert!(m.get("remaining_percent").is_none());
}
#[test]
fn newapi_legacy_billing_uses_hundredths_without_raw_quota_multiplier() {
    let r=query(NEWAPI,json!({"api_key":"fixture","base_url":"https://api.deepseek.com/v1"}),newapi_replay(json!({"data":{"total_available":700000000}}))).0;
    assert_eq!(r["ok"],true,"{r}");
    assert_eq!(metric(&r,"balance.amount.total_balance")["value"],70);
    assert_eq!(metric(&r,"balance.amount.used")["value"],20);
    assert_eq!(metric(&r,"balance.amount.total_balance")["unit"],"");
}
#[test]
fn newapi_partial_display_keeps_zero_without_billing_currency_mix() {
    let r=query(NEWAPI,json!({"api_key":"fixture","base_url":"https://api.deepseek.com/v1"}),newapi_replay(json!({"data":{"display":{"remaining":0,"unit":"USD"}}}))).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"balance.USD.total_balance")["value"],0);
    assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),1);
}
#[test]
fn sub2api_fallback_keeps_finite_wallet_for_unlimited_key() {
    let r=query(SUB2API,json!({"api_key":"fixture","base_url":"https://api.deepseek.com"}),vec![fixture("GET","https://api.deepseek.com/usage",404,json!({})),fixture("GET","https://api.deepseek.com/v1/usage",200,json!({"balance":12.5,"unit":"CNY","quota":{"unlimited":true,"limit":999999999}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"balance.CNY.total_balance")["value"],12.5);
    assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),1);
}
#[test]
fn codex_at_only_near_expiry_is_used_and_device_owner_is_never_refreshed() {
    let r=query(CODEX,json!({"access_token":"fixture","expires_at":1790985630}),vec![codex_usage(0)]).0;
    assert_eq!(r["ok"],true,"{r}");
    let r=query(CODEX,json!({"access_token":"fixture","refresh_token":"fixture","client_id":"fixture","expires_at":1790985600,"refresh_owner":"device"}),vec![]).0;
    assert_eq!(r["error"],"AUTH_REFRESH_DEVICE_REQUIRED","{r}");
}
#[test]
fn codex_actual_month_seconds_are_preserved() {
    let r=query(CODEX,json!({"access_token":"fixture"}),vec![fixture("GET","https://chatgpt.com/backend-api/wham/usage",200,json!({"rate_limit":{"primary_window":{"used_percent":20,"limit_window_seconds":2592000,"reset_at":1800000000}}}))]).0;
    assert_eq!(r["ok"],true,"{r}");let m=metric(&r,"general.primary_window");assert_eq!(m["window"],"2592000s");assert_eq!(m["period_seconds"],2592000);assert_eq!(m["reset_at"],1800000000);
}
#[test]
fn codex_rt_only_exchanges_before_usage_without_leaking_into_metrics() {
    let (r,c)=query(CODEX,json!({"refresh_token":"fixture","client_id":"fixture"}),vec![fixture("POST","https://auth.openai.com/oauth/token",200,json!({"access_token":"new-fixture","expires_in":3600})),codex_usage(0)]);
    assert_eq!(r["ok"],true,"{r}");assert_eq!(c["access_token"],"new-fixture");
    assert!(!r["data"].to_string().contains("fixture"));
}
#[test]
fn antigravity_monthly_bucket_preserves_explicit_period_without_plan_inference() {
    let r=query(ANTI,json!({"access_token":"fixture"}),anti_replays("https://daily-cloudcode-pa.googleapis.com",json!({"currentTier":{"id":"free-tier"}}),200,json!({"groups":[{"buckets":[{"bucketId":"3p-monthly","remainingFraction":0.6,"periodSeconds":2592000,"resetTime":"2026-11-01T00:00:00Z"}]}]}))).0;
    assert_eq!(r["ok"],true,"{r}");let m=metric(&r,"quota.3p-monthly");assert_eq!(m["period_seconds"],2592000);assert_eq!(m["window"],"month");
}
const CODEX: &str = include_str!("../../providers/codex.lua");
const CODEX_DETAILS: &str = "https://chatgpt.com/backend-api/wham/rate-limit-reset-credits";
fn codex_usage(count: i64) -> Replay {
    fixture("GET", "https://chatgpt.com/backend-api/wham/usage", 200,
        json!({"rate_limit":{"primary_window":{"used_percent":8,"limit_window_seconds":604800}},"rate_limit_reset_credits":{"available_count":count}}))
}
fn codex_expiry_report(body: Value) -> Value {
    query(CODEX, json!({"access_token":"fixture"}), vec![codex_usage(2), fixture("GET", CODEX_DETAILS, 200, body)]).0
}
fn has_codex_expiry(r: &Value) -> bool {
    r["data"]["metrics"].as_array().unwrap().iter().any(|m| m["tag"] == "reset_credits.next_expires_at")
}
#[test]
fn codex_source_fits_device_with_lf_and_crlf() {
    let lf = CODEX.replace("\r\n", "\n");
    assert!(lf.len() <= 8192, "LF source: {} bytes", lf.len());
    let crlf = lf.replace('\n', "\r\n");
    assert!(crlf.len() <= 8192, "CRLF source: {} bytes", crlf.len());
}
#[test]
fn codex_expiry_supports_aliases_and_nested_credit_arrays() {
    for alias in ["expires_at", "expire_at", "expiresAt"] {
        for nested in [false, true] {
            let mut row = json!({});
            row[alias] = json!(1790989200);
            let body = if nested { json!({"data":{"credits":[row]}}) } else { json!({"credits":[row]}) };
            let r = codex_expiry_report(body);
            assert_eq!(r["ok"], true, "{r}");
            assert_eq!(metric(&r, "reset_credits.next_expires_at")["value"].as_f64(), Some(1790989200.));
        }
    }
}
#[test]
fn codex_expiry_selects_earliest_usable_future_credit() {
    let r = codex_expiry_report(json!({"credits":[
        {"expires_at":1790992800}, {"expires_at":1790985700,"used":true},
        {"expires_at":1790985701,"redeemed":true}, {"expires_at":1790985702,"consumed":true},
        {"expires_at":1790985703,"expired":true}, {"expires_at":1790985704,"status":" Used "},
        {"expires_at":1790985705,"state":"consumed"}, {"expires_at":1790985706,"used_at":1790985600},
        {"expires_at":1790985707,"redeemed_at":1790985500}, {"expires_at":1790985708,"consumed_at":1790985500},
        {"expires_at":1790985709,"redeemedAt":1790985500}, {"expires_at":1790985600},
        {"expires_at":1790985500}, {"expires_at":"2026-02-30T01:00:00Z"},
        {"expires_at":1790989200,"status":"AVAILABLE"}
    ]}));
    assert_eq!(r["data"]["status"], "ok", "{r}");
    assert_eq!(metric(&r, "reset_credits.next_expires_at")["value"].as_f64(), Some(1790989200.));
}
#[test]
fn codex_expiry_parses_seconds_milliseconds_strings_and_offsets() {
    for expiry in [json!(1790989200), json!(1790989200000i64), json!("1790989200"),
        json!("1790989200000"), json!(" 1790989200 "), json!("2026-10-03T01:00:00Z"),
        json!("2026-10-03T09:00:00+08:00"), json!("2026-10-02T20:00:00-05:00"),
        json!("2026-10-03t01:00:00.999z"), json!("2026-10-03T06:45:00+05:45")] {
        let r = codex_expiry_report(json!({"credits":[{"expires_at":expiry}]}));
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(metric(&r, "reset_credits.next_expires_at")["value"].as_f64(), Some(1790989200.), "{r}");
    }
}
#[test]
fn codex_zero_credits_skips_details_request() {
    let r = query(CODEX, json!({"access_token":"fixture"}), vec![codex_usage(0)]).0;
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["trace"].as_array().unwrap().len(), 1);
    assert_eq!(metric(&r, "reset_credits.available_count")["value"].as_f64(), Some(0.));
    assert!(!has_codex_expiry(&r));
}
#[test]
fn codex_optional_http_failures_preserve_quota_and_count() {
    for (status, error) in [(401,"HTTP_UNAUTHORIZED"),(403,"HTTP_FORBIDDEN"),
        (429,"HTTP_RATE_LIMITED"),(500,"HTTP_SERVER_ERROR"),(400,"HTTP_CLIENT_ERROR"),(302,"HTTP_STATUS")] {
        let r = query(CODEX, json!({"access_token":"fixture"}), vec![codex_usage(2), fixture("GET", CODEX_DETAILS, status, json!({}))]).0;
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["data"]["status"], format!("RESET_CREDITS_{error}"), "{r}");
        assert_eq!(metric(&r, "general.primary_window")["value"].as_f64(), Some(92.));
        assert_eq!(metric(&r, "reset_credits.available_count")["value"].as_f64(), Some(2.));
        assert!(!has_codex_expiry(&r));
    }
}
#[test]
fn codex_details_unauthorized_renews_once_and_commits_rotation_even_if_retry_fails() {
    for retry_status in [200, 401] {
        let body = if retry_status == 200 { json!({"credits":[{"expires_at":1790989200}]}) } else { json!({}) };
        let (r,c) = query(CODEX, json!({"access_token":"fixture","refresh_token":"old","client_id":"client"}), vec![
            codex_usage(2), fixture("GET", CODEX_DETAILS, 401, json!({})),
            fixture("POST", "https://auth.openai.com/oauth/token", 200, json!({"access_token":"new","refresh_token":"rotated","expires_in":3600})),
            fixture("GET", CODEX_DETAILS, retry_status, body)
        ]);
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["trace"].as_array().unwrap().len(), 4);
        assert_eq!(c["access_token"], "new");
        assert_eq!(c["refresh_token"], "rotated");
        assert_eq!(metric(&r, "general.primary_window")["value"].as_f64(), Some(92.));
        assert_eq!(metric(&r, "reset_credits.available_count")["value"].as_f64(), Some(2.));
        assert_eq!(has_codex_expiry(&r), retry_status == 200);
        assert_eq!(r["data"]["status"], if retry_status == 200 {"ok"} else {"RESET_CREDITS_HTTP_UNAUTHORIZED"});
    }
}
#[test]
fn codex_missing_or_invalid_expiry_does_not_invent_timestamp() {
    for body in [json!({"credits":[]}), json!({"credits":[{}]}),
        json!({"credits":[{"expires_at":1790989200,"used":true}]}),
        json!({"credits":[{"expires_at":"invalid"},{"expires_at":"2026-02-30T00:00:00Z"},{"expires_at":-1},{"expires_at":1790989200.5}]})] {
        let r = codex_expiry_report(body);
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["data"]["status"], "ok");
        assert_eq!(metric(&r, "reset_credits.available_count")["value"].as_f64(), Some(2.));
        assert!(!has_codex_expiry(&r), "{r}");
    }
}
#[test]
fn codex_details_replay_mismatch_is_not_swallowed() {
    let r = query(CODEX, json!({"access_token":"fixture"}), vec![codex_usage(2),
        fixture("GET", "https://chatgpt.com/wrong-details-url", 200, json!({"credits":[]}))]).0;
    assert_eq!(r["error"], "REPLAY_MISMATCH", "{r}");
    assert!(r.get("data").is_none());
}
const CLAUDE: &str = include_str!("../../providers/claude.lua");
const ANTI: &str = include_str!("../../providers/antigravity.lua");
#[test]
fn oauth_refresh_requires_explicit_grant_rejection_to_block_queries() {
    for (script, url) in [
        (CODEX, "https://auth.openai.com/oauth/token"),
        (ANTI, "https://oauth2.googleapis.com/token"),
    ] {
        for (status, body, error) in [
            (400, json!({"error":"invalid_grant"}), "AUTH_REQUIRED"),
            (401, json!({"error":{"code":"refresh_token_reused"}}), "AUTH_REQUIRED"),
            (401, Value::Null, "HTTP_STATUS"),
            (429, json!({"error":"invalid_grant"}), "RATE_LIMIT"),
            (503, json!({"error":"invalid_grant"}), "HTTP_STATUS"),
            (200, json!({"access_token":""}), "RESPONSE_SCHEMA"),
        ] {
            let (report, credentials) = query(
                script,
                json!({"refresh_token":"prior","client_id":"client"}),
                vec![fixture("POST", url, status, body)],
            );
            assert_eq!(report["error"], error, "{report}");
            assert_eq!(credentials["refresh_token"], "prior");
        }
    }
}

fn anti_replays(base: &str, discovered: Value, summary_status: u16, summary: Value) -> Vec<Replay> {
    [ ("loadCodeAssist",200,discovered), ("fetchAvailableModels",200,json!({"models":{"m":{"quotaInfo":{"remainingFraction":0.4}}}})), ("retrieveUserQuotaSummary",summary_status,summary)]
        .into_iter().map(|(method,status,body)|fixture("POST",&format!("{base}/v1internal:{method}"),status,body)).collect()
}
#[test]
fn antigravity_can_query_with_a_device_owned_access_token_when_route_changes() {
    let credentials = json!({"access_token":"fixture","refresh_owner":"device"});
    let (report, next) = query(
        ANTI,
        credentials.clone(),
        anti_replays(
            "https://daily-cloudcode-pa.googleapis.com",
            json!({"cloudaicompanionProject":"discovered","currentTier":{"usesGcpTos":true}}),
            200,
            json!({"groups":[]}),
        ),
    );
    assert_eq!(report["ok"], true, "{report}");
    assert_eq!(metric(&report, "model.m")["value"].as_f64(), Some(40.));
    assert_eq!(next, credentials);
}
#[test]
fn antigravity_streams_large_model_metadata_with_a_bounded_download() {
    for (metadata_bytes, expected_ok) in [(400 * 1024, true), (1024 * 1024, false)] {
        let mut replay = anti_replays(
            "https://daily-cloudcode-pa.googleapis.com",
            json!({}),
            200,
            json!({"groups":[{"buckets":[{"bucketId":"gemini-weekly","remainingFraction":0.75}]}]}),
        );
        replay[1].body = json!({"models":{"m":{
            "displayName":"Fixture model",
            "quotaInfo":{"remainingFraction":0.4},
            "modelExperiments":"x".repeat(metadata_bytes),
        }}});
        let (result, _) = query(ANTI, json!({"access_token":"fixture"}), replay);
        assert_eq!(result["ok"], expected_ok, "{result}");
        let models = &result["diagnostics"][1];
        assert_eq!(models["operation"], "fetchAvailableModels");
        assert_eq!(models["selection"], true);
        assert!(models["response_bytes"].as_u64().unwrap() >= metadata_bytes as u64);
        assert!(models["filtered_bytes"].as_u64().unwrap() < 1024);
        if expected_ok {
            assert_eq!(metric(&result, "model.m")["label"], "Fixture model");
            assert_eq!(metric(&result, "model.m")["remaining_percent"], 40.0);
            assert_eq!(metric(&result, "quota.gemini-weekly")["remaining_percent"], 75.0);
        } else {
            assert_eq!(result["error"], "HTTP_SELECT_DOWNLOAD_LIMIT");
            assert_eq!(models["error"], "HTTP_SELECT_DOWNLOAD_LIMIT");
            assert!(result.get("data").is_none());
        }
    }
}
fn instrument_anti(check: &str) -> String {
    // Instrument the provider's common call site so required and optional requests are checked.
    let source=ANTI.lines().map(str::trim).filter(|line|!line.starts_with("--")).collect::<Vec<_>>().join("\n");
    let hook = "local function call(opt,...)return (opt and ctx.optional_request or ctx.request)(...)end";
    assert!(source.contains(hook), "Antigravity request hook changed");
    let instrumented = format!("local i=0\nlocal function call(opt,m,u,h,b,o)local c=ctx;i=i+1 {check} return (opt and c.optional_request or c.request)(m,u,h,b,o)end");
    let script = source.replacen(hook, &instrumented, 1);
    assert!(script.len()<=8192,"Instrumented adapter exceeds Lua source limit: {}",script.len());script
}
#[test]
fn antigravity_desktop_request_metadata_and_headers() {
    let base="https://cloudcode-pa.googleapis.com";
    let credentials=json!({"access_token":"fixture","project_id":" p ","is_gcp_tos":true});
    let checks=[
        r#"if m~="POST" or h["Accept-Encoding"]~="identity" or h["Content-Type"]~="application/json" or h.Authorization~="Bearer fixture" then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i==1 and h["x-goog-api-client"]~="gl-node/22.21.1" then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i==1 and h["User-Agent"]~="antigravity/hub/2.25.0 (aidev_client; os_type=windows; arch=amd64) google-api-nodejs-client/10.3.0" then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i>1 and (h["x-goog-api-client"]~=nil or h["User-Agent"]~="antigravity/hub/2.25.0 (aidev_client; os_type=windows; arch=amd64)") then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i==1 and (b.mode~="FULL_ELIGIBILITY_CHECK" or b.cloudaicompanionProject~="p") then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i==1 then for k,v in pairs({ideName="antigravity",ideType="ANTIGRAVITY",ideVersion="2.25.0"}) do if b.metadata[k]~=v then c.fail("RESPONSE_SCHEMA") end end end"#,
        r#"if i==1 then for k,v in pairs({platform="WINDOWS_AMD64",updateChannel="stable",pluginType="GEMINI"}) do if b.metadata[k]~=v then c.fail("RESPONSE_SCHEMA") end end end"#,
        r#"if i==1 and (b.metadata.pluginVersion~="0.8.3" or b.metadata.duetProject~="p") then c.fail("RESPONSE_SCHEMA") end"#,
        r#"if i>1 and b.project~="found" then c.fail("RESPONSE_SCHEMA") end"#
    ];
    for check in checks {
        let (r,c)=query(&instrument_anti(check),credentials.clone(),anti_replays(base,json!({"cloudaicompanionProject":{"id":" found "},"currentTier":{"usesGcpTos":false}}),200,json!({"groups":[]})));
        assert_eq!(r["ok"],true,"{r}");assert_eq!(r["trace"].as_array().unwrap().len(),3);assert_eq!(c["project_id"],"found");assert_eq!(c["is_gcp_tos"],false);
    }
}
#[test]
fn antigravity_route_requires_boolean_tos_and_valid_project() {
    for (project,tos,production) in [ (json!("p"),json!(true),true),(json!(" p "),json!(true),true),(json!("p"),json!(false),false),(json!("p"),json!("true"),false),(json!(""),json!(true),false),(json!(" \t\n"),json!(true),false),(json!("aicode-consumers"),json!(true),false),(Value::Null,json!(true),false)] {
        let base=if production {"https://cloudcode-pa.googleapis.com"} else {"https://daily-cloudcode-pa.googleapis.com"};
        let (r,c)=query(ANTI,json!({"access_token":"fixture","project_id":project,"is_gcp_tos":tos}),anti_replays(base,json!({"cloudaicompanionProject":"new","allowedTiers":[{"isDefault":true,"usesGcpTos":true}]}),200,json!({"groups":[]})));
        assert_eq!(r["ok"],true,"{r}");assert_eq!(c["project_id"],"new");assert_eq!(c["is_gcp_tos"],true);
    }
}
#[test]
fn antigravity_retains_five_summary_buckets_and_actual_plan() {
    let buckets=[("3p-5h",0.15,"5H"),("3p-weekly",0.25,"week"),("gemini-5h",0.5,"5H"),("gemini-weekly",1.,"week"),("argon-weekly",0.9989828,"week")];
    let summary=json!({"groups":[{"buckets":buckets.iter().map(|(id,fraction,_)|json!({"bucketId":id,"remainingFraction":fraction,"resetTime":"2026-10-14T00:00:00Z"})).collect::<Vec<_>>() }]});
    let r=query(ANTI,json!({"access_token":"fixture"}),anti_replays("https://daily-cloudcode-pa.googleapis.com",json!({"paidTier":{"id":"g1-ultra","availableCredits":[{"creditType":"CREDIT_TYPE_AI","creditAmount":"120"}]}}),200,summary)).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"ok");assert_eq!(r["data"]["subscription"]["plan"],"g1-ultra");assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),7);
    for (id,fraction,window) in buckets {let m=metric(&r,&format!("quota.{id}"));assert_eq!(m["remaining_percent"].as_f64(),Some(fraction*100.));assert_eq!(m["window"],window);assert_eq!(m["reset_at"],"2026-10-14T00:00:00Z");}
    assert_eq!(metric(&r,"credit.CREDIT_5fTYPE_5fAI")["value"].as_f64(),Some(120.));
}
#[test]
fn antigravity_source_and_instrumentation_fit_device() {
    let lf=ANTI.replace("\r\n","\n");
    assert!(lf.len()<=8192,"LF: {}",lf.len());
    assert!(lf.replace('\n',"\r\n").len()<=8192);
    instrument_anti(r#"if i>1 and h["User-Agent"]~="antigravity/hub/2.25.0 (aidev_client; os_type=windows; arch=amd64)" then c.fail("RESPONSE_SCHEMA") end"#);
}
#[test]
fn antigravity_summary_families_are_optional_and_explicit_window_wins() {
    for buckets in [json!([]),json!([{"bucketId":"argon-weekly","window":"5h","remainingFraction":0.9989828}]),json!([{"bucketId":"future","window":"weekly","periodSeconds":12345,"remainingFraction":0.3}])] {
        let r=query(ANTI,json!({"access_token":"fixture"}),anti_replays("https://daily-cloudcode-pa.googleapis.com",json!({}),200,json!({"groups":[{"buckets":buckets}]}))).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"ok");
        assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),buckets.as_array().unwrap().len()+1);
        if let Some(bucket)=buckets.as_array().unwrap().first() {
            let m=metric(&r,&format!("quota.{}",bucket["bucketId"].as_str().unwrap()));
            let argon=bucket["bucketId"]=="argon-weekly";
            assert_eq!(m["window"],if argon {"5H"} else {"week"});
            assert_eq!(m["period_seconds"],if argon {18000} else {12345});
        }
    }
}
#[test]
fn antigravity_capacity_prioritizes_summary_then_credits_then_sorted_models() {
    for (summary_count,credit_count,status) in [(5,2,200),(32,2,200),(34,2,200),(5,40,200),(5,2,403)] {
        let buckets=(0..summary_count).map(|i|json!({"bucketId":format!("pool{i:02}"),"window":"weekly","remainingFraction":0.75})).collect::<Vec<_>>();
        let credits=(0..credit_count).map(|i|json!({"creditType":format!("c{i:02}"),"creditAmount":"10"})).collect::<Vec<_>>();
        let mut models=serde_json::Map::new();
        for i in (0..50).rev() {models.insert(format!("m{i:02}"),json!({"quotaInfo":{"remainingFraction":0.4}}));}
        let mut replay=anti_replays("https://daily-cloudcode-pa.googleapis.com",json!({"paidTier":{"availableCredits":credits}}),status,json!({"groups":[{"buckets":buckets}]}));
        replay[1].body=json!({"models":models});
        let r=query(ANTI,json!({"access_token":"fixture"}),replay).0;
        assert_eq!(r["ok"],true,"{r}");
        assert_eq!(r["data"]["status"],if status==403 {"SUMMARY_ACCOUNT_FORBIDDEN"} else {"METRICS_TRUNCATED"});
        let ms=r["data"]["metrics"].as_array().unwrap();assert_eq!(ms.len(),32);
        let summaries=if status==200 {summary_count.min(32)} else {0};
        let retained_credits=credit_count.min(32-summaries);
        for (i,m) in ms.iter().enumerate() {
            let tag=if i<summaries {format!("quota.pool{i:02}")} else if i<summaries+retained_credits {format!("credit.c{:02}",i-summaries)} else {format!("model.m{:02}",i-summaries-retained_credits)};
            assert_eq!(m["tag"],tag,"{r}");
        }
    }
}
#[test]
fn antigravity_summary_failure_is_partial_and_never_reuses_buckets() {
    let valid=json!({"bucketId":"3p-5h","remainingFraction":0.5});
    let cases=[(403,json!({"error":{"details":[{"reason":"VALIDATION_REQUIRED"}]}}),"SUMMARY_VALIDATION_REQUIRED"),(403,json!({}),"SUMMARY_ACCOUNT_FORBIDDEN"),(429,json!({}),"SUMMARY_RATE_LIMIT"),(500,json!({}),"SUMMARY_HTTP_STATUS"),(200,Value::Null,"SUMMARY_RESPONSE_SCHEMA"),(200,json!({}),"SUMMARY_RESPONSE_SCHEMA"),(200,json!({"cloudAiCompanionUserQuota":{}}),"SUMMARY_RESPONSE_SCHEMA"),(200,json!({"groups":{"unexpected":[]}}),"SUMMARY_RESPONSE_SCHEMA"),(200,json!({"groups":[{"buckets":{"unexpected":[]}}]}),"SUMMARY_RESPONSE_SCHEMA"),(200,json!({"groups":[{"buckets":[valid,{"bucketId":"broken"}]}]}),"SUMMARY_RESPONSE_SCHEMA")];
    for (status,summary,expected) in cases {
        let r=query(ANTI,json!({"access_token":"fixture"}),anti_replays("https://daily-cloudcode-pa.googleapis.com",json!({"currentTier":{"id":"free"},"paidTier":{"availableCredits":[{"creditType":"paid","creditAmount":"2"}]}}),status,summary)).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],expected,"{r}");assert_eq!(metric(&r,"model.m")["value"].as_f64(),Some(40.));assert_eq!(metric(&r,"credit.paid")["value"].as_f64(),Some(2.));assert!(r["data"]["metrics"].as_array().unwrap().iter().all(|m|!m["tag"].as_str().unwrap().starts_with("quota.")));
    }
}
#[test]
fn antigravity_models_transport_failure_uses_only_valid_summary_buckets() {
    let base = "https://daily-cloudcode-pa.googleapis.com";
    for error in ["HTTP_TRANSPORT", "HTTP_TIMEOUT"] {
        let script = instrument_anti(&format!("if i==2 then return nil,'{error}' end"));
        for (status, summary, failure) in [
            (200, json!({"groups":[{"buckets":[{"bucketId":"gemini-weekly","remainingFraction":0.75}]}]}), None),
            (200, json!({"groups":[]}), Some(error)),
            (403, json!({"error":{"details":[{"reason":"VALIDATION_REQUIRED"}]}}), Some("VALIDATION_REQUIRED")),
        ] {
            let mut replay = anti_replays(base, json!({}), status, summary);
            replay.remove(1);
            let report = query(&script, json!({"access_token":"fixture"}), replay).0;
            if let Some(expected) = failure {
                assert_eq!(report["error"], expected, "{report}");
                assert!(report.get("data").is_none());
            } else {
                assert_eq!(report["ok"], true, "{report}");
                assert_eq!(report["data"]["status"], format!("MODELS_{error}"));
                assert_eq!(report["data"]["metrics"].as_array().unwrap().len(), 1);
                assert_eq!(metric(&report, "quota.gemini-weekly")["value"].as_f64(), Some(75.));
            }
        }
    }
}

#[test]
fn antigravity_model_authentication_and_validation_errors_stop_before_summary() {
    let base = "https://daily-cloudcode-pa.googleapis.com";
    for (status, body, expected) in [
        (401, Value::Null, "AUTH_REQUIRED"),
        (403, json!({"error":{"details":[{"reason":"VALIDATION_REQUIRED"}]}}), "VALIDATION_REQUIRED"),
    ] {
        let mut replay = anti_replays(base, json!({}), 200, json!({"groups":[]}));
        replay.truncate(2);
        replay[1].status = status;
        replay[1].body = body;
        let report = query(ANTI, json!({"access_token":"fixture"}), replay).0;
        assert_eq!(report["error"], expected, "{report}");
        assert_eq!(report["metrics"]["requests"], 2);
    }
}

#[test]
fn antigravity_rotation_commits_before_following_failure_and_distinguishes_http_errors() {
    let mut replay=vec![fixture("POST","https://oauth2.googleapis.com/token",200,json!({"access_token":"new","refresh_token":"rotated","expires_in":3600}))];
    replay.push(fixture("POST","https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",403,json!({"error":{"details":[{"reason":"VALIDATION_REQUIRED"}]}})));
    let (r,c)=query(ANTI,json!({"access_token":"expired","refresh_token":"old","expires_at":1,"client_id":"client"}),replay);
    assert_eq!(r["error"],"VALIDATION_REQUIRED","{r}");assert_eq!(c["refresh_token"],"rotated");assert_eq!(c["access_token"],"new");assert!(r.get("data").is_none());
    for (status,error) in [(401,"AUTH_REQUIRED"),(403,"ACCOUNT_FORBIDDEN"),(429,"RATE_LIMIT")] {
        let r=query(ANTI,json!({"access_token":"fixture"}),vec![fixture("POST","https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",status,json!({}))]).0;
        assert_eq!(r["error"],error,"{r}");assert!(r.get("data").is_none());
    }
}
#[test]
fn antigravity_summary_unauthorized_refreshes_once_then_preserves_partial_models() {
    let base="https://daily-cloudcode-pa.googleapis.com";
    let mut replay=anti_replays(base,json!({}),401,json!({}));
    replay.push(fixture("POST","https://oauth2.googleapis.com/token",200,json!({"access_token":"new","refresh_token":"rotated","expires_in":3600})));
    replay.push(fixture("POST",&format!("{base}/v1internal:retrieveUserQuotaSummary"),401,json!({})));
    let (r,c)=query(ANTI,json!({"access_token":"fixture","refresh_token":"old","client_id":"client"}),replay);
    assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"SUMMARY_AUTH_REQUIRED");assert_eq!(metric(&r,"model.m")["value"].as_f64(),Some(40.));assert_eq!(c["refresh_token"],"rotated");assert_eq!(r["trace"].as_array().unwrap().len(),5);
}
#[test]
fn codex_preserves_actual_plan_and_weekly_primary_with_reset_credits() {
    for plan in ["plus", "pro", "pro100", "k12", "team", "new_future_plan"] {
        let (r, _) = query(
            CODEX,
            json!({"access_token":"fixture"}),
            vec![fixture(
                "GET",
                "https://chatgpt.com/backend-api/wham/usage",
                200,
                json!({"plan_type":plan,"rate_limit":{"primary_window":{"used_percent":8,"limit_window_seconds":604800,"reset_at":1792320525i64}},"rate_limit_reset_credits":{"available_count":3}}),
            ),fixture("GET",CODEX_DETAILS,200,json!({"credits":[]}))],
        );
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["data"]["subscription"]["plan"], plan);
        assert_eq!(r["data"]["now"], 1790985600i64);
        let metrics = r["data"]["metrics"].as_array().unwrap();
        let window = metrics
            .iter()
            .find(|m| m["tag"] == "general.primary_window")
            .unwrap();
        assert_eq!(window["window"], "week");
        assert_eq!(window["reset_at"], 1792320525i64);
        let count = metrics
            .iter()
            .find(|m| m["tag"] == "reset_credits.available_count")
            .unwrap();
        assert_eq!(count["value"].as_f64(), Some(3.0));
    }
    let r = query(
        CODEX,
        json!({"access_token":"fixture"}),
        vec![fixture(
            "GET",
            "https://chatgpt.com/backend-api/wham/usage",
            200,
            json!({"rate_limit":{"primary_window":{"used_percent":8}}}),
        )],
    )
    .0;
    assert!(r["data"].get("subscription").is_none());
}
fn metric<'a>(report: &'a Value, tag: &str) -> &'a Value {
    report["data"]["metrics"]
        .as_array()
        .expect(&report.to_string())
        .iter()
        .find(|m| m["tag"] == tag)
        .expect(tag)
}
#[test]
fn codex_retains_general_review_special_and_reset_credits() {
    let (r, _) = query(
        CODEX,
        json!({"access_token":"fixture","window":"secondary"}),
        vec![fixture(
            "GET",
            "https://chatgpt.com/backend-api/wham/usage",
            200,
            json!({
                "rate_limit":{"primary_window":{"used_percent":10,"limit_window_seconds":18000,"reset_after_seconds":60},"secondary_window":{"used_percent":20,"limit_window_seconds":604800}},
                "code_review_rate_limit":{"primary_window":{"used_percent":30}},
                "additional_rate_limits":[{"limit_name":"special-model","rate_limit":{"primary_window":{"used_percent":40},"secondary_window":{"reset_at":1800000000}}}],
                "rate_limit_reset_credits":{"available_count":3}
            }),
        ),fixture("GET",CODEX_DETAILS,200,json!({"credits":[]}))],
    );
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["data"]["metrics"].as_array().unwrap().len(), 6);
    for (tag, expected) in [
        ("general.primary_window", 90.),
        ("general.secondary_window", 80.),
        ("code_review.primary_window", 70.),
        ("special.special-model.primary_window", 60.),
        ("reset_credits.available_count", 3.),
    ] {
        assert_eq!(metric(&r, tag)["value"].as_f64(), Some(expected));
    }
    assert_eq!(metric(&r, "general.primary_window")["window"], "5H");
    assert_eq!(metric(&r, "general.secondary_window")["window"], "week");
    assert_eq!(
        metric(&r, "general.primary_window")["reset_at"].as_f64(),
        Some(1790985660.)
    );
    let missing = metric(&r, "special.special-model.secondary_window");
    assert!(missing["value"].is_null());
    assert!(missing["remaining_percent"].is_null());
    assert_eq!(missing["status"], "unavailable");
}
#[test]
fn claude_retains_all_pools_and_extra_credits_without_inventing_values() {
    let (r, _) = query(
        CLAUDE,
        json!({"access_token":"fixture","window":"five_hour"}),
        vec![fixture(
            "GET",
            "https://api.anthropic.com/api/oauth/usage",
            200,
            json!({
                "five_hour":{"utilization":10},"seven_day":{"utilization":20},"seven_day_sonnet":{"utilization":30},"seven_day_opus":{"utilization":40},
                "seven_day_cowork":{"resets_at":"2026-10-12T00:00:00Z"},"extra_usage":{"used_credits":12.5,"monthly_limit":"100"}
            }),
        )],
    );
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["data"]["metrics"].as_array().unwrap().len(), 7);
    for (tag, value) in [
        ("five_hour", 90.),
        ("seven_day", 80.),
        ("seven_day_sonnet", 70.),
        ("seven_day_opus", 60.),
        ("extra_usage.used_credits", 12.5),
        ("extra_usage.monthly_limit", 100.),
    ] {
        assert_eq!(metric(&r, tag)["value"].as_f64(), Some(value));
    }
    assert!(metric(&r, "seven_day_cowork")["value"].is_null());
    assert_eq!(metric(&r, "seven_day_cowork")["status"], "unavailable");
}
#[test]
fn antigravity_always_loads_discovery_and_retains_models_and_paid_credits() {
    let (r, c) = query(
        ANTI,
        json!({"access_token":"fixture","project_id":"existing","model_id":"only-one"}),
        vec![
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                200,
                json!({"cloudaicompanionProject":"other","paidTier":{"availableCredits":[{"creditType":"paid","creditAmount":"12.5"},{"creditType":"missing"}]}}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
                200,
                json!({"models":{"only-one":{"quotaInfo":{"remainingFraction":0.5}},"other_model":{"displayName":"其他模型","quotaInfo":{"remainingFraction":0.25}},"missing":{"quotaInfo":{"resetTime":"2026-10-12T00:00:00Z"}}}}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                200,
                json!({"groups":[]}),
            ),
        ],
    );
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(c["project_id"], "other");
    assert_eq!(r["data"]["metrics"].as_array().unwrap().len(), 5);
    for (tag, value) in [
        ("model.only-one", 50.),
        ("model.other_5fmodel", 25.),
        ("credit.paid", 12.5),
    ] {
        assert_eq!(metric(&r, tag)["value"].as_f64(), Some(value));
    }
    for tag in ["model.missing", "credit.missing"] {
        assert!(metric(&r, tag)["value"].is_null());
        assert_eq!(metric(&r, tag)["status"], "unavailable");
    }
}
#[test]
fn antigravity_missing_project_still_queries_models_without_persisting_a_fake_project() {
    // Inspect the actual Lua request argument, not only the mocked response sequence.
    let script = instrument_anti(r#"if i>1 and next(b)~=nil then c.fail("RESPONSE_SCHEMA") end"#);
    for project in [
        Value::Null,
        json!(""),
        json!({}),
        json!({"id":""}),
        json!(" \t\r\n"),
        json!("aicode-consumers"),
        json!({"id":" aicode-consumers "}),
    ] {
        let credentials = json!({"access_token":"fixture"});
        let (r, c) = query(
            &script,
            credentials.clone(),
            vec![
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                    200,
                    json!({"cloudaicompanionProject":project}),
                ),
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
                    200,
                    json!({"models":{"m":{"quotaInfo":{"remainingFraction":0.4}}}}),
                ),
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                    200,
                    json!({"groups":[]}),
                ),
            ],
        );
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["trace"].as_array().unwrap().len(), 3);
        assert_eq!(metric(&r, "model.m")["value"].as_f64(), Some(40.));
        assert_eq!(c, credentials);
    }
    for (status, body, error) in [
        (403, json!({}), "ACCOUNT_FORBIDDEN"),
        (200, json!({"models":{}}), "QUOTA_MISSING"),
    ] {
        let (r, _) = query(
            ANTI,
            json!({"access_token":"fixture"}),
            vec![
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                    200,
                    json!({}),
                ),
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
                    status,
                    body,
                ),
                fixture(
                    "POST",
                    "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                    200,
                    json!({"groups":[]}),
                ),
            ],
        );
        assert_eq!(r["error"], error, "{r}");
        assert!(r.get("data").is_none());
    }
}
#[test]
fn provider_metric_duplicates_are_rejected_and_antigravity_overflow_is_bounded() {
    let duplicates = json!({"balance_infos":[{"currency":"USD","total_balance":1},{"currency":"USD","total_balance":2}]});
    let r = query(
        DEEPSEEK,
        json!({"api_key":"fixture"}),
        vec![fixture(
            "GET",
            "https://api.deepseek.com/user/balance",
            200,
            duplicates,
        )],
    )
    .0;
    assert_eq!(r["error"], "OUTPUT_SCHEMA", "{r}");
    assert!(r.get("data").is_none());
    let mut models = serde_json::Map::new();
    for i in 0..33 {
        models.insert(
            format!("m{i}"),
            json!({"quotaInfo":{"remainingFraction":0.5}}),
        );
    }
    let r = query(
        ANTI,
        json!({"access_token":"fixture","project_id":"p"}),
        vec![
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                200,
                json!({}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
                200,
                json!({"models":models}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                200,
                json!({"groups":[]}),
            ),
        ],
    )
    .0;
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["data"]["status"], "METRICS_TRUNCATED");
    let metrics=r["data"]["metrics"].as_array().unwrap();
    assert_eq!(metrics.len(),32);
    assert!(metrics.windows(2).all(|pair|pair[0]["tag"].as_str()<pair[1]["tag"].as_str()));
}
#[test]
fn balance_currency_and_missing_fields() {
    let response = json!({"balance_infos":[{"currency":"USD","total_balance":"2.5"},{"currency":"CNY","total_balance":"17.02"}]});
    let make = || {
        vec![fixture(
            "GET",
            "https://api.deepseek.com/user/balance",
            200,
            response.clone(),
        )]
    };
    assert_eq!(
        metric(
            &query(DEEPSEEK, json!({"api_key":"fixture"}), make()).0,
            "balance.CNY.total_balance"
        )["value"],
        17.02
    );
    assert_eq!(
        metric(
            &query(
                DEEPSEEK,
                json!({"api_key":"fixture","currency":"USD"}),
                make()
            )
            .0,
            "balance.USD.total_balance"
        )["value"],
        2.5
    );
    assert_eq!(
        query(
            DEEPSEEK,
            json!({"api_key":"fixture","currency":"EUR"}),
            make()
        )
        .0["data"]["metrics"]
            .as_array()
            .unwrap()
            .len(),
        2
    );
}
#[test]
fn all_oauth_providers_refresh_then_map() {
    for (script, token_url, method, quota_url, body, extra, expected) in [
        (
            CODEX,
            "https://auth.openai.com/oauth/token",
            "GET",
            "https://chatgpt.com/backend-api/wham/usage",
            json!({"rate_limit":{"primary_window":{"used_percent":23,"reset_at":1800000000}}}),
            json!({}),
            77.,
        ),
        (
            CLAUDE,
            "https://platform.claude.com/v1/oauth/token",
            "GET",
            "https://api.anthropic.com/api/oauth/usage",
            json!({"five_hour":{"utilization":31,"resets_at":"2026-10-03T08:00:00Z"}}),
            json!({}),
            69.,
        ),
        (
            ANTI,
            "https://oauth2.googleapis.com/token",
            "POST",
            "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
            json!({"models":{"m":{"quotaInfo":{"remainingFraction":0.75,"resetTime":"2026-10-03T08:00:00Z"}}}}),
            json!({"project_id":"p","model_id":"m"}),
            75.,
        ),
    ] {
        let mut credentials = json!({"access_token":"expired","refresh_token":"old","expires_at":1,"client_id":"public","client_secret":"installed-app"});
        for (k, v) in extra.as_object().unwrap() {
            credentials[k] = v.clone();
        }
        let mut replay = vec![fixture(
            "POST",
            token_url,
            200,
            json!({"access_token":"renewed","refresh_token":"rotated","expires_in":3600}),
        )];
        if script == ANTI {
            replay.push(fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                200,
                json!({"cloudaicompanionProject":"p"}),
            ));
        }
        replay.push(fixture(method, quota_url, 200, body));
        if script == ANTI {
            replay.push(fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                200,
                json!({"groups":[]}),
            ));
        }
        let (report, latest) = query(script, credentials, replay);
        assert_eq!(report["ok"], true, "{report}");
        assert_eq!(
            report["data"]["metrics"][0]["remaining_percent"].as_f64(),
            Some(expected)
        );
        assert_eq!(latest["refresh_token"], "rotated");
        assert_eq!(latest["expires_at"], 1790989200u64);
    }
}
#[test]
fn rotation_survives_following_quota_failure() {
    let (r, c) = query(
        CODEX,
        json!({"access_token":"old","refresh_token":"refresh","client_id":"client","expires_at":1}),
        vec![
            fixture(
                "POST",
                "https://auth.openai.com/oauth/token",
                200,
                json!({"access_token":"new","refresh_token":"new-refresh","expires_in":300}),
            ),
            fixture(
                "GET",
                "https://chatgpt.com/backend-api/wham/usage",
                500,
                json!({}),
            ),
        ],
    );
    assert_eq!(r["error"], "HTTP_STATUS");
    assert_eq!(c["refresh_token"], "new-refresh");
    assert!(r.get("data").is_none());
}
#[test]
fn unauthorized_renews_once_and_preserves_unrotated_refresh() {
    let (r, c) = query(
        CLAUDE,
        json!({"access_token":"rejected","refresh_token":"keep","client_id":"client"}),
        vec![
            fixture(
                "GET",
                "https://api.anthropic.com/api/oauth/usage",
                401,
                json!({}),
            ),
            fixture(
                "POST",
                "https://platform.claude.com/v1/oauth/token",
                200,
                json!({"access_token":"new"}),
            ),
            fixture(
                "GET",
                "https://api.anthropic.com/api/oauth/usage",
                200,
                json!({"five_hour":{"utilization":0}}),
            ),
        ],
    );
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(c["refresh_token"], "keep");
    assert_eq!(metric(&r, "five_hour")["value"].as_f64(), Some(100.));
}
#[test]
fn discovery_persists_project_before_model_request() {
    let (r, c) = query(
        ANTI,
        json!({"access_token":"fixture","model_id":"m"}),
        vec![
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
                200,
                json!({"cloudaicompanionProject":{"id":"found-project"}}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
                200,
                json!({"models":{"m":{"quotaInfo":{"remainingFraction":0.4}}}}),
            ),
            fixture(
                "POST",
                "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
                200,
                json!({"groups":[]}),
            ),
        ],
    );
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(c["project_id"], "found-project");
}
#[test]
fn error_responses_never_become_zero_quota() {
    for (status, code) in [
        (401, "AUTH_REQUIRED"),
        (429, "RATE_LIMIT"),
        (500, "HTTP_STATUS"),
    ] {
        let r = query(
            DEEPSEEK,
            json!({"api_key":"fixture"}),
            vec![fixture(
                "GET",
                "https://api.deepseek.com/user/balance",
                status,
                json!({"error":"secret-response"}),
            )],
        )
        .0;
        assert_eq!(r["error"], code);
        assert!(r.get("data").is_none());
        assert!(!r.to_string().contains("secret-response"));
    }
    let r = query(
        CODEX,
        json!({"access_token":"fixture"}),
        vec![fixture(
            "GET",
            "https://chatgpt.com/backend-api/wham/usage",
            200,
            json!({"rate_limit":{"primary_window":{"used_percent":110}}}),
        )],
    )
    .0;
    assert_eq!(r["error"], "OUTPUT_SCHEMA");
}

const ZCODE: &str = include_str!("../../providers/zcode.lua");

fn zcode_query(body: Value) -> Value {
    execute(Query {
        script: ZCODE.into(),
        credentials: json!({"zcode_jwt_token":"fixture", "app_version":"3.18.2"}),
        hosts: vec!["zcode.z.ai".into()],
        now: Some(1790985600),
        replay: Some(vec![fixture(
            "GET",
            "https://zcode.z.ai/api/v1/zcode-plan/billing/balance?app_version=3.18.2",
            200,
            body,
        )]),
    }).unwrap().0
}

#[test]
fn zcode_uses_first_active_plan_and_model_display_name() {
    let r = zcode_query(json!({"code":0,"data":{
        "plans":[{"name":"Expired","status":"expired"},
                 {"name":"First","status":"active"},
                 {"name":"Second","status":"active"}],
        "balances":[{"balance_id":"pool1","show_name":"GLM model","name":"old name",
                     "total_units":100,"used_units":30,"remaining_units":70,
                     "period_end":1791000000,"expires_at":1791000000}]
    }}));
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["data"]["subscription"]["plan"], "First");
    let m = metric(&r, "balance.id.706f6f6c31");
    assert_eq!(m["label"], "GLM model");
    assert_eq!(m["value"], 70);
    assert!(m.get("reset_at").is_none());
}

#[test]
fn zcode_rejects_empty_and_malformed_balances() {
    for (balances, error) in [(json!([]), "QUOTA_MISSING"), (json!([42]), "RESPONSE_SCHEMA"),
                              (json!("bad"), "RESPONSE_SCHEMA")] {
        let r = zcode_query(json!({"code":0,"data":{"balances":balances}}));
        assert_eq!(r["error"], error, "{r}");
    }
}

#[test]
fn zcode_does_not_claim_an_expired_plan_is_active() {
    let r = zcode_query(json!({"code":0,"data":{"plans":[{"name":"Expired","status":"expired"}],
        "balances":[{"total_units":100,"remaining_units":25}]}}));
    assert_eq!(r["ok"], true, "{r}");
    assert!(r["data"].get("subscription").is_none());
}

const GLM_CODING_PLAN: &str = include_str!("../../providers/glm-coding-plan.lua");

fn glm_coding_query(base: &str, status: u16, body: Value) -> Value {
    execute(Query {
        script: GLM_CODING_PLAN.into(),
        credentials: json!({"api_key":"fixture", "base_url":base}),
        hosts: vec!["open.bigmodel.cn".into(), "api.z.ai".into()],
        now: Some(1790985600),
        replay: Some(vec![fixture("GET", &format!("{base}/api/monitor/usage/quota/limit"), status, body)]),
    }).unwrap().0
}

#[test]
fn glm_coding_plan_reports_actual_windows_for_both_hosts() {
    for base in ["https://open.bigmodel.cn", "https://api.z.ai"] {
        let r = glm_coding_query(base, 200, json!({"success":true,"data":{"level":"pro","limits":[
            {"type":"TOKENS_LIMIT","unit":3,"number":5,"percentage":12,"nextResetTime":1791000000000_i64},
            {"type":"TOKENS_LIMIT","unit":6,"number":1,"percentage":40},
            {"type":"TIME_LIMIT","unit":5,"number":1,"percentage":3},
            {"type":"CREDIT_LIMIT","unit":3,"number":5,"percentage":25}
        ]}}));
        assert_eq!(r["ok"], true, "{r}");
        assert_eq!(r["data"]["subscription"]["plan"], "pro");
        assert_eq!(metric(&r,"tokens.5h")["remaining_percent"], 88);
        assert_eq!(metric(&r,"tokens.5h")["period_seconds"], 18000);
        assert_eq!(metric(&r,"tokens.5h")["reset_at"], 1791000000);
        assert_eq!(metric(&r,"tokens.week")["remaining_percent"], 60);
        assert_eq!(metric(&r,"tokens.week")["period_seconds"], 604800);
        assert_eq!(metric(&r,"mcp")["remaining_percent"], 97);
        assert_eq!(metric(&r,"credits.5h")["remaining_percent"], 75);
    }
}

#[test]
fn glm_coding_plan_handles_unspecified_missing_and_forbidden() {
    let base = "https://open.bigmodel.cn";
    let r = glm_coding_query(base, 200, json!({"data":{"limits":[{"type":"TOKENS_LIMIT","percentage":20}]}}));
    assert_eq!(r["ok"], true, "{r}");
    assert!(metric(&r,"tokens.unspecified").get("period_seconds").is_none());
    let r = glm_coding_query(base, 200, json!({"data":{"limits":[]}}));
    assert_eq!(r["error"], "QUOTA_MISSING");
    let r = glm_coding_query(base, 403, json!({}));
    assert_eq!(r["error"], "ACCOUNT_FORBIDDEN");
    let r = glm_coding_query("https://example.com", 200, json!({}));
    assert_eq!(r["error"], "AUTH_METHOD_MISMATCH");
}
