import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createInterface } from 'node:readline';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const binary = process.env.AQM_OAUTH_FIXTURE_BIN;
assert(binary, 'Set AQM_OAUTH_FIXTURE_BIN to the manapool Rust test binary');

function nativeFixture(provider) {
  const child = spawn(binary, [
    'oauth::tests::wizard_loopback_fixture_bridge', '--exact', '--ignored', '--nocapture',
  ], { env: { ...process.env, AQM_TEST_OAUTH_PROVIDER: provider }, stdio: ['pipe', 'pipe', 'pipe'] });
  const closed = once(child, 'close');
  const queue = [];
  let readyResolve, readyReject;
  const ready = new Promise((resolve, reject) => {
    readyResolve = resolve;
    readyReject = reject;
  });
  const lines = createInterface({ input: child.stdout });
  child.stderr.resume(); // Never print callback or credential-related process output.
  lines.on('line', line => {
    const reply = line.match(/AQM_FIXTURE_(READY|REPLY) (.*)$/);
    if (!reply) return;
    const value = JSON.parse(reply[2]);
    if (reply[1] === 'READY') readyResolve(value);
    else queue.shift()?.resolve(value);
  });
  void closed.then(() => {
    const error = Error('Synthetic OAuth process exited');
    readyReject(error);
    for (const waiting of queue.splice(0)) waiting.reject(error);
  }, error => {
    readyReject(error);
    for (const waiting of queue.splice(0)) waiting.reject(error);
  });
  return {
    ready,
    request(body) {
      return new Promise((resolve, reject) => {
        queue.push({ resolve, reject });
        child.stdin.write(JSON.stringify(body) + '\n');
      });
    },
    async close() {
      if (child.exitCode === null) child.stdin.end('{"op":"close"}\n');
      const [code] = await closed;
      assert.equal(code, 0);
    },
  };
}

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  for (const [provider, successful] of [['codex', true], ['antigravity', true], ['antigravity', false]]) {
    const native = nativeFixture(provider);
    const context = await browser.newContext();
    try {
      await context.route('**/*', route => /^(localhost|127\.0\.0\.1)$/.test(new URL(route.request().url()).hostname)
        ? route.continue() : route.abort());
      const fixture = await native.ready;
      const wizard = await context.newPage();
      const pageErrors = [];
      const statusRequests = [];
      wizard.on('pageerror', error => pageErrors.push(error.message));
      await wizard.exposeFunction('fixtureStatus', input => {
        statusRequests.push(input);
        return native.request({ op: 'status', callback: input });
      });
      await wizard.addInitScript(provider => {
        window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
          if (command === 'desktop_auto_refresh_allowed') return false;
          if (['account_list', 'devices', 'templates_read', 'templates_migrate_v3', 'credential_import_pending'].includes(command)) return [];
          if (command === 'oauth_profiles') return [{ provider, client_id: 'synthetic', scopes: '' }];
          if (command === 'oauth_start') return { session: 'fixture-session', manual: false };
          if (command === 'oauth_finish') return window.fixtureStatus(args.callbackUrl);
          if (command === 'oauth_cancel' || command === 'credential_import_cancel') return;
          throw Error('Unexpected IPC in the OAuth fixture: ' + command);
        } };
      }, provider);
      await wizard.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
      await wizard.locator('[data-page="accounts"]').click();
      await wizard.locator('#add-account').click();
      await wizard.locator('#wizard-provider').selectOption(provider);
      await wizard.locator('#wizard-next').click();
      await wizard.locator('#wizard-oauth-start').click();
      await wizard.locator('#wizard-oauth-cancel').waitFor();
      assert.equal(await wizard.locator('#wizard-callback').isVisible(), false);
      assert.equal(await wizard.locator('#wizard-next').isDisabled(), true);

      const callback = await context.newPage();
      const url = new URL(fixture.redirect);
      url.search = 'code=synthetic-code&state=test-state';
      const response = await callback.goto(url.href);
      assert.equal(response.status(), 200);
      assert.match(await callback.locator('body').innerText(), /Authorization received\. You can close this page and return to ManaPool\./);
      await wizard.locator('#wizard-status', { hasText: '已收到授权回调' }).waitFor();
      assert.equal(await wizard.locator('#wizard-next').isDisabled(), true);
      const repeated = await native.request({ op: 'status', callback: url.href });
      assert.equal(repeated.callback_received, true);
      assert.equal(repeated.state, 'waiting');
      await native.request({ op: 'release', success: successful });
      if (successful) {
        await wizard.locator('#wizard-status', { hasText: '浏览器授权完成' }).waitFor();
        assert.equal(await wizard.getByRole('button', { name: '验证并继续', exact: true }).isEnabled(), true);
      } else {
        await wizard.locator('#wizard-status', { hasText: '平台令牌交换未完成' }).waitFor();
        await wizard.locator('#wizard-oauth-start').waitFor();
      }
      assert(statusRequests.length > 0);
      assert(statusRequests.every(callbackInput => callbackInput === null));
      assert.equal((await native.request({ op: 'calls' })).calls, 1);
      assert.deepEqual(pageErrors, []);
      console.log(`PASS ${provider}: native localhost receipt, delayed exchange ${successful ? 'completion' : 'failure'}, one exchange, no pasted callback`);
    } finally {
      await context.close();
      await native.close();
    }
  }
} finally {
  await browser.close();
  await server.close();
}
