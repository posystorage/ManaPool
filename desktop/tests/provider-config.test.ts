import { test } from "node:test";
import assert from "node:assert/strict";
import { antigravityHosts, queryError } from "../src/provider-config.ts";
test("only old default Antigravity allowlist migrates; custom restrictions survive", () => {
  assert.equal(antigravityHosts(undefined), undefined);
  assert.equal(antigravityHosts(" oauth2.googleapis.com , cloudcode-pa.googleapis.com "), "daily-cloudcode-pa.googleapis.com,cloudcode-pa.googleapis.com,oauth2.googleapis.com");
  for (const value of ["", "cloudcode-pa.googleapis.com", "custom.test,oauth2.googleapis.com"]) assert.equal(antigravityHosts(value), value);
});
test("provider errors never echo raw responses", () => {
  assert.match(queryError("VALIDATION_REQUIRED"), /验证账号/);
  assert.match(queryError("RATE_LIMIT"), /频繁/);
  assert.doesNotMatch(queryError("secret-token-private-response"), /secret|token|private/);
  assert.doesNotMatch(queryError("SECRET_TOKEN_PRIVATE_RESPONSE"), /SECRET_TOKEN_PRIVATE_RESPONSE/);
  assert.equal(typeof queryError("constructor"), "string");
});
test("device prerequisites and known runtime errors remain diagnosable", () => {
  assert.match(queryError("NETWORK_UNAVAILABLE"), /网络.*NETWORK_UNAVAILABLE/);
  assert.match(queryError("TIME_NOT_SYNCED"), /时间.*TIME_NOT_SYNCED/);
  assert.match(queryError("CACHE_NOT_SAVED"), /保留上次已保存的数值/);
  assert.match(queryError("CONFIG_OR_AUTH_MISSING"), /配置或认证.*CONFIG_OR_AUTH_MISSING/);
  assert.match(queryError("SCRIPT_SYNTAX"), /SCRIPT_SYNTAX/);
  assert.match(queryError("AUTH_CHANGED"), /认证.*AUTH_CHANGED/);
});
