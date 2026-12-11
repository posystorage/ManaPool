use crate::engine::{execute, Query, Replay};
use serde_json::{json, Value};
const COPILOT: &str = include_str!("../../providers/copilot.lua");
const KIRO: &str = include_str!("../../providers/kiro.lua");
const GROK: &str = include_str!("../../providers/grok.lua");
const CODEBUDDY: &str = include_str!("../../providers/codebuddy.lua");
const ZCODE: &str = include_str!("../../providers/zcode.lua");
const TRAE: &str = include_str!("../../providers/trae.lua");
fn fixture(method: &str, url: &str, status: u16, body: Value) -> Replay {
    Replay { method: method.into(), url: url.into(), status, body }
}
fn run(script: &str, credentials: Value, replay: Vec<Replay>) -> (Value, Value) {
    let provider = credentials["provider"].as_str().unwrap();
    let hosts = crate::provider_auth::device_hosts(provider, &credentials).unwrap_or_default();
    execute(Query { script: script.into(), credentials, hosts, now: Some(1790985600), replay: Some(replay) }).unwrap()
}
// Assert the adapter's actual request parameters before the replay bridge
// supplies a synthetic response. No secrets are recorded in diagnostics.
fn checked(script: &str, assertions: &str) -> String {
    assert!(script.len() <= 8192);
    // Remove indentation to allow the test-only interception inside the same sandbox limit.
    let script = script.lines().map(str::trim).collect::<Vec<_>>().join("\n");
    let wrapped = format!(r#"local a=(function()
{script}
end)()
return function(c)
local f=c.request
c.request=function(m,u,h,b)
{assertions}
return f(m,u,h,b)
end
return a(c)
end"#);
    assert!(wrapped.len() <= 8192, "adapter test exceeds script limit");
    wrapped
}
fn work(data: Value) -> Vec<Replay> {
    vec![
        fixture("POST", "https://copilot.tencent.com/billing/meter/get-user-resource-summary", 200, json!({"data":{"Packages":[]}})),
        fixture("POST", "https://copilot.tencent.com/billing/meter/get-user-resource-paid-packages", 200, data),
        fixture("POST", "https://copilot.tencent.com/billing/meter/get-user-resource-free-packages", 200, json!({"data":{"Accounts":[]}})),
    ]
}
fn personal(host: &str, data: Value) -> Vec<Replay> {
    if host == "copilot.tencent.com" { work(data) }
    else { vec![fixture("POST", &format!("https://{host}/v2/billing/meter/get-user-resource"), 200, data)] }
}
fn metric<'a>(r: &'a Value, tag: &str) -> &'a Value {
    r["data"]["metrics"].as_array().unwrap().iter().find(|m| m["tag"] == tag).unwrap()
}
fn normalized(provider: &str, c: Value) -> Value { crate::provider_auth::normalize(provider, c).unwrap() }
const KIRO_USAGE: &str = "https://management.us-east-1.kiro.dev/Get-Usage-Limits?origin=AI_EDITOR&profileArn=arn%3Aaws%3Acodewhisperer%3Aus-east-1%3A123%3Aprofile%2Ffixture&isEmailRequired=true";
const GROK_USAGE: &str = "https://cli-chat-proxy.grok.com/v1/billing?format=credits";
const ZCODE_USAGE: &str = "https://zcode.z.ai/api/v1/zcode-plan/billing/balance?app_version=1.0.0";
#[test]
fn copilot_root_normalization_preserves_all_buckets_and_unlimited() {
    let c=normalized("copilot",json!({"github_access_token":"root","access_token":"derived"}));
    let r=run(COPILOT,c,vec![fixture("GET","https://api.github.com/copilot_internal/v2/token",200,json!({"token":"cq=200;tq=50"})),fixture("GET","https://api.github.com/copilot_internal/user",200,json!({"copilot_plan":"business","quota_snapshots":{"chat":{"unlimited":true},"completions":{"percent_remaining":0},"premium_interactions":{"percent_remaining":75}},"quota_reset_date":"2026-11-01"}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"chat")["value"],"Unlimited");assert!(metric(&r,"chat").get("remaining_percent").is_none());assert_eq!(metric(&r,"completions")["remaining_percent"],0);assert_eq!(metric(&r,"premium_interactions")["value"],75);
}
#[test]
fn copilot_free_unknown_total_has_no_fabricated_percentage() {
    let r=run(COPILOT,normalized("copilot",json!({"access_token":"root"})),vec![fixture("GET","https://api.github.com/copilot_internal/v2/token",200,json!({"limited_user_quotas":{"chat":4}})),fixture("GET","https://api.github.com/copilot_internal/user",200,json!({}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"chat")["value"],4);assert!(metric(&r,"chat").get("remaining_percent").is_none());
}
#[test]
fn kiro_normalized_social_keeps_base_and_trial_separate() {
    let c=normalized("kiro",json!({"access_token":"at","profileArn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"}));
    let r=run(KIRO,c,vec![fixture("GET",KIRO_USAGE,200,json!({"usageBreakdownList":[{"usageLimitWithPrecision":100,"currentUsageWithPrecision":25,"freeTrialInfo":{"usageLimit":10,"currentUsage":3,"expiryDate":"2030-01-01"}},{"usageLimit":200,"currentUsage":100}],"nextDateReset":1800000000}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"usage.1")["value"],75);assert_eq!(metric(&r,"usage.1.trial")["value"],7);assert!(metric(&r,"usage.1.trial").get("reset_at").is_none());assert_eq!(metric(&r,"usage.2")["value"],100);
}
#[test]
fn kiro_idc_rotated_token_committed_before_failed_usage() {
    let c=normalized("kiro",json!({"access_token":"old","refresh_token":"old-rt","expires_at":1,"auth_method":"idc","client_id":"registered","client_secret":"secret","idc_region":"us-east-1","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"}));
    let script=checked(KIRO,r#"
if m=="POST" then
  if h["Content-Type"]~="application/json" or type(b)~="table" or b.grantType~="refresh_token" or b.clientId~="registered" or b.clientSecret~="secret" or b.refreshToken~="old-rt" or b.grant_type then c.fail("RESPONSE_SCHEMA") end
elseif h.TokenType~="SSO_OIDC" or h.Authorization~="Bearer new" then c.fail("RESPONSE_SCHEMA") end"#);
    let (r,c)=run(&script,c,vec![fixture("POST","https://oidc.us-east-1.amazonaws.com/token",200,json!({"accessToken":"new","refreshToken":"rotated","expiresIn":3600})),fixture("GET",KIRO_USAGE,503,json!({}))]);
    assert_eq!(r["error"],"HTTP_STATUS","{r}");assert_eq!(c["refresh_token"],"rotated");assert_eq!(c["access_token"],"new");
    let retry=run(&script,normalized("kiro",c),vec![fixture("GET",KIRO_USAGE,200,json!({"usageBreakdownList":[{"usageLimit":10,"currentUsage":2}]}))]).0;
    assert_eq!(retry["ok"],true,"{retry}");
}
#[test]
fn kiro_no_profile_or_unsupported_runtime_never_guesses() {
    let r=run(KIRO,normalized("kiro",json!({"access_token":"at"})),vec![]).0;assert_eq!(r["error"],"PROFILE_REQUIRED","{r}");
    let r=run(KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:invalid:123:profile/p"})),vec![]).0;assert_eq!(r["error"],"REGION_MISMATCH","{r}");
}
#[test]
fn grok_normalized_credits_keep_product_pools_and_real_zero() {
    let r=run(GROK,normalized("grok",json!({"access_token":"at"})),vec![fixture("GET",GROK_USAGE,200,json!({"config":{"isUnifiedBillingUser":true,"weeklyCredits":{"total":100,"used":100},"productUsage":[{"product":"coding","total":20,"used":5},{"product":"chat","usagePercent":40}]}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"weeklyCredits")["value"],0);assert_eq!(metric(&r,"product.id.636f64696e67")["value"],15);assert_eq!(metric(&r,"product.id.63686174")["remaining_percent"],60);
}
#[test]
fn grok_refresh_rate_limit_retains_credential_and_reason() {
    let initial=normalized("grok",json!({"access_token":"old","refresh_token":"rt","expires_at":1}));
    let (report, after)=run(GROK,initial,vec![fixture("POST","https://auth.x.ai/oauth2/token",429,json!({}))]);
    assert_eq!(report["error"],"AUTH_REFRESH_RATE_LIMITED");
    assert_eq!(after["refresh_token"],"rt");
}
#[test]
fn grok_refresh_commit_survives_empty_quota_and_does_not_invent_expiry() {
    let c=normalized("grok",json!({"access_token":"old","refresh_token":"rt","expires_at":1}));
    let (r,c)=run(GROK,c,vec![fixture("POST","https://auth.x.ai/oauth2/token",200,json!({"access_token":"new","refresh_token":"rotated"})),fixture("GET",GROK_USAGE,200,json!({"config":{"currentPeriod":{"type":"WEEKLY","start":"2026-10-01","end":"2026-10-08"}}}))]);
    assert_eq!(r["error"],"QUOTA_MISSING","{r}");assert_eq!(c["refresh_token"],"rotated");assert!(c.get("expires_at").is_none());
}
#[test]
fn codebuddy_family_normalized_products_route_separately() {
    for (p,host) in [("codebuddy","www.codebuddy.ai"),("codebuddy-cn","www.codebuddy.cn"),("workbuddy","copilot.tencent.com")] {
        let c=normalized(p,json!({"access_token":"at"}));
        let r=run(CODEBUDDY,c,personal(host,json!({"code":0,"data":{"Response":{"Data":{"Accounts":[{"PackageName":"base","CycleCapacitySizePrecise":"100","CycleCapacityUsedPrecise":"25"},{"PackageName":"unlimited","CycleCapacitySizePrecise":"-1"}]}}}}))).0;
        assert_eq!(r["ok"],true,"{p}: {r}");assert_eq!(metric(&r,"resource.id.62617365")["value"],75);assert_eq!(metric(&r,"resource.id.756e6c696d69746564")["value"],"Unlimited");assert!(metric(&r,"resource.id.756e6c696d69746564").get("remaining_percent").is_none());
    }
}
#[test]
fn codebuddy_capacity_scope_and_reported_units_are_preserved() {
    let c=normalized("workbuddy",json!({"access_token":"at"}));
    let r=run(CODEBUDDY,c,work(
        json!({"code":0,"data":{"Response":{"Data":{"Accounts":[
            {"PackageName":"wallet","CapacitySizePrecise":"10","CapacityRemainPrecise":"3.5","CapacityUnit":"points"},
            {"PackageName":"cycle","CycleCapacityRemainPrecise":"4","CapacitySizePrecise":"99","CapacityUnit":"credits"}
        ]}}}}))).0;
    assert_eq!(r["ok"],true,"{r}");
    let wallet=metric(&r,"resource.id.77616c6c6574");
    assert_eq!(wallet["value"].as_f64(),Some(3.5));
    assert_eq!(wallet["unit"],"points");
    assert_eq!(wallet["remaining_percent"].as_f64(),Some(35.0));
    let cycle=metric(&r,"resource.id.6379636c65");
    assert_eq!(cycle["value"].as_f64(),Some(4.0));
    assert!(cycle.get("remaining_percent").is_none());
    assert!(r["data"].get("subscription").is_none());
}
#[test]
fn codebuddy_enterprise_and_rotated_credentials_survive_failure() {
    let c=normalized("workbuddy",json!({"access_token":"at","refresh_token":"rt","expires_at":1,"enterprise_id":"enterprise"}));
    let (r,c)=run(CODEBUDDY,c,vec![fixture("POST","https://copilot.tencent.com/v2/plugin/auth/token/refresh",200,json!({"code":0,"data":{"accessToken":"new","refreshToken":"rotated","expiresIn":3600}})),fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-enterprise-user-usage",403,json!({}))]);
    assert_eq!(r["error"],"ACCOUNT_FORBIDDEN","{r}");assert_eq!(c["refresh_token"],"rotated");
    let r=run(CODEBUDDY,normalized("codebuddy-cn",json!({"access_token":"at","enterprise_id":"e"})),vec![fixture("POST","https://www.codebuddy.cn/v2/billing/meter/get-enterprise-user-usage",200,json!({"data":{"limit_num":200,"used_num":30}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"resource.id.456e7465727072697365")["value"],170);
}
#[test]
fn zcode_normalized_jwt_keeps_balances_without_expiry_as_reset() {
    let c=normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"}));
    let r=run(ZCODE,c,vec![fixture("GET",ZCODE_USAGE,200,json!({"code":0,"data":{"balances":[{"total_units":100,"used_units":20,"expires_at":"2030-01-01"},{"remaining_units":4}],"plans":[{"name":"Pro","status":"active"}]}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"balance.1")["value"],80);assert!(metric(&r,"balance.1").get("reset_at").is_none());assert!(metric(&r,"balance.2").get("remaining_percent").is_none());
}
fn trae_response() -> Value { json!({"code":0,"data":{"user_entitlement_pack_list":[{"status":1,"entitlement_base_info":{"entitlement_id":"base","quota":{"basic_usage_limit":100,"premium_model_fast_request_limit":-1}},"usage":{"basic_usage_amount":25}},{"status":1,"entitlement_base_info":{"entitlement_id":"bonus","quota":{"bonus_usage_limit":10}},"usage":{"bonus_usage_amount":2}}]}}) }
#[test]
fn trae_all_normalized_products_preserve_packages_and_cn_units() {
    for (p,region,host,version,cn) in [("trae","NORMAL","grow-normal.trae.ai","v1",false),("trae-solo","SG","growsg-normal.trae.ai","v1",false),("trae-cn","CN","api.trae.cn","v2",true),("trae-solo-cn","CN-ICUBE","api.trae.com.cn","v2",true)] {
        let c=normalized(p,json!({"access_token":"at","routing_region":region}));let base=format!("https://{host}/trae/api/{version}/pay/");
        let mut replay=vec![fixture("POST",&(base.clone()+"ide_user_pay_status"),200,json!({"code":0,"data":{"user_pay_identity_str":"Pro"}})),fixture("POST",&(base.clone()+"ide_user_ent_usage"),200,trae_response())];
        if cn {replay.push(fixture("POST",&(base+"user_current_entitlement_list"),200,trae_response()));}
        let r=run(TRAE,c,replay).0;assert_eq!(r["ok"],true,"{p}: {r}");assert_eq!(metric(&r,"pack.base.basic")["value"],75);assert_eq!(metric(&r,"pack.base.basic")["unit"],if cn {"units"} else {"USD"});assert_eq!(metric(&r,"pack.base.fast")["value"],"Unlimited");assert_eq!(metric(&r,"pack.bonus.bonus")["value"],8);assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),3);
    }
}
#[test]
fn jwt_platforms_expire_without_attempting_fake_refresh() {
    let r=run(ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0","expires_at":1,"refresh_token":"not-jwt-refresh"})),vec![]).0;assert_eq!(r["error"],"AUTH_RELOGIN_REQUIRED","{r}");
    let r=run(TRAE,normalized("trae",json!({"access_token":"jwt","routing_region":"NORMAL","expires_at":1,"refresh_token":"device-bound"})),vec![]).0;assert_eq!(r["error"],"AUTH_RELOGIN_REQUIRED","{r}");
}
#[test]
fn families_reject_forbidden_without_secret_body_disclosure() {
    for (script,c,method,url) in [
        (COPILOT,normalized("copilot",json!({"access_token":"at"})),"GET","https://api.github.com/copilot_internal/v2/token"),
        (KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"})),"GET",KIRO_USAGE),
        (GROK,normalized("grok",json!({"access_token":"at"})),"GET",GROK_USAGE),
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),"POST","https://copilot.tencent.com/billing/meter/get-user-resource-summary"),
        (ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"})),"GET",ZCODE_USAGE),
        (TRAE,normalized("trae",json!({"access_token":"at","routing_region":"NORMAL"})),"POST","https://grow-normal.trae.ai/trae/api/v1/pay/ide_user_pay_status"),
    ] {let r=run(script,c,vec![fixture(method,url,403,json!({"message":"do-not-disclose"}))]).0;assert_eq!(r["error"],"ACCOUNT_FORBIDDEN","{r}");assert!(!r.to_string().contains("do-not-disclose"));}
}
#[test]
fn device_owned_refresh_is_rejected_for_supported_refresh_families() {
    for (script,mut c) in [(KIRO,normalized("kiro",json!({"access_token":"at","refresh_token":"rt","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture","expires_at":1}))), (GROK,normalized("grok",json!({"access_token":"at","refresh_token":"rt","expires_at":1}))), (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at","refresh_token":"rt","expires_at":1})))] {
        c["refresh_owner"]=json!("device");let r=run(script,c,vec![]).0;assert_eq!(r["error"],"AUTH_REFRESH_DEVICE_REQUIRED","{r}");
    }
}
#[test]
fn families_reject_missing_quota_instead_of_showing_zero() {
    let cases=vec![
        (COPILOT,normalized("copilot",json!({"access_token":"at"})),vec![fixture("GET","https://api.github.com/copilot_internal/v2/token",200,json!({})),fixture("GET","https://api.github.com/copilot_internal/user",200,json!({}))]),
        (KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"})),vec![fixture("GET",KIRO_USAGE,200,json!({}))]),
        (GROK,normalized("grok",json!({"access_token":"at"})),vec![fixture("GET",GROK_USAGE,200,json!({}))]),
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),work(json!({"data":{"resources":[]}}))),
        (ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"})),vec![fixture("GET",ZCODE_USAGE,200,json!({"code":0,"data":{"balances":[]}}))]),
        (TRAE,normalized("trae",json!({"access_token":"at","routing_region":"NORMAL"})),vec![fixture("POST","https://grow-normal.trae.ai/trae/api/v1/pay/ide_user_pay_status",200,json!({})),fixture("POST","https://grow-normal.trae.ai/trae/api/v1/pay/ide_user_ent_usage",200,json!({}))]),
    ];
    for (script,c,replay) in cases {let r=run(script,c,replay).0;assert_eq!(r["error"],"QUOTA_MISSING","{r}");}
}
#[test]
fn quota_resource_identifiers_survive_array_reordering() {
    for reverse in [false,true] {
        let mut kiro=vec![json!({"resourceType":"credits","usageLimit":100,"currentUsage":20}),json!({"resourceType":"requests","usageLimit":100,"currentUsage":30})];
        let mut zcode=vec![json!({"balance_id":"base","remaining_units":80}),json!({"balance_id":"trial","remaining_units":70})];
        let mut cb=vec![json!({"ResourceId":"base","CycleCapacityRemain":80}),json!({"ResourceId":"trial","CycleCapacityRemain":70})];
        if reverse {kiro.reverse();zcode.reverse();cb.reverse();}
        let r=run(KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"})),vec![fixture("GET",KIRO_USAGE,200,json!({"usageBreakdownList":kiro}))]).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"usage.id.63726564697473")["value"],80);
        let r=run(ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"})),vec![fixture("GET",ZCODE_USAGE,200,json!({"code":0,"data":{"balances":zcode}}))]).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"balance.id.62617365")["value"],80);
        let r=run(CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),work(json!({"data":{"resources":cb}}))).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"resource.id.62617365")["value"],80);
    }
}
#[test]
fn bounded_adapters_mark_truncation_partial_and_keep_valid_output() {
    let kiro:Vec<Value>=(0..15).map(|i|json!({"resourceId":format!("resource-{i}"),"usageLimit":100,"currentUsage":10})).collect();
    let balances:Vec<Value>=(0..30).map(|i|json!({"balance_id":format!("balance-{i}"),"remaining_units":5})).collect();
    let resources:Vec<Value>=(0..30).map(|i|json!({"ResourceId":format!("resource-{i}"),"CycleCapacityRemain":5})).collect();
    for (script,c,replay) in [
        (KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"})),vec![fixture("GET",KIRO_USAGE,200,json!({"usageBreakdownList":kiro}))]),
        (ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"})),vec![fixture("GET",ZCODE_USAGE,200,json!({"code":0,"data":{"balances":balances}}))]),
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),work(json!({"data":{"resources":resources}}))),
    ] {let r=run(script,c,replay).0;assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"partial");assert!(r["data"]["metrics"].as_array().unwrap().len()<=32);}
    let bags:Vec<Value>=(0..8).map(|_|json!({"total":100,"used":1})).collect();
    let r=run(GROK,normalized("grok",json!({"access_token":"at"})),vec![fixture("GET",GROK_USAGE,200,json!({"config":{"sharedPool":{"bags":bags},"weeklyCredits":{"bags":bags},"subscriptionCredits":{"bags":bags},"includedCredits":{"bags":bags},"productUsage":[{"name":"extra","usagePercent":1}]}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"partial");assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),32);
    let packs=|prefix:&str| -> Vec<Value> {(0..8).map(|i|json!({"entitlement_base_info":{"entitlement_id":format!("{prefix}{i}"),"quota":{"basic_usage_limit":100,"bonus_usage_limit":10,"premium_model_fast_request_limit":10}},"usage":{"basic_usage_amount":1,"bonus_usage_amount":1,"premium_model_fast_amount":1,"pay_go_amount":1}})).collect()};
    let base="https://api.trae.cn/trae/api/v2/pay/";
    let r=run(TRAE,normalized("trae-cn",json!({"access_token":"at","routing_region":"CN"})),vec![fixture("POST",&(base.to_owned()+"ide_user_pay_status"),200,json!({})),fixture("POST",&(base.to_owned()+"ide_user_ent_usage"),200,json!({"data":{"user_entitlement_pack_list":packs("usage")}})),fixture("POST",&(base.to_owned()+"user_current_entitlement_list"),200,json!({"data":{"user_entitlement_pack_list":packs("dashboard")}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"partial");assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),32);
}
#[test]
fn unauthorized_refresh_is_single_attempt_and_rotation_is_committed() {
    let c=normalized("grok",json!({"access_token":"old","refresh_token":"rt"}));
    let (r,c)=run(GROK,c,vec![fixture("GET",GROK_USAGE,401,json!({})),fixture("POST","https://auth.x.ai/oauth2/token",200,json!({"access_token":"new","refresh_token":"rotated","expires_in":10})),fixture("GET",GROK_USAGE,401,json!({}))]);
    assert_eq!(r["error"],"AUTH_REQUIRED","{r}");assert_eq!(r["metrics"]["requests"],3);assert_eq!(c["refresh_token"],"rotated");
}
#[test]
fn free_copilot_retains_valid_quota_when_optional_details_fail() {
    let r=run(COPILOT,normalized("copilot",json!({"access_token":"root"})),vec![fixture("GET","https://api.github.com/copilot_internal/v2/token",200,json!({"limited_user_quotas":{"chat":4}})),fixture("GET","https://api.github.com/copilot_internal/user",503,json!({}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(r["data"]["status"],"partial");assert_eq!(metric(&r,"chat")["value"],4);
}
#[test]
fn codebuddy_actual_lua_request_preserves_workbuddy_personal_domain_only() {
    let script=checked(CODEBUDDY,r#"
if c.credentials.provider=="workbuddy" then
  if h["X-Domain"]~="fixture-domain" then c.fail("RESPONSE_SCHEMA") end
elseif h["X-Domain"]~=nil then c.fail("RESPONSE_SCHEMA") end"#);
    for (provider,host) in [("workbuddy","copilot.tencent.com"),("codebuddy","www.codebuddy.ai"),("codebuddy-cn","www.codebuddy.cn")] {
        let c=normalized(provider,json!({"access_token":"at","domain":"fixture-domain"}));
        let r=run(&script,c,personal(host,json!({"data":{"resources":[{"ResourceId":101,"CycleCapacityRemain":7}]}}))).0;
        assert_eq!(r["ok"],true,"{provider}: {r}");assert_eq!(metric(&r,"resource.id.313031")["value"],7);
    }
}
#[test]
fn codebuddy_numeric_resource_and_account_ids_survive_reordering() {
    for reverse in [false,true] {
        let mut resources=vec![json!({"ResourceId":101,"CycleCapacityRemain":80}),json!({"AccountId":202,"CycleCapacityRemain":70})];
        if reverse {resources.reverse();}
        let r=run(CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),work(json!({"data":{"resources":resources}}))).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"resource.id.313031")["value"],80);assert_eq!(metric(&r,"resource.id.323032")["value"],70);
    }
}
#[test]
fn zcode_and_kiro_numeric_identifiers_survive_reordering() {
    for reverse in [false,true] {
        let mut balances=vec![json!({"balance_id":101,"remaining_units":80}),json!({"id":202,"remaining_units":70}),json!({"plan_id":303,"remaining_units":60})];
        let mut usage=vec![json!({"resourceId":101,"usageLimit":100,"currentUsage":20}),json!({"id":202,"usageLimit":100,"currentUsage":30})];
        if reverse {balances.reverse();usage.reverse();}
        let r=run(ZCODE,normalized("zcode",json!({"zcode_jwt_token":"jwt","app_version":"1.0.0"})),vec![fixture("GET",ZCODE_USAGE,200,json!({"code":0,"data":{"balances":balances}}))]).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"balance.id.313031")["value"],80);assert_eq!(metric(&r,"balance.id.323032")["value"],70);assert_eq!(metric(&r,"balance.id.333033")["value"],60);
        let r=run(KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture"})),vec![fixture("GET",KIRO_USAGE,200,json!({"usageBreakdownList":usage}))]).0;
        assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"usage.id.313031")["value"],80);assert_eq!(metric(&r,"usage.id.323032")["value"],70);
    }
}

#[test]
fn kiro_regional_idc_and_registration_expiry_are_enforced() {
    for method in ["BuilderId","Enterprise"] {
        let mut c=normalized("kiro",json!({
            "profileArn":"arn:aws:codewhisperer:eu-central-1:123:profile/fixture",
            "authMethod":method,"accessToken":"old","refreshToken":"rt","expiresAt":1,
            "idcRegion":"ap-southeast-1",
            "clientRegistration":{"clientId":"id","clientSecret":"key","clientSecretExpiresAt":2000000000000i64}
        }));
        let hosts=crate::provider_auth::device_hosts("kiro",&c).unwrap();
        assert_eq!(hosts,["management.eu-central-1.kiro.dev","q.eu-central-1.amazonaws.com","oidc.ap-southeast-1.amazonaws.com"]);
        let usage=KIRO_USAGE.replace("us-east-1","eu-central-1");
        let r=run(KIRO,c.clone(),vec![
            fixture("POST","https://oidc.ap-southeast-1.amazonaws.com/token",200,json!({"accessToken":"new","expiresIn":3600})),
            fixture("GET",&usage,200,json!({"usageBreakdownList":[{"usageLimit":100,"currentUsage":2}]}))
        ]).0;
        assert_eq!(r["ok"],true,"{r}");
        c["registration_expires_at"]=json!(1790985600);
        let r=run(KIRO,c,vec![]).0;
        assert_eq!(r["error"],"AUTH_RELOGIN_REQUIRED","{r}");
    }
}

#[test]
fn kiro_social_json_and_legacy_usage_only_after_missing_route() {
    let c=normalized("kiro",json!({"profileArn":"arn:aws:codewhisperer:us-east-1:123:profile/fixture",
        "authMethod":"Social","accessToken":"old","refreshToken":"rt","expiresAt":1}));
    let script=checked(KIRO,r#"
if h.TokenType or (m=="POST" and (h["Content-Type"]~="application/json" or b.refreshToken~="rt" or b.clientId or b.grantType)) then c.fail("RESPONSE_SCHEMA") end"#);
    let (r,saved)=run(&script,c,vec![
        fixture("POST","https://prod.us-east-1.auth.desktop.kiro.dev/refreshToken",200,json!({"accessToken":"new","refreshToken":"","expiresIn":60})),
        fixture("GET",KIRO_USAGE,404,json!({})),
        fixture("GET","https://q.us-east-1.amazonaws.com/getUsageLimits?origin=AI_EDITOR&profileArn=arn%3Aaws%3Acodewhisperer%3Aus-east-1%3A123%3Aprofile%2Ffixture&resourceType=AGENTIC_REQUEST&isEmailRequired=true",
            200,json!({"usageBreakdownList":[{"usageLimit":50,"currentUsage":10}]})),
    ]);
    assert_eq!(r["ok"],true,"{r}");
    assert_eq!(saved["refresh_token"],"rt");
    assert_eq!(metric(&r,"usage.1")["value"],40);
}

#[test]
fn buddy_regional_refresh_and_current_dates_replace_stale_ranges() {
    let script=checked(CODEBUDDY,r#"
if h["X-Refresh-Token"] then
  if h["X-Auth-Refresh-Source"]~="ide-main" or h["X-Domain"]~="domain" then c.fail("RESPONSE_SCHEMA") end
elseif h.Authorization~="Bearer next" or b.PackageEndTimeRangeBegin~="2026-10-02 20:00:00" or not b.PackageEndTimeRangeEnd then c.fail("RESPONSE_SCHEMA") end"#);
    for (provider,host) in [("codebuddy","www.codebuddy.ai"),("codebuddy-cn","www.codebuddy.cn")] {
        let c=normalized(provider,json!({"accessToken":"old","refreshToken":"rt","expiresAt":1,
            "utc_offset_minutes":-240,"domain":"domain","package_end_time_begin":"old"}));
        let (r,saved)=run(&script,c,vec![
            fixture("POST",&format!("https://{host}/v2/plugin/auth/token/refresh"),200,
                json!({"code":0,"data":{"accessToken":"next","refreshToken":"rotated","expiresAt":2000000000000i64}})),
            fixture("POST",&format!("https://{host}/v2/billing/meter/get-user-resource"),200,
                json!({"data":{"resources":[{"CycleCapacityRemain":10}]}}))
        ]);
        assert_eq!(r["ok"],true,"{r}");
        assert_eq!(saved["refresh_token"],"rotated");
        assert_eq!(saved["expires_at"],2000000000);
        assert!(saved.get("package_end_time_begin").is_none());
    }
}

#[test]
fn workbuddy_two_groups_deduplicate_by_resource_id_and_mark_incomplete_pages() {
    let script=checked(CODEBUDDY,r#"
if h["X-Refresh-Token"] then
 if h["X-Auth-Refresh-Source"]~="plugin" or h["X-Domain"]~="copilot.tencent.com" then c.fail("RESPONSE_SCHEMA") end
elseif b.PageNumber and (b.PageSize~=200 or not b.PackageCodes or (not b.NeedRenewInfo and b.SlicePeriodStartTime~="2026-10-03 00:00:00")) then c.fail("RESPONSE_SCHEMA") end"#);
    for total in [2,3] {
        let c=normalized("workbuddy",json!({"access_token":"at","refresh_token":"rt","expires_at":1,"utc_offset_minutes":480}));
        let mut pages=work(json!({"data":{"Accounts":[{"ResourceId":1,"CapacityRemain":8}],"TotalCount":total}}));
        pages[2].body=json!({"data":{"Accounts":[{"ResourceId":"1","CapacityRemain":9},{"ResourceId":3,"CapacityRemain":7}]}});
        pages.insert(2,fixture("POST","https://copilot.tencent.com/billing/meter/get-user-resource-paid-packages",200,
            json!({"data":{"Accounts":[{"ResourceId":2,"CapacityRemain":5}]}})));
        pages.insert(0,fixture("POST","https://copilot.tencent.com/v2/plugin/auth/token/refresh",200,
            json!({"data":{"accessToken":"new","refreshToken":"rotated","expiresIn":60}})));
        let (r,saved)=run(&script,c,pages);
        assert_eq!(r["ok"],true,"{r}");
        assert_eq!(saved["refresh_token"],"rotated");
        assert_eq!(r["data"]["metrics"].as_array().unwrap().len(),3);
        assert_eq!(metric(&r,"resource.id.31")["value"],8);
        assert_eq!(r["data"]["status"]=="partial",total==3);
    }
}

#[test]
fn grok_product_map_nested_usage_and_refresh_form() {
    let script=checked(GROK,r#"
if m=="POST" then
 if h["Content-Type"]~="application/x-www-form-urlencoded" or b~="grant_type=refresh_token&client_id=cli&refresh_token=a%2Bb%26c" then c.fail("RESPONSE_SCHEMA") end
elseif h["x-grok-cli-version"]~="1.2.3" or h.Authorization~="Bearer new" then c.fail("RESPONSE_SCHEMA") end"#);
    let c=normalized("grok",json!({"refresh_token":"a+b&c","client_id":"cli","client_version":"1.2.3"}));
    let (r,saved)=run(&script,c,vec![
        fixture("POST","https://auth.x.ai/oauth2/token",200,json!({"access_token":"new","refresh_token":"","expires_in":60})),
        fixture("GET",GROK_USAGE,200,json!({"config":{"product_usage":{"chat":{"usage":{"used":4,"total":10}}}}}))
    ]);
    assert_eq!(r["ok"],true,"{r}");
    assert_eq!(metric(&r,"product.id.63686174")["value"],6);
    assert_eq!(saved["refresh_token"],"a+b&c");
}

#[test]
fn small_quota_session_keeps_one_jwt_and_rejects_other_product_routes() {
    let jwt="f".repeat(2700);
    let c=normalized("zcode",json!({"provider":"zai","access_token":"other","zcode_jwt_token":jwt,"refresh_token":"rt"}));
    assert_eq!(c.to_string().matches(&jwt).count(),1);
    assert!(c.to_string().len()<3072);
    assert_eq!(normalized("zcode",c.clone()),c);
    assert!(crate::provider_auth::normalize("trae-solo",json!({"Token":"at","clientId":"ono9krqynydwx5","routingRegion":"SG"})).is_err());
    assert!(crate::provider_auth::normalize("trae-cn",json!({"Token":"at","routingRegion":"US"})).is_err());
}

#[test]
fn imports_and_live_queries_rebuild_hosts_from_the_bound_account() {
    for (p, script, region) in [
        ("grok", GROK, ""), ("codebuddy", CODEBUDDY, ""), ("codebuddy-cn", CODEBUDDY, ""),
        ("workbuddy", CODEBUDDY, ""), ("zcode", ZCODE, ""), ("copilot", COPILOT, ""),
        ("kiro", KIRO, ""), ("trae", TRAE, "SG"), ("trae-solo", TRAE, "USTTP"),
        ("trae-cn", TRAE, "CN"), ("trae-solo-cn", TRAE, "CN-ICUBE"),
    ] {
        let raw = match p {
            "zcode" => json!({"zcodeJwtToken":"fixture"}),
            "kiro" => json!({"access_token":"fixture","profileArn":"arn:aws:codewhisperer:eu-central-1:123:profile/fixture",
                "runtime_region":"eu-central-1","idc_region":"ap-southeast-1","auth_method":"idc"}),
            _ => json!({"access_token":"fixture","routingRegion":region}),
        };
        let c=normalized(p,raw);
        for importing in [true,false] {
            let mut query=Query{script:"custom".into(),credentials:json!({"provider":"other"}),
                hosts:vec!["untrusted.test".into();11],now:None,replay:None};
            crate::provider_auth::bind_query(p,&c,&mut query,importing).unwrap();
            assert_eq!(query.script, if importing {script} else {"custom"});
            assert!((1..=3).contains(&query.hosts.len()));
            assert!(!query.hosts.iter().any(|h| h=="untrusted.test"));
            if p=="kiro" {
                assert_eq!(query.hosts,["management.eu-central-1.kiro.dev","q.eu-central-1.amazonaws.com","oidc.ap-southeast-1.amazonaws.com"]);
            }
        }
    }
    let mut q=Query{script:"custom".into(),credentials:json!({}),hosts:vec!["selfhost.test".into()],now:None,replay:None};
    crate::provider_auth::bind_query("sub2api",&json!({}),&mut q,true).unwrap();
    assert_eq!(q.hosts,["selfhost.test"]);
    assert_eq!(q.script,"custom");
    for c in [
        json!({"provider":"kiro","auth_method":"social","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/p","runtime_region":"eu-central-1"}),
        json!({"provider":"kiro","auth_method":"idc","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/p","refresh_token":"rt","idc_region":"untrusted.test"}),
        json!({"provider":"grok","auth_method":"social","profile_arn":"arn:aws:codewhisperer:us-east-1:123:profile/p"}),
    ] {
        assert!(crate::provider_auth::bind_query("kiro",&c,&mut q,true).is_err());
    }
}

#[test]
fn workbuddy_summary_is_only_used_when_no_detail_rows_are_available() {
    let mut pages=work(json!({"data":{"Accounts":[]}}));
    pages[0].body=json!({"data":{"Packages":[{"PackageCode":"base","CapacityRemain":12}]}});
    let c=normalized("workbuddy",json!({"access_token":"at"}));
    let r=run(CODEBUDDY,c,pages).0;
    assert_eq!(r["ok"],true,"{r}");
    assert_eq!(r["data"]["status"],"partial");
    assert_eq!(metric(&r,"resource.id.62617365")["value"],12);
}
