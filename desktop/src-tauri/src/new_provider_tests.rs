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
    execute(Query { script: script.into(), credentials, hosts: vec![
        "api.github.com", "prod.us-east-1.auth.desktop.kiro.dev", "oidc.us-east-1.amazonaws.com",
        "q.us-east-1.amazonaws.com", "q.eu-central-1.amazonaws.com", "auth.x.ai", "cli-chat-proxy.grok.com",
        "www.codebuddy.ai", "www.codebuddy.cn", "copilot.tencent.com", "zcode.z.ai",
        "grow-normal.trae.ai", "growsg-normal.trae.ai", "grow-normal.traeapi.us", "api.trae.cn", "api.trae.com.cn",
    ].into_iter().map(str::to_owned).collect(), now: Some(1790985600), replay: Some(replay) }).unwrap()
}
fn metric<'a>(r: &'a Value, tag: &str) -> &'a Value {
    r["data"]["metrics"].as_array().unwrap().iter().find(|m| m["tag"] == tag).unwrap()
}
fn normalized(provider: &str, c: Value) -> Value { crate::provider_auth::normalize(provider, c).unwrap() }
const KIRO_USAGE: &str = "https://q.us-east-1.amazonaws.com/getUsageLimits?origin=AI_EDITOR&profileArn=arn%3Aaws%3Acodewhisperer%3Aus-east-1%3A123%3Aprofile%2Ffixture&resourceType=AGENTIC_REQUEST&isEmailRequired=true";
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
    let (r,c)=run(KIRO,c,vec![fixture("POST","https://oidc.us-east-1.amazonaws.com/token",200,json!({"accessToken":"new","refreshToken":"rotated","expiresIn":3600})),fixture("GET",KIRO_USAGE,503,json!({}))]);
    assert_eq!(r["error"],"HTTP_STATUS","{r}");assert_eq!(c["refresh_token"],"rotated");assert_eq!(c["access_token"],"new");
}
#[test]
fn kiro_no_profile_or_unsupported_runtime_never_guesses() {
    let r=run(KIRO,normalized("kiro",json!({"access_token":"at"})),vec![]).0;assert_eq!(r["error"],"PROFILE_REQUIRED","{r}");
    let r=run(KIRO,normalized("kiro",json!({"access_token":"at","profile_arn":"arn:aws:codewhisperer:us-west-2:123:profile/p"})),vec![]).0;assert_eq!(r["error"],"REGION_MISMATCH","{r}");
}
#[test]
fn grok_normalized_credits_keep_product_pools_and_real_zero() {
    let r=run(GROK,normalized("grok",json!({"access_token":"at"})),vec![fixture("GET",GROK_USAGE,200,json!({"config":{"isUnifiedBillingUser":true,"weeklyCredits":{"total":100,"used":100},"productUsage":[{"product":"coding","total":20,"used":5},{"product":"chat","usagePercent":40}]}}))]).0;
    assert_eq!(r["ok"],true,"{r}");assert_eq!(metric(&r,"weeklyCredits")["value"],0);assert_eq!(metric(&r,"product.id.636f64696e67")["value"],15);assert_eq!(metric(&r,"product.id.63686174")["remaining_percent"],60);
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
        let r=run(CODEBUDDY,c,vec![fixture("POST",&format!("https://{host}/v2/billing/meter/get-user-resource"),200,json!({"code":0,"data":{"Response":{"Data":{"Accounts":[{"PackageName":"base","CycleCapacitySizePrecise":"100","CycleCapacityUsedPrecise":"25"},{"PackageName":"unlimited","CycleCapacitySizePrecise":"-1"}]}}}}))]).0;
        assert_eq!(r["ok"],true,"{p}: {r}");assert_eq!(metric(&r,"resource.id.62617365")["value"],75);assert_eq!(metric(&r,"resource.id.756e6c696d69746564")["value"],"Unlimited");assert!(metric(&r,"resource.id.756e6c696d69746564").get("remaining_percent").is_none());
    }
}
#[test]
fn codebuddy_capacity_scope_and_reported_units_are_preserved() {
    let c=normalized("workbuddy",json!({"access_token":"at"}));
    let r=run(CODEBUDDY,c,vec![fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource",200,
        json!({"code":0,"data":{"Response":{"Data":{"Accounts":[
            {"PackageName":"wallet","CapacitySizePrecise":"10","CapacityRemainPrecise":"3.5","CapacityUnit":"points"},
            {"PackageName":"cycle","CycleCapacityRemainPrecise":"4","CapacitySizePrecise":"99","CapacityUnit":"credits"}
        ]}}}}))]).0;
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
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),"POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource"),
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
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),vec![fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource",200,json!({"data":{"resources":[]}}))]),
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
        let r=run(CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),vec![fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource",200,json!({"data":{"resources":cb}}))]).0;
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
        (CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),vec![fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource",200,json!({"data":{"resources":resources}}))]),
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
    // Intercept the real adapter's request in Lua, then call the native replay bridge.
    // A missing/extra header fails before the synthetic HTTP response can be read.
    let script=format!(r#"local adapter=(function()
{CODEBUDDY}
end)()
return function(ctx)
  local request=ctx.request
  ctx.request=function(method,url,headers,body)
    if ctx.credentials.provider=="workbuddy" then
      if headers["X-Domain"]~="fixture-domain" then ctx.fail("RESPONSE_SCHEMA") end
    elseif headers["X-Domain"]~=nil then ctx.fail("RESPONSE_SCHEMA") end
    return request(method,url,headers,body)
  end
  return adapter(ctx)
end"#);
    for (provider,host) in [("workbuddy","copilot.tencent.com"),("codebuddy","www.codebuddy.ai"),("codebuddy-cn","www.codebuddy.cn")] {
        let c=normalized(provider,json!({"access_token":"at","domain":"fixture-domain"}));
        let r=run(&script,c,vec![fixture("POST",&format!("https://{host}/v2/billing/meter/get-user-resource"),200,json!({"data":{"resources":[{"ResourceId":101,"CycleCapacityRemain":7}]}}))]).0;
        assert_eq!(r["ok"],true,"{provider}: {r}");assert_eq!(metric(&r,"resource.id.313031")["value"],7);
    }
}
#[test]
fn codebuddy_numeric_resource_and_account_ids_survive_reordering() {
    for reverse in [false,true] {
        let mut resources=vec![json!({"ResourceId":101,"CycleCapacityRemain":80}),json!({"AccountId":202,"CycleCapacityRemain":70})];
        if reverse {resources.reverse();}
        let r=run(CODEBUDDY,normalized("workbuddy",json!({"access_token":"at"})),vec![fixture("POST","https://copilot.tencent.com/v2/billing/meter/get-user-resource",200,json!({"data":{"resources":resources}}))]).0;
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
