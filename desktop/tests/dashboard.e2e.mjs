import assert from 'node:assert/strict';
import { mkdir } from 'node:fs/promises';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const errors = [];
  const page = await browser.newPage();
  page.setDefaultTimeout(5000);
  page.on('pageerror', error => errors.push(error.message));
  await page.route(/^https?:\/\/(?!127\.0\.0\.1:)/, route => route.abort());
  await page.addInitScript(() => {
    const providers = ['deepseek', 'antigravity', 'codex', 'openai-usage', 'claude', 'deepseek', 'codex', 'antigravity',
      'deepseek', 'copilot', 'newapi', 'codex'];
    const accounts = providers.map((provider, i) => ({
      id: 'fixture_' + i, provider, account_name: i === 2 ? 'synthetic'.repeat(16) : '样例账号 ' + (i + 1),
      remark: i === 9 ? '团队 <A>' : '', enabled: true, deploy_enabled: true,
    }));
    const reset = Math.floor(Date.now() / 1000) + 7200;
    const quota = (tag, label) => ({ tag, label, value: 62, remaining_percent: 62, unit: '%', reset_at: reset });
    const data = [
      ['granted_balance', 'topped_up_balance', 'total_balance'].map((key, i) => ({
        tag: 'balance.CNY.' + key, label: key, value: [2, 14, 16][i], unit: 'CNY',
      })),
      ['gemini-argon-wtu-weekly', 'gemini-5h', 'gemini-weekly', '3p-5h', '3p-weekly'].map(pool => ({
        ...quota('quota.' + pool, pool), pool, window: pool.endsWith('5h') ? '5h' : 'week',
      })),
      Array.from({ length: 7 }, (_, i) => quota('general.' + i, '窗口 ' + (i + 1))),
      ['cost.USD', 'completions.input', 'completions.output', 'completions.requests'].map((tag, i) => ({
        tag, label: tag, value: i ? 123456789 : 12, unit: ['USD', 'tokens', 'tokens', '次'][i],
      })),
      Array.from({ length: 7 }, (_, i) => ({ tag: 'count.' + i, label: '请求 ' + i, value: i, unit: '次' })),
      ['USD','CNY'].flatMap(unit => ['granted_balance','topped_up_balance','total_balance'].map((key, i) => ({
        tag: 'balance.' + unit + '.' + key, label: key, value: [2, 18, 20][i], unit,
      }))),
      [quota('general.5h', '5 小时'), quota('general.week', '本周'),
        { tag: 'reset_credits.available_count', label: '重置卡', value: 1, unit: '次' },
        { tag: 'reset_credits.next_expires_at', label: '最近到期', value: reset, unit: 'timestamp' },
        { tag: 'extra', label: '其他', value: 10, unit: '次' }],
      [quota('quota.gemini-argon-wtu-weekly', '旧版额度')],
      [{ tag: 'balance.CNY.total_balance', label: '余额', value: 123456789.1234, unit: 'CNY' }],
      [{ ...quota('chat', '对话请求'), value: 9, remaining_percent: 9 }],
      [{ tag: 'balance.USD.total_balance', label: '余额', value: 0, unit: 'USD' }],
      [],
    ];
    localStorage.setItem('aqm.accounts', JSON.stringify(accounts));
    localStorage.setItem('aqm.account-drafts', JSON.stringify(Object.fromEntries(data.map((metrics, i) => [
      accounts[i].id, { metrics, script: '-- synthetic data', source: 'desktop_live', queriedAt: reset - 7200, queryState: 'success',
        status: i === 1 ? 'METRICS_TRUNCATED' : i === 3 ? 'UTC 本月，含今日未完成数据' : 'ok',
        ...(i === 8 && { source: 'desktop_snapshot' }),
        ...(i === 9 && { source: 'replay', subscription: { plan: 'PRO' } }),
        ...(i === 10 && { source: 'device', queryState: 'error', error: 'HTTP_TIMEOUT' }) },
    ]))));
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  await mkdir('test-results', { recursive: true });
  const card = i => page.locator(`.dashboard-card[data-account-id="fixture_${i}"]`);
  for (const [width, height] of [[1024, 720], [1280, 840]]) {
    await page.setViewportSize({ width, height });
    await page.locator('[data-page="dashboard"]').click();
    await page.locator('.workspace').evaluate(el => { el.scrollTop = 0; });
    await card(0).waitFor();
    assert.equal(await card(0).locator('.dashboard-metric').count(), 3);
    assert.equal(await card(0).locator('.balance-ring circle').last().getAttribute('stroke-dashoffset'), '-12.5');
    assert.match(await card(0).locator('.dashboard-updated').innerText(), /\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\s*桌面/);
    assert.equal(await card(0).locator('.dashboard-metric').first().getAttribute('data-metric-tag'), 'balance.CNY.total_balance');
    const sizes = await card(0).locator('.dashboard-metric-value').evaluateAll(nodes => nodes.map(n => parseFloat(getComputedStyle(n).fontSize)));
    assert(sizes[0] > sizes[1] && sizes[1] === sizes[2]);
    assert.equal(await card(1).locator('.dashboard-quota-family').count(), 2);
    assert.equal(await card(1).getByRole('progressbar').count(), 4);
    assert.doesNotMatch(await card(1).innerText(), /argon|额度汇总优先保留|部分模型明细已省略/i);
    assert.match(await card(1).innerText(), /还有 1 项/);
    assert.equal(await card(2).getByRole('progressbar').count(), 6);
    assert.match(await card(2).innerText(), /还有 1 项/);
    assert.equal(await card(3).locator('.dashboard-status').count(), 0);
    assert.match(await card(3).locator('.dashboard-metric-label').first().getAttribute('title'), /UTC.*尚未结算/);
    assert.equal(await card(4).locator('.dashboard-metric').count(), 4);
    assert.match(await card(4).innerText(), /还有 3 项/);
    assert.deepEqual(await card(5).locator('.dashboard-metric-value').allTextContents(), ['¥20', '¥2', '¥18', '$20']);
    assert.match(await card(5).locator('.dashboard-metric-label').first().innerText(), /总可用余额 · CNY/);
    assert.match(await card(5).locator('.dashboard-metric-label').last().innerText(), /总可用余额 · USD/);
    assert.match(await card(5).innerText(), /还有 2 项/);
    assert.equal(await card(6).locator('.dashboard-metric').count(), 4);
    assert.equal(await card(6).getByRole('progressbar').count(), 2);
    assert.equal(await card(6).locator('.dashboard-full-row').count(), 2);
    assert(await card(6).locator('.dashboard-metric-value').evaluateAll(values => values.every(el => el.scrollWidth <= el.clientWidth)));
    assert.match(await card(6).innerText(), /最近到期/);
    assert.match(await card(7).innerText(), /查看 1 项明细/);
    assert.equal(await card(7).getByRole('progressbar').count(), 0);
    assert.equal(await card(8).locator('.balance-ring, .dashboard-wallet').count(), 0);
    assert.equal(await card(8).locator('.dashboard-metric-value').innerText(), '¥123,456,789.1234');
    assert.match(await card(8).locator('.dashboard-updated').innerText(), /设备保存的电脑快照/);
    assert.equal(await card(9).locator('.dashboard-account-name').innerText(), '团队 <A>');
    assert.equal(await card(9).locator('.dashboard-account-detail').innerText(), '样例账号 10');
    assert.equal(await card(9).locator('.dashboard-provider em').innerText(), 'PRO');
    assert.equal(await card(9).locator('.dashboard-meter.low').getAttribute('aria-valuenow'), '9');
    assert.match(await card(9).locator('.dashboard-updated').innerText(), /离线回放/);
    assert.match(await card(9).locator('.dashboard-status').innerText(), /尚未验证/);
    assert.match(await card(10).locator('.dashboard-status').innerText(), /查询失败.*超时/);
    assert.equal(await card(10).locator('.dashboard-metric-value').innerText(), '$0');
    assert.match(await card(11).locator('.dashboard-empty').innerText(), /尚无可显示指标/);
    assert(await page.locator('.dashboard-card .dashboard-metric-value')
      .evaluateAll(values => values.every(el => el.scrollWidth <= el.clientWidth + 1)));
    const boxes = await page.locator('.dashboard-card').evaluateAll(cards => cards.map(el => {
      const bounds = el.getBoundingClientRect();
      const last = el.querySelector('.dashboard-metric:last-child')?.getBoundingClientRect();
      const face = el.querySelector('.dashboard-card-face').getBoundingClientRect();
      return { y: bounds.y, height: bounds.height, bottom: bounds.bottom, unused: last && face.bottom - last.bottom };
    }));
    assert(boxes[2].height <= 330, JSON.stringify(boxes));
    assert(boxes[0].height === boxes[1].height && boxes[0].unused < 15 && boxes[1].unused < 15, JSON.stringify(boxes));
    if (width === 1280) assert(boxes[5].bottom <= height && boxes[3].height === boxes[5].height, JSON.stringify(boxes));
    if (width === 1024) assert(boxes[3].bottom <= height, JSON.stringify(boxes));
    console.log(`${width} × ${height} second row ends at ${Math.ceil(boxes[width === 1280 ? 5 : 3].bottom)} px`);
    assert(await page.locator('.workspace').evaluate(el => el.scrollWidth <= el.clientWidth));
    await page.screenshot({ path: `test-results/dashboard-${width}.png` });
    await card(6).scrollIntoViewIfNeeded();
    await page.screenshot({ path: `test-results/dashboard-mixed-${width}.png` });
    await card(7).click();
    assert.equal(await page.locator('.antigravity-overview').count(), 0);
    assert.match(await page.locator('.overview-metric-list').innerText(), /旧版额度/);
    await page.locator('[data-page="dashboard"]').click();
    await card(1).click();
    assert.match(await page.locator('#overview-status').innerText(), /额度汇总优先保留.*部分模型明细已省略/);
    assert.equal(await page.locator('#overview-metrics .quota-overview-family').count(), 2);
    assert.equal(await page.locator('.antigravity-overview .overview-detail-row').count(), 4);
    assert.doesNotMatch(await page.locator('.antigravity-overview').innerText(), /argon/i);
    assert.match(await page.locator('.overview-metric-list [data-metric-tag="quota.gemini-argon-wtu-weekly"]').innerText(), /62%/);
    await page.locator('[data-page="dashboard"]').click();
    await card(2).locator('.dashboard-open').press('Enter');
    assert.equal(await page.locator('#overview-metrics .overview-detail-row').count(), 7);
    await page.locator('[data-page="dashboard"]').click();
    await card(3).click();
    assert.equal(await page.locator('#overview-metrics .overview-detail-row').count(), 4);
    assert.match(await page.locator('#overview-note').innerText(), /UTC.*今日数据尚未结算/);
    assert.equal(await page.locator('#overview-status.warning').count(), 0);
    await page.locator('[data-page="devices"]').click();
    await page.locator('[data-device-tab="home"]').click();
    for (const selector of ['#device-sync-target', '[data-sync-connect]', '[data-sync=push]', '[data-sync=pull]']) {
      const box = await page.locator(selector).boundingBox();
      assert(box && box.y >= 0 && box.y + box.height < height, selector);
    }
    await page.locator('[data-page="accounts"]').click();
    await page.locator('#add-account').click();
    await page.locator('#wizard-provider').selectOption('kiro');
    await page.locator('#wizard-next').click();
    const next = await page.locator('#wizard-next').boundingBox();
    assert(next && next.y + next.height < height);
    const dialog = page.locator('.account-wizard[open]');
    assert(await dialog.evaluate(el => el.scrollHeight <= el.clientHeight + 1));
    const contrast = await dialog.evaluate(el => {
      const luminance = color => {
        const [r, g, b] = color.match(/\d+/g).slice(0, 3).map(v => Number(v) / 255)
          .map(v => v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4);
        return .2126 * r + .7152 * g + .0722 * b;
      };
      const background = luminance(getComputedStyle(el).backgroundColor);
      return [...el.querySelectorAll('label, .wizard-hint, #wizard-status, #wizard-service-effective')].map(node =>
        (luminance(getComputedStyle(node).color) + .05) / (background + .05));
    });
    assert(contrast.length >= 4 && contrast.every(value => value >= 4.5), contrast.join(','));
    assert.equal(((await dialog.innerText()).match(/profile_arn/g) ?? []).length, 1);
    await page.screenshot({ path: `test-results/wizard-kiro-${width}.png` });
    await page.keyboard.press('Escape');
    await dialog.waitFor({ state: 'hidden' });
  }
  // Reload as a desktop session with synthetic IPC. Hold the request open to verify exclusion and focus.
  await page.addInitScript(() => {
    window.queries = [];
    window.__TAURI_INTERNALS__ = {
      async invoke(command, args) {
        switch (command) {
          case 'account_list': return JSON.parse(localStorage.getItem('aqm.accounts')).slice(0, 2);
          case 'desktop_auto_refresh_allowed': return false;
          case 'devices':
          case 'lan_discover':
          case 'rom_boot_devices':
          case 'credential_import_pending':
          case 'oauth_profiles':
          case 'templates_migrate_v3': return [];
          case 'credential_status': return { owner: 'desktop', has_access_token: true };
          case 'desktop_proxy_get': return { enabled: false, protocol: 'http', revision: 'fixture' };
          case 'render_card': {
            const { width, height } = args.layout;
            return { width, height, encoding: 'mono1-msb-black-hex', pixels: '00'.repeat(Math.ceil(width * height / 8)) };
          }
          case 'run_query':
            window.queries.push(args.account);
            return new Promise(resolve => { window.finishQuery = resolve; });
          default: throw Error('Unexpected synthetic IPC: ' + command);
        }
      },
    };
  });
  await page.reload();
  await page.locator('#app:not([inert])').waitFor();
  const refresh = card(1).locator('.dashboard-card-refresh');
  const all = page.locator('#dashboard-refresh');
  const queries = () => page.evaluate(() => window.queries);
  const stillOnDashboard = async () => {
    assert(await page.locator('[data-page-view="dashboard"]').isVisible());
    assert.equal(await page.locator('#accounts button.active').getAttribute('data-account'), 'fixture_0');
    assert(await refresh.evaluate(el => el === document.activeElement));
  };
  assert.equal(await page.locator('#dashboard-cards button button').count(), 0);
  assert.match(await refresh.getAttribute('aria-label'), /刷新.*样例账号 2/);
  await refresh.click();
  await stillOnDashboard();
  assert.equal(await refresh.getAttribute('aria-busy'), 'true');
  assert.equal(await card(0).locator('.dashboard-card-refresh').getAttribute('aria-busy'), 'false');
  assert.match(await card(1).innerText(), /正在查询/);
  assert(await all.isDisabled());
  await page.keyboard.press('Enter');
  await card(0).locator('.dashboard-card-refresh').evaluate(button => button.click());
  assert.deepEqual(await queries(), ['fixture_1']);
  await page.evaluate(() => window.finishQuery({ ok: false, error: 'HTTP_TIMEOUT' }));
  await card(1).locator('.dashboard-status.failed').waitFor();
  assert.match(await card(1).innerText(), /查询失败.*超时/);
  assert.match(await card(1).innerText(), /62%/);
  assert(await refresh.isEnabled() && await all.isEnabled());
  await stillOnDashboard();
  await page.keyboard.press('Space');
  assert.deepEqual(await queries(), ['fixture_1', 'fixture_1']);
  await page.evaluate(() => window.finishQuery({ ok: true, data: {
    status: 'METRICS_TRUNCATED',
    metrics: [{ tag: 'quota.gemini-5h', label: '新额度', value: 87, remaining_percent: 87, unit: '%', pool: 'gemini-5h', window: '5h' }],
  } }));
  await card(1).getByText('87%').waitFor();
  assert.equal(await card(1).locator('.dashboard-status').count(), 0);
  assert.equal(await refresh.getAttribute('aria-busy'), 'false');
  assert.equal(await card(0).locator('.dashboard-metric-value').first().innerText(), '¥16');
  await stillOnDashboard();
  await card(1).locator('.dashboard-metric-value').click();
  assert.match(await page.locator('#overview-metrics').innerText(), /87%/);
  assert.match(await page.locator('#overview-status').innerText(), /部分模型明细已省略/);
  assert.deepEqual(await queries(), ['fixture_1', 'fixture_1']);
  assert.deepEqual(errors, []);
  console.log('PASS compact cards, single-account refresh and retry, detail keyboard navigation, sync controls and wizard');
} finally {
  await browser.close();
  await server.close();
}
