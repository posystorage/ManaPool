import { spawn } from 'node:child_process';
import { chromium } from 'playwright-core';
import { mkdtemp, mkdir, readFile, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { randomUUID, createHash } from 'node:crypto';
import { createServer } from 'node:net';
import assert from 'node:assert/strict';

// Synthetic cached reports exercise the actual installed Tauri UI and native LVGL.
// No credential_import, run_query, pairing, deployment, or firmware calls are made.
const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const output = resolve(process.env.AQM_NATIVE_OUTPUT ?? join(root, 'test-results/redesign-native'));
await mkdir(output, { recursive: true });
const reservation = createServer();
await new Promise((ok, bad) => { reservation.once('error', bad); reservation.listen(0, '127.0.0.1', ok); });
const port = reservation.address().port;
await new Promise(ok => reservation.close(ok));
const profile = await mkdtemp(join(tmpdir(), 'aqm-redesign-native-'));
const executable = resolve(process.env.AQM_DESKTOP_EXE ?? join(root, 'src-tauri/target/release/manapool.exe'));
const child = spawn(executable, [], { cwd: root, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'], env: { ...process.env, AQM_TEST_DISABLE_AUTO_REFRESH: '1',
  WEBVIEW2_USER_DATA_FOLDER: profile, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` } });
let processError;
child.on('error', error => { processError = error; });
let nativeOutput = '';
for (const stream of [child.stdout, child.stderr]) stream?.on('data', bytes => { nativeOutput = (nativeOutput + bytes).slice(-16000); });
const id = () => 'acc_native_' + randomUUID().replaceAll('-', '').slice(0, 28);
const now = Math.floor(Date.now() / 1000);
const metric = (tag, label, value, unit, extra = {}) => ({ tag, label, value, unit, ...extra });
const quota = (tag, label, remaining, pool, window, seconds) => metric(tag, label, remaining, '%', {
  pool, window, period_seconds: seconds, remaining_percent: remaining, reset_at: now + seconds - 170 });
const models = count => Array.from({ length: count }, (_, index) => metric(`model.fixture-${index}`, index < 2 ? 'Gemini 2.5 Pro' : `Model ${String(index + 1).padStart(2, '0')}`, 30 + index % 65, '%', {
  pool: `fixture-${index}`, remaining_percent: 30 + index % 65, reset_at: now + 3000 + index * 60 }));
const balances = (currency = 'CNY', value = 123.45) => [metric(`balance.${currency}.total_balance`, '可用余额', value, currency),
  metric(`balance.${currency}.granted_balance`, '赠送余额', 23.45, currency), metric(`balance.${currency}.topped_up_balance`, '充值余额', value - 23.45, currency)];
const cases = [
  { key: 'deepseek-balance', provider: 'deepseek', name: 'balance.fixture@example.test', plan: '', metrics: balances() },
  { key: 'codex-week-long-email', provider: 'codex', name: 'an.extremely.long.synthetic.account.name.for.sidebar.truncation@example.test', plan: 'plus', metrics: [
    quota('general.primary_window', '通用额度', 76, 'general', 'week', 604800), metric('reset_credits.available_count', '重置卡', 3, '次', { pool: 'reset_credits' }),
    metric('reset_credits.next_expires_at', '最早到期', now + 86400 * 6, 'timestamp', { pool: 'reset_credits' })] },
  { key: 'codex-five-hour-and-week', provider: 'codex', name: 'dual-window.fixture@example.test', plan: 'pro', metrics: [
    quota('general.primary_window', '通用额度', 82, 'general', '5H', 18000), quota('general.secondary_window', '通用额度', 49, 'general', 'week', 604800),
    metric('reset_credits.available_count', '重置卡', 0, '次', { pool: 'reset_credits' })] },
  { key: 'antigravity-four-windows-many-models', provider: 'antigravity', name: 'four-windows.fixture@example.test', plan: 'g1-ultra', metrics: [
    ...['3p-5h', '3p-weekly', 'gemini-5h', 'gemini-weekly'].map((pool, index) => quota(`quota.${pool}`, pool, [68, 44, 91, 73][index], pool, pool.endsWith('5h') ? '5H' : 'week', pool.endsWith('5h') ? 18000 : 604800)),
    metric('credit.FIXTURE', 'AI credits', null, 'credits', { pool: 'credits', status: 'unavailable' }), ...models(24)] },
  { key: 'antigravity-model-fallback', provider: 'antigravity', name: 'no-summary.fixture@example.test', plan: 'g1-pro', metrics: models(24) },
  { key: 'claude-quota', provider: 'claude', name: 'claude.fixture@example.test', plan: 'max', metrics: [quota('five_hour', '五小时额度', 62, 'claude', '5H', 18000), quota('seven_day', '每周额度', 38, 'claude', 'week', 604800)] },
  { key: 'newapi-balance', provider: 'newapi', name: 'newapi.fixture@example.test', plan: '', metrics: balances('USD', 45.67) },
  { key: 'sub2api-balance', provider: 'sub2api', name: 'sub2api.fixture@example.test', plan: '', metrics: balances('USD', 89.01) },
  { key: 'failed-refresh-cache', provider: 'deepseek', name: 'cached.failure.fixture@example.test', plan: '', status: 'HTTP_RATE_LIMITED', metrics: balances('CNY', 88.88) },
].map((test, index) => ({ ...test, account: { id: id(), provider: test.provider, account_name: test.name, remark: `合成验收 · ${['项目余额', '工作账号', '双窗口账号', '日常模型', '模型明细', '写作账号', '开发中转', '团队中转', '失败缓存'][index]}`, enabled: true, deploy_enabled: true } }));
const created = [];
const errors = [], checks = [], shots = [];
let passed = false, failure = null;
let browser, page;
const pause = ms => new Promise(ok => setTimeout(ok, ms));
try {
  let endpoint;
  for (let attempt = 0; attempt < 100; attempt++) {
    if (processError) throw processError;
    if (child.exitCode !== null) throw Error(`Owned test process exited ${child.exitCode}: ${nativeOutput}`);
    try { const response = await fetch(`http://127.0.0.1:${port}/json/version`); if (response.ok) { endpoint = await response.json(); break; } } catch {}
    await pause(300);
  }
  assert(endpoint?.webSocketDebuggerUrl, 'Real WebView2 debug endpoint did not start');
  browser = await chromium.connectOverCDP(endpoint.webSocketDebuggerUrl);
  for (let attempt = 0; attempt < 80; attempt++) {
    page = browser.contexts().flatMap(context => context.pages()).find(candidate => /tauri\.localhost|^tauri:/.test(candidate.url()));
    if (page) break;
    await pause(250);
  }
  assert(page, 'Real release Tauri page not found');
  page.on('pageerror', error => errors.push(error.message));
  await page.locator('#app:not([inert])').waitFor({ timeout: 30000 });
  assert.equal(await page.evaluate(() => typeof window.__TAURI_INTERNALS__?.invoke), 'function');
  const existing = await page.evaluate(() => window.__TAURI_INTERNALS__.invoke('account_list'));
  const existingIds = new Set(existing.map(account => account.id));
  for (const test of cases) {
    assert(!existingIds.has(test.account.id));
    created.push(test.account.id);
    await page.evaluate(account => window.__TAURI_INTERNALS__.invoke('account_save', { account }), test.account);
  }
  const drafts = {};
  for (const test of cases) drafts[test.account.id] = {
    layout: { schema: 'aqm.card/v3', width: 178, height: 138, widgets: [] },
    script: await readFile(join(root, 'providers', test.provider + '.lua'), 'utf8'),
    metrics: test.metrics, autoLayout: true, subscription: { plan: test.plan }, now,
    queryState: test.status ? 'error' : 'idle', error: test.status ? '合成缓存：上次刷新遇到限流' : undefined,
    status: test.status ?? 'ok', updated: new Date((now - (test.status ? 3600 : 25)) * 1000).toISOString(),
  };
  await page.evaluate(({ drafts, accounts }) => {
    localStorage.setItem('aqm.account-drafts', JSON.stringify(drafts));
    localStorage.setItem('aqm.accounts', JSON.stringify(accounts));
    localStorage.setItem('aqm.device-order', JSON.stringify(accounts.map(account => account.id)));
    localStorage.setItem('aqm.home-left', accounts[1].id);
    localStorage.setItem('aqm.home-right', accounts[3].id);
  }, { drafts, accounts: cases.map(test => test.account) });
  await page.reload();
  await page.locator('#app:not([inert])').waitFor({ timeout: 30000 });
  const select = async test => {
    await page.locator('[data-page="accounts"]').click();
    const item = page.locator(`[data-account="${test.account.id}"]`);
    await item.click();
    await page.locator('[data-account-tab="overview"]').click();
    await page.waitForFunction(() => document.querySelector('#overview-metrics')?.textContent.trim().length > 0);
  };
  const screenshot = async (label, fullPage = false) => {
    const filename = label + '.png';
    await page.screenshot({ path: join(output, filename), fullPage });
    shots.push(filename);
  };
  const geometry = async (label, overview = false) => {
    const result = await page.evaluate(() => {
      const candidates = [document.documentElement, document.body, ...document.querySelectorAll('.workspace,[data-account-view="overview"]')];
      return { width: innerWidth, height: innerHeight,
        horizontal: candidates.filter(element => element.getBoundingClientRect().width > 0 && element.scrollWidth > element.clientWidth + 2).map(element => ({ node: element.className || element.tagName, scroll: element.scrollWidth, client: element.clientWidth })),
        overview: (() => { const element = document.querySelector('[data-account-view="overview"]'); return element ? { height: element.getBoundingClientRect().height, text: element.innerText } : null; })() };
    });
    assert.deepEqual(result.horizontal, [], `${label}: horizontal overflow ${JSON.stringify(result.horizontal)}`);
    if (overview) {
      assert(!/\b1[6-9]\d{8}\b/.test(result.overview.text), `${label}: raw timestamp shown to user`);
      assert(!/\d{4}-\d{2}-\d{2}T\d{2}:/.test(result.overview.text), `${label}: raw ISO timestamp shown to user`);
    }
    checks.push({ label, geometry: result });
  };
  for (const viewport of [{ width: 1280, height: 840 }, { width: 1024, height: 720 }]) {
    await page.setViewportSize(viewport);
    for (const test of cases) {
      await select(test);
      await geometry(`${viewport.width}-${test.key}`, true);
      if (test.status) assert.match(await page.locator('#overview-status').textContent(), /刷新失败.*保留已有结果/);
      await screenshot(`${viewport.width}-overview-${test.key}`);
      const details = page.locator('#overview-metrics');
      assert.equal(await details.locator('.overview-detail-row').count(), test.metrics.length, 'All original metric tags must remain visible');
      if (test.provider === 'antigravity') {
        for (const tag of ['model.fixture-0', 'model.fixture-1']) assert.equal(await details.locator(`[data-metric-tag="${tag}"]`).count(), 1, 'Same-label models retain separate identities');
        await screenshot(`${viewport.width}-${test.key}-all-metric-details`, true);
      }
    }
    await page.locator('[data-page="accounts"]').click();
    assert(await page.locator(`[data-account="${cases[1].account.id}"]`).isVisible(), 'Long account remains available in the account list');
    await page.locator('[data-page="devices"]').click();
    assert.equal(await page.locator('#home-left').inputValue(), cases[1].account.id, 'Saved home-left must survive native account hydration');
    assert.equal(await page.locator('#home-right').inputValue(), cases[3].account.id, 'Saved home-right must survive native account hydration');
    assert((await page.locator('#device-account-order .studio-order-row').count()) >= 7);
    await geometry(`${viewport.width}-devices`);
    await screenshot(`${viewport.width}-devices-nine-synthetic-accounts`);
    await page.locator('[data-page="templates"]').click();
    await page.waitForFunction(() => [...document.querySelectorAll('#studio-templates canvas')].some(canvas => {
      if (!canvas.width || !canvas.height) return false;
      const pixels = canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height).data;
      return Array.from(pixels).some((value, index) => index % 4 === 0 && value < 128 && pixels[index + 3] > 0);
    }));
    await geometry(`${viewport.width}-templates`);
    await screenshot(`${viewport.width}-templates-native-thumbnails`);
    await select(cases[1]);
    await page.locator('[data-account-tab="design"]').click();
    await page.waitForFunction(() => document.querySelector('#editor-preview-status')?.textContent.startsWith('共享 LVGL 像素预览'), { timeout: 30000 });
    const pixels = await page.locator('#editor-pixels').evaluate(canvas => ({ width: canvas.width, height: canvas.height,
      black: Array.from(canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height).data).filter((value, index) => index % 4 === 0 && value === 0).length }));
    assert.equal(pixels.width, 186); assert.equal(pixels.height, 211); assert(pixels.black > 50, 'Native LVGL canvas must contain rendered fixture text');
    checks.push({ label: `${viewport.width}-native-editor`, pixels });
    await geometry(`${viewport.width}-design`);
    await screenshot(`${viewport.width}-design-native-pixels`);
    await page.locator('[data-account-tab="settings"]').click();
    await geometry(`${viewport.width}-settings`);
    await screenshot(`${viewport.width}-settings-no-credentials`);
    await page.locator('[data-page="settings"]').click();
    await page.locator('[data-settings-open="logs"]').click();
    await page.evaluate(() => document.dispatchEvent(new CustomEvent('aqm-sync-report', { detail: { device_id: 'SYNTHETIC-NO-DEVICE', direction: 'push', time: Date.now(), items: [{ name: '合成验收示例', status: 'failed', detail: '合成失败记录：未连接硬件；未发起真实设备或账户请求' }] } })));
    await geometry(`${viewport.width}-logs`);
    await screenshot(`${viewport.width}-logs-synthetic-failure`);
  }
  assert.deepEqual(errors, [], 'Release UI must not throw JavaScript errors');
  passed = true;
  console.log(`PASS native redesign: ${shots.length} real-release WebView screenshots; synthetic cache only, native LVGL, 2 viewports; no live account requests`);
} catch (error) {
  failure = String(error?.stack ?? error);
  if (page && !page.isClosed()) { try { await page.screenshot({ path: join(output, 'failure.png'), fullPage: false }); } catch {} }
  throw error;
} finally {
  const cleanup = [];
  for (const accountId of created) {
    try {
      if (!page || page.isClosed()) throw Error('Owned native page unavailable');
      await page.evaluate(id => window.__TAURI_INTERNALS__.invoke('account_delete', { id }), accountId);
      cleanup.push({ id: accountId, removed: true });
    } catch (error) { cleanup.push({ id: accountId, error: String(error) }); process.exitCode = 1; }
  }
  await writeFile(join(output, 'acceptance.json'), JSON.stringify({ schema: 'aqm.native-acceptance/v1', executable, executable_sha256: await readFile(executable).then(bytes => createHash('sha256').update(bytes).digest('hex')).catch(() => null),
    evidence: 'Actual release Tauri WebView2 + native LVGL; synthetic localStorage reports; no live account queries, no credentials and no hardware writes', passed, failure, profile, created_synthetic_ids: created, cleanup, screenshots: shots, checks, page_errors: errors, native_process_log: nativeOutput }, null, 2));
  // Disconnect CDP and terminate only the exact child process started by this runner.
  if (browser) await browser.close().catch(() => {});
  if (child.exitCode === null) child.kill();
}
