import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage();
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  // Exercise the real mounted shell, replacing only its side-effect hooks.
  await page.route('**/src/ui.ts', async route => {
    const response = await route.fetch();
    const original = await response.text();
    const body = original.replace('function mountDesktopShell(root, h) {', 'function mountDesktopShell(root, h) { Object.assign(h, window.__wizardMocks);');
    assert.notEqual(body, original, 'shell mock injection must match');
    await route.fulfill({ response, body });
  });
  await page.route(/^https:\/\//, route => route.abort());
  await page.addInitScript(() => {
    localStorage.setItem('aqm.accounts', JSON.stringify([{ id: 'synthetic-existing', provider: 'deepseek', account_name: 'taken', remark: '', enabled: true }]));
    window.__authState = { starts: 0, cancelled: [], queries: [], callbacks: [], terminal: false, defer: false, cancelFails: false, waiting: true, failQuery: false };
    const s = window.__authState;
    window.__wizardMocks = {
      oauthStart: async draft => {
        const session = 'synthetic-' + ++s.starts;
        draft.account ??= { id: session, provider: draft.provider, account_name: '', enabled: true, remark: '' };
        if (s.defer) await new Promise(resolve => { s.release = resolve; });
        return { session, mode: draft.provider === 'claude' ? 'manual' : draft.provider === 'grok' ? 'device' : 'loopback', loginUrl: 'https://example.invalid/synthetic-authorization' };
      },
      oauthFinish: async (session, callback) => { s.callbacks.push(callback); return s.terminal ? { state: 'error', error: 'OAUTH_DENIED' } : s.waiting ? {state:'waiting'} : { state: 'complete', identity_hint: 'synthetic@example.test' }; },
      oauthCancel: async session => { if (s.cancelFails) throw Error('IPC unavailable'); s.cancelled.push(session); },
      cancelDraft: async () => {},
      wizardQuery: async (draft, commit) => {
        s.queries.push({ name: draft.name, commit });
        return { account: { id: 'synthetic-' + draft.name, provider: draft.provider, account_name: draft.name, remark: '', enabled: true }, report: { ok: !s.failQuery, data: { metrics: [{ tag: 'balance', value: 1 }] } } };
      },
    };
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  const showAccounts = async () => {
    if (!await page.locator('#add-account').isVisible()) {
      await page.locator('[data-page="accounts"]').click();
    }
  };
  const open = async provider => {
    await showAccounts();
    await page.locator('#add-account').click();
    await page.locator('#wizard-provider').selectOption(provider);
    await page.locator('#wizard-next').click();
  };
  await open('codex');
  assert.equal(await page.getByRole('tab', { name: '浏览器授权', exact: true }).getAttribute('aria-selected'), 'true');
  assert.equal(await page.locator('#wizard-next').isDisabled(), true);
  await page.evaluate(() => { window.__authState.defer = true; });
  await page.locator('#wizard-oauth-start').click();
  await page.waitForFunction(() => !!window.__authState.release);
  assert.equal(await page.locator('#wizard-close').isEnabled(), true);
  await page.locator('#wizard-close').click();
  await page.evaluate(() => { window.__authState.release(); window.__authState.defer = false; });
  await page.waitForFunction(() => window.__authState.cancelled.includes('synthetic-1'));
  assert.deepEqual(await page.evaluate(() => window.__authState.queries), []);

  await open('codex');
  await page.locator('#wizard-oauth-start').click();
  await page.getByRole('link', { name: /重新打开授权页面/ }).waitFor();
  await page.getByRole('tab', { name: '导入认证资料', exact: true }).click();
  await page.locator('#wizard-input').waitFor();
  assert.equal(await page.evaluate(() => window.__authState.cancelled.includes('synthetic-2')), true);
  await page.getByRole('tab', { name: '浏览器授权', exact: true }).click();
  await page.locator('#wizard-oauth-start').click();
  await page.evaluate(() => { window.__authState.terminal = true; });
  await page.getByRole('button', { name: '开始授权并打开浏览器', exact: true }).waitFor();
  assert.match(await page.locator('#wizard-status').textContent(), /重新开始授权/);
  await page.evaluate(() => { window.__authState.terminal = false; });
  await page.locator('#wizard-oauth-start').click();
  await page.locator('#wizard-oauth-cancel').waitFor();
  await page.evaluate(() => { window.__authState.cancelFails = true; });
  await page.locator('#wizard-oauth-cancel').click();
  assert.match(await page.locator('#wizard-status').textContent(), /IPC unavailable/);
  assert.equal(await page.locator('#wizard-oauth-cancel').count(), 1);
  await page.locator('#wizard-close').click();
  assert.equal(await page.locator('dialog.account-wizard').evaluate(el => el.open), true);
  assert.match(await page.locator('#wizard-status').textContent(), /IPC unavailable/);
  await page.evaluate(() => { window.__authState.cancelFails = false; });
  await page.locator('#wizard-oauth-cancel').click();
  await page.getByRole('button', { name: '开始授权并打开浏览器', exact: true }).waitFor();
  await page.locator('#wizard-close').click();

  await open('codex');
  await page.evaluate(() => { window.__authState.defer = true; window.__authState.cancelFails = true; });
  await page.locator('#wizard-oauth-start').click();
  await page.waitForFunction(() => !!window.__authState.release);
  await page.keyboard.press('Escape');
  await page.evaluate(() => { window.__authState.release(); window.__authState.defer = false; });
  await page.waitForFunction(() => document.querySelector('#message').textContent.includes('后台会话可能等待至超时'));
  await page.locator('#add-account').click();
  await page.locator('#wizard-oauth-cancel').waitFor();
  await page.evaluate(() => { window.__authState.cancelFails = false; });
  await page.locator('#wizard-oauth-cancel').click();
  await page.getByRole('button', { name: '开始授权并打开浏览器', exact: true }).waitFor();
  await page.locator('#wizard-close').click();

  await open('claude');
  await page.locator('#wizard-oauth-start').click();
  await page.locator('#wizard-oauth-cancel').waitFor();
  await page.evaluate(() => { window.__authState.waiting = true; });
  await page.locator('#wizard-callback').fill('fixture-code#fixture-state');
  await page.locator('#wizard-callback-submit').click();
  await page.locator('#wizard-status', { hasText: '已收到授权回调' }).waitFor();
  assert.equal(await page.locator('#wizard-next').isDisabled(), true);
  assert.equal(await page.locator('#wizard-callback').count(), 0);
  assert.equal(await page.evaluate(() => window.__authState.callbacks.at(-1)), 'fixture-code#fixture-state');
  await page.evaluate(() => { window.__authState.waiting = false; });
  await page.locator('#wizard-next').click();
  await page.getByRole('button', { name: '确认保存', exact: true }).waitFor();
  assert.equal(await page.locator('#wizard-next').textContent(), '确认保存');
  await page.locator('#wizard-next').click();
  await showAccounts();
  await page.locator('#add-account').click();
  await page.locator('#wizard-provider').waitFor();
  await page.locator('#wizard-close').click();
  await page.evaluate(() => { window.__authState.queries = []; });

  await open('codex');
  await page.evaluate(() => { window.__authState.waiting = true; });
  await page.locator('#wizard-oauth-start').click();
  const fallback = page.locator('#wizard-callback-fallback');
  await fallback.waitFor();
  assert.equal(await fallback.locator('input').isVisible(), false);
  await fallback.locator('summary').click();
  const pasted = 'http://localhost:1455/auth/callback?code=fixture-code&state=fixture-state';
  await fallback.locator('input').fill(pasted);
  await fallback.locator('#wizard-callback-submit').click();
  await page.locator('#wizard-status', { hasText: '已收到授权回调' }).waitFor();
  assert.equal(await page.evaluate(value => window.__authState.callbacks.filter(callback => callback === value).length, pasted), 1);
  await page.locator('#wizard-close').click();

  await open('grok');
  await page.locator('#wizard-oauth-start').click();
  await page.locator('#wizard-oauth-cancel').waitFor();
  assert.equal(await page.locator('#wizard-callback').count(), 0);
  await page.evaluate(() => { window.__authState.waiting = false; });
  await page.locator('#wizard-status', { hasText: '浏览器授权完成' }).waitFor();
  await page.locator('#wizard-close').click();

  await open('deepseek');
  await page.locator('#wizard-name').fill('single-account');
  await page.locator('#wizard-input').fill('synthetic-key');
  await page.evaluate(() => { window.__authState.failQuery = true; });
  await page.locator('#wizard-next').click();
  await page.locator('#wizard-status', { hasText: '真实查询未返回有效额度指标' }).waitFor();
  assert(await page.locator('#wizard-status').evaluate(status => {
    const [red, green, blue] = getComputedStyle(status).color.match(/\d+/g).map(Number);
    return status.closest('dialog')?.parentElement === document.body &&
      red > green + 35 && red > blue + 35;
  }), 'A failed verification must visibly identify its error inside the body-mounted dialog');
  assert.match(await page.locator('#wizard-status').textContent(), /真实查询未返回有效额度指标/);
  assert.equal(await page.locator('#wizard-input').inputValue(), 'synthetic-key');
  assert.deepEqual(await page.evaluate(() => window.__authState.queries), [{ name: 'single-account', commit: false }]);
  await page.evaluate(() => { window.__authState.failQuery = false; });
  await page.locator('#wizard-next').click();
  await page.getByRole('button', { name: '确认保存', exact: true }).waitFor();
  assert.equal(await page.locator('#wizard-next').textContent(), '确认保存');
  await page.locator('#wizard-back').click();
  assert.equal(await page.locator('#wizard-input').inputValue(), 'synthetic-key');
  assert.equal(await page.locator('#wizard-next').textContent(), '验证并继续');
  await page.locator('#wizard-next').click();
  await page.getByRole('button', { name: '确认保存', exact: true }).waitFor();
  await page.locator('#wizard-next').click();
  await page.locator('dialog.account-wizard').waitFor({ state: 'hidden' });
  assert.deepEqual(await page.evaluate(() => window.__authState.queries), [
    { name: 'single-account', commit: false },
    { name: 'single-account', commit: false },
    { name: 'single-account', commit: false },
    { name: 'single-account', commit: true },
  ]);
  await page.evaluate(() => { window.__authState.queries = []; });

  await open('deepseek');
  await page.getByRole('tab', { name: '导入认证资料', exact: true }).click();
  await page.locator('#wizard-input').fill('[{"api_key":"synthetic-one","name":"taken"},{"api_key":"synthetic-one","name":"renamed-copy"}]');
  await page.locator('#wizard-batch').click();
  await page.locator('#batch-verify').click();
  const rows = page.locator('.batch-import-row');
  assert.match(await rows.nth(0).textContent(), /同平台同名/);
  await rows.nth(0).locator('input[placeholder]').fill('available');
  await rows.nth(0).locator('input[placeholder]').blur();
  assert.equal(await rows.nth(0).locator('input[type="checkbox"]').isChecked(), true);
  await rows.nth(1).locator('input[placeholder]').fill('cannot-bypass');
  await rows.nth(1).locator('input[placeholder]').blur();
  assert.equal(await rows.nth(1).locator('input[type="checkbox"]').isDisabled(), true);
  await page.locator('#batch-verify').click();
  assert.match(await rows.nth(0).textContent(), /验证成功/);
  assert.deepEqual(await page.evaluate(() => window.__authState.queries), [{ name: 'available', commit: false }]);
  assert.deepEqual(errors, []);
  console.log('Wizard DOM regression passed: late cancellation, method switch, terminal retry, cancellation failure, name recovery and credential duplicate protection.');
} finally { await browser.close(); await server.close(); }
