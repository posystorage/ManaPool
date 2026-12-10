import test from "node:test";
import assert from "node:assert/strict";
import { inspectCredentials } from "../src/auth.ts";
import {
  createWizardDraft,
  canAdvanceWizard,
  deploymentEnabled,
  wizardInputError,
  switchWizardMethod,
} from "../src/wizard.ts";

test("imports nested exports, camelCase, JSONL and explicit bare refresh tokens without exposing secrets", () => {
  const nested = inspectCredentials(
    JSON.stringify({
      credentials: {
        accessToken: "secret-access",
        refreshToken: "secret-refresh",
        expiresAt: "1800000000",
      },
    }),
    "codex",
  );
  assert.equal(nested.ok, true);
  assert.deepEqual(nested.credentials, {
    access_token: "secret-access",
    refresh_token: "secret-refresh",
    expires_at: 1800000000,
  });
  assert(!nested.message.includes("secret-access"));
  assert.equal(
    inspectCredentials("refresh_token=secret-refresh", "claude").ok,
    true,
  );
  assert.deepEqual(
    inspectCredentials("bare-token", "claude", "refresh_token").credentials,
    { refresh_token: "bare-token" },
  );
  const multiple = inspectCredentials(
    '{"accessToken":"first"}\n{"access_token":"second"}',
    "codex",
  );
  assert.equal(multiple.ok, false);
  assert.equal(multiple.candidates?.length, 2);
  for (const provider of ["newapi", "sub2api"] as const) {
    assert.deepEqual(inspectCredentials("bare-relay-key", provider).credentials, { api_key: "bare-relay-key" });
    assert.equal(inspectCredentials('{"access_token":"wrong-method"}', provider).ok, false);
  }
  assert.equal(
    inspectCredentials(
      '{"apiKey":"key","baseUrl":"https://relay.test"}',
      "newapi",
    ).ok,
    true,
  );
});

test('wizard blocks missing credentials and required addresses while keeping official managed providers automatic', () => {
  const draft = createWizardDraft('deepseek'); draft.step = 2;
  assert.equal(canAdvanceWizard(draft), false);
  draft.input = 'fixture-key'; assert.equal(canAdvanceWizard(draft), true);
  assert.equal(draft.baseUrl, '');
  switchWizardMethod(draft, 'paste'); assert.equal(draft.input, '');
  draft.input = '{"api_key":"fixture-import","base_url":"https://import.test"}';
  assert.equal(canAdvanceWizard(draft), true);
  switchWizardMethod(draft, 'key'); assert.equal(draft.input, 'fixture-key');
  switchWizardMethod(draft, 'paste'); assert.match(draft.input, /fixture-import/);
  draft.provider = 'newapi'; draft.input = '{"api_key":"fixture-key"}';
  assert.match(wizardInputError(draft)!, /HTTPS/);
  draft.baseUrl = 'https://relay.test'; assert.equal(canAdvanceWizard(draft), true);
  draft.baseUrl = 'http://relay.test'; assert.equal(canAdvanceWizard(draft), false);
  const oauth = createWizardDraft('codex'); oauth.step = 2;
  assert.equal(canAdvanceWizard(oauth), false);
  oauth.session = 'fixture-session'; assert.equal(canAdvanceWizard(oauth), false);
  oauth.oauthComplete = true; assert.equal(canAdvanceWizard(oauth), true);
});

test("confirmation requires a real successful query and deployment defaults to enabled", () => {
  const draft = createWizardDraft("deepseek");
  draft.step = 3;
  assert.equal(canAdvanceWizard(draft), false);
  draft.tested = true;
  assert.equal(canAdvanceWizard(draft), true);
  assert.equal(deploymentEnabled({}), true);
  assert.equal(deploymentEnabled({ deploy_enabled: false }), false);
});
