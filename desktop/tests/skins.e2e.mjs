import assert from 'node:assert/strict';
import { mkdir } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { chromium } from 'playwright-core';
import { preview } from 'vite';
import { createTestServer } from './test-server.mjs';

const workspace = resolve(process.env.AQM_TEST_WORKSPACE ?? '../workspace');
const output = resolve(process.env.AQM_TEST_OUTPUT ?? join(workspace, 'test-results'), 'skins');
const temp = join(workspace, 'tmp');
await mkdir(temp, { recursive: true });
await mkdir(output, { recursive: true });
Object.assign(process.env, { TEMP: temp, TMP: temp, TMPDIR: temp });

// Synthetic examples for the production UI and README screenshots.
const skins = ['tide', 'glacier', 'orbit', 'dawn', 'radar', 'mint'];
const now = Date.parse('2026-12-12T08:42:18+08:00') / 1000;
const device = { device_id: 'AQM-123456789ABC', host: '192.168.1.36' };
const quota = (tag, label, value, minutes, pool) => ({
  tag, label, value, remaining_percent: value, unit: '%', pool,
  window: tag.endsWith('5h') ? '5h' : /week(ly)?$/.test(tag) ? 'week' : undefined,
  reset_at: minutes && now + minutes * 60,
});
const examples = [
  ['deepseek', '工作室 API', '', ['total_balance', 'granted_balance', 'topped_up_balance'].map((key, i) => ({
    tag: 'balance.CNY.' + key, label: key, value: [128.64, 32.16, 96.48][i], unit: 'CNY',
  }))],
  ['antigravity', 'orbit@example.com', 'PRO', ['gemini-5h', 'gemini-weekly', '3p-5h', '3p-weekly'].map((pool, i) =>
    quota('quota.' + pool, pool, [91.2, 48.8, 100, 50][i], [147, 2868, 212, 6360][i], pool))],
  ['codex', 'dev@example.com', 'PRO100', [quota('general.5h', '5 小时', 82, 193), quota('general.week', '本周', 36, 3130)]],
  ['claude', 'studio@example.com', 'MAX', [quota('five_hour', '5 小时', 68, 85), quota('seven_day', '本周', 9, 1860)]],
  ['kimi-code', '研发团队', 'PRO', [
    ['订阅额度', 61, 23598], ['5 小时额度', 84, 128, 18000],
    ['1 天额度', 42, 918, 86400], ['每周额度', 76, 5238, 604800],
  ].map(([label, value, minutes, seconds]) => {
    const tag = seconds ? 'window.' + seconds : 'usage';
    return {
      ...quota(tag, label, value, minutes, tag), period_seconds: seconds, window: seconds && seconds + 's',
      reset_at: new Date((now + minutes * 60) * 1000).toISOString(),
    };
  })],
  ['copilot', 'mira-labs', 'PRO', [quota('chat', '对话请求', 96), quota('premium_interactions', '高级请求', 73, 5280)]],
];
const accounts = examples.map(([provider, account_name], i) => ({
  id: 'acc_skins_' + i, provider, account_name, remark: '', enabled: true, deploy_enabled: i < 4,
}));
const drafts = Object.fromEntries(examples.map(([, , plan, metrics], i) => [accounts[i].id, {
  script: '-- synthetic', hosts: 'example.test', metrics, subscription: { plan }, queriedAt: now - 6 * i,
  source: [1, 3].includes(i) ? 'device' : 'desktop_live', queryState: 'success', status: 'ok',
}]));

function installFixture({ accounts, drafts, device }) {
  window.isTauri = true;
  window.captionFixture = { calls: [], maximized: false };
  if (!localStorage.getItem('aqm.account-drafts')) localStorage.setItem('aqm.account-drafts', JSON.stringify(drafts));
  // Let the production monitor discover one paired board in wide captures.
  // The smaller window starts a new session with no discoverable devices.
  const online = sessionStorage.getItem('fixture-offline') === null;
  const remote = accounts.filter(a => drafts[a.id].source === 'device').map(a => ({ ...a, revision: 1 }));
  const ok = result => ({ ok: true, result });
  function unexpected(command) {
    // Report even if the application catches the rejected IPC or the test reloads the page.
    console.error('Unexpected IPC: ' + command);
    throw Error('Unexpected IPC: ' + command);
  }
  function lan({ deviceId, host, request }) {
    if (!online || deviceId !== device.device_id || host !== device.host) unexpected('LAN target');
    switch (request.op) {
      case 'hello':
        return ok({
          protocol: 3, device_id: deviceId, name: 'ManaPool S3', max_accounts: 16,
          capabilities: {
            records: true, desktop_session: true, account_registry: true, dual_card_layout: true,
            account_display_privacy: true, card_layout_v3: true, card_metric_visibility: true,
            large_card_layout: true, card_date_time_colon: true, deferred_bundle_activation: true,
            query_runtime: true, display_settings: true, query_proxy: true,
            credential_backup: true, credential_reclaim: true,
          },
        });
      case 'desktop.connect':
      case 'desktop.disconnect':
      case 'desktop.presence': return ok({});
      case 'account.list': return ok({ accounts: remote });
      case 'display.get':
        return ok({ revision: 1, value: { order: remote.map(a => a.id), home_left: remote[0].id, home_right: remote[1].id } });
      case 'cards.get': return ok({ revision: 0, value: null });
      case 'record.get':
        if (request.kind === 'credentials') return ok({ revision: 1, has_refresh_token: true });
        if (request.kind === 'bundle') return ok({ revision: 1, value: {
          runtime_abi: 2, script: drafts[request.id].script, hosts: ['example.test'], interval_seconds: 300,
        } });
        return unexpected(request.kind);
      case 'proxy.get':
        return ok({ proxy: { revision: 0, enabled: false, scheme: null, host: '', port: 0,
          username: '', has_credentials: false, other_http: false } });
      default: return unexpected(request.op);
    }
  }
  window.__TAURI_INTERNALS__ = {
    metadata: { currentWindow: { label: 'main' } },
    async invoke(command, args) {
      switch (command) {
        case 'plugin:window|is_maximized': return window.captionFixture.maximized;
        case 'plugin:window|toggle_maximize':
          window.captionFixture.maximized = !window.captionFixture.maximized;
          window.dispatchEvent(new Event('resize'));
          return;
        case 'plugin:window|minimize':
        case 'plugin:window|close':
          window.captionFixture.calls.push([command, args.label]);
          return;
        case 'account_list': return accounts;
        case 'desktop_auto_refresh_allowed': return online;
        case 'lan_discover': return online ? [device] : [];
        case 'lan_request': return lan(args);
        case 'credential_sync_backup': return;
        case 'desktop_proxy_get':
          return { enabled: false, protocol: 'http', host: '', port: 0, username: '', otherHttp: false, hasPassword: false, revision: 'fixture' };
        case 'credential_status': {
          const provider = accounts.find(a => a.id === args.account)?.provider;
          if (drafts[args.account]?.source === 'device') return {
            owner: 'device', device_id: device.device_id, device_refresh_bound: true,
            has_access_token: true, expires_at: drafts[args.account].queriedAt + 3600, backup_count: 2, backup_revision: 2,
          };
          if (['deepseek', 'kimi-code'].includes(provider)) return { owner: 'desktop', has_api_key: true };
          return { owner: 'desktop', has_access_token: true, has_refresh_token: provider !== 'copilot' };
        }
        case 'credential_import_cancel': return;
        case 'credential_import_pending':
        case 'oauth_profiles':
        case 'templates_migrate_v3':
        case 'devices':
        case 'rom_boot_devices': return [];
        case 'render_card': {
          const { width, height } = args.layout;
          return { width, height, encoding: 'mono1-msb-black-hex', pixels: 'a5'.repeat(Math.ceil(width * height / 8)) };
        }
        default: return unexpected(command);
      }
    },
  };
}

const errors = [];
// Pass --built after npm run build to exercise the exact assets bundled by Tauri.
const server = process.argv.includes('--built')
  ? await preview({ preview: { host: '127.0.0.1', port: 0 } })
  : await createTestServer();
const origin = `http://127.0.0.1:${server.httpServer.address().port}`;
let browser;
try {
  browser = await chromium.launch({
    channel: process.env.AQM_BROWSER ?? 'msedge', headless: true,
    args: ['--disable-background-networking', '--disable-component-update'],
  });
  const page = await browser.newPage({
    viewport: { width: 1440, height: 910 }, reducedMotion: 'reduce', timezoneId: 'Asia/Singapore', serviceWorkers: 'block',
  });
  page.setDefaultTimeout(6000);
  page.on('pageerror', e => errors.push(e.message));
  page.on('console', m => { if (m.text().startsWith('Unexpected IPC:')) errors.push(m.text()); });
  await page.context().route('**/*', route => {
    if (new URL(route.request().url()).origin === origin) return route.continue();
    errors.push('Blocked external request');
    return route.abort();
  });
  await page.clock.setFixedTime(now * 1000);
  await page.addInitScript(installFixture, { accounts, drafts, device });
  const cards = page.locator('#dashboard-cards .dashboard-card');
  const picker = page.locator('#skin-picker button[data-skin]');
  const art = page.locator('#art-toggle');
  const compact = page.locator('#compact-toggle');
  const storedDrafts = () => page.evaluate(() => localStorage.getItem('aqm.account-drafts'));
  async function ready() {
    await page.locator('#app:not([inert])').waitFor();
    await cards.last().waitFor();
    assert.equal(await cards.count(), accounts.length);
    for (const action of ['minimize', 'maximize', 'close']) {
      await page.locator('#window-' + action).waitFor();
    }
  }
  async function visit(name) {
    await page.locator(`[data-page="${name}"]`).click();
    await page.locator(`[data-page-view="${name}"]:visible`).waitFor();
  }
  async function selected(id) {
    assert.equal(await page.locator('html').getAttribute('data-skin'), id);
    assert.equal(await page.locator('#skin-picker [aria-pressed="true"]').getAttribute('data-skin'), id);
    assert.equal(await page.locator('header [data-choice][aria-pressed="true"]').getAttribute('data-choice'), id);
  }
  async function capture(name) {
    const label = name + '-' + page.viewportSize().width;
    await page.mouse.move(0, 0);
    await page.evaluate(async () => {
      document.activeElement.blur();
      document.querySelector('.workspace').scrollTop = 0;
      await document.fonts.ready;
    });
    await page.screenshot({ path: join(output, label + '.png'), animations: 'disabled', caret: 'hide' });
    const overflow = await page.evaluate(() => {
      const nodes = document.querySelectorAll([
        'html', 'body', 'header', '.workspace', '.studio-navigation', '#nav-location', '[data-page-view]',
        '.dashboard-card', '.dashboard-provider', '.dashboard-brand', '.dashboard-account-name', '.dashboard-quota-family-title',
        '.dashboard-metric-label', '.dashboard-metric-value', '.dashboard-metric-reset', '.dashboard-updated',
        '#skin-picker', '.sample-name', '#accounts button', '#accounts small', '.account-list-badges', 'dialog[open]',
      ].join(','));
      return [...nodes].filter(n => n.clientWidth && n.scrollWidth > n.clientWidth + 2)
        .map(n => [n.id || n.className || n.tagName, n.scrollWidth - n.clientWidth]);
    });
    if (overflow.length) errors.push({ label, overflow });
  }

  await page.goto(origin);
  await ready();
  await selected('tide');
  assert.equal(await page.locator('header .aside-note').count(), 0);
  assert.equal(await page.locator('header').getAttribute('data-tauri-drag-region'), 'deep');
  const maximize = page.locator('#window-maximize');
  await maximize.click();
  await page.locator('#window-maximize[aria-label="还原"]').waitFor();
  await maximize.click();
  await page.locator('#window-maximize[aria-label="最大化"]').waitFor();
  await page.evaluate(() => {
    window.captionFixture.maximized = true;
    window.dispatchEvent(new Event('resize'));
  });
  await page.locator('#window-maximize[aria-label="还原"]').waitFor();
  await maximize.click();
  await page.locator('#window-maximize[aria-label="最大化"]').waitFor();
  await page.locator('#window-minimize').click();
  await page.locator('#window-close').click();
  assert.deepEqual(await page.evaluate(() => window.captionFixture.calls), [
    ['plugin:window|minimize', 'main'], ['plugin:window|close', 'main'],
  ]);
  assert.deepEqual(await picker.evaluateAll(buttons => buttons.map(b => b.dataset.skin)), skins);
  const original = await storedDrafts();
  for (const [width, height] of [[1440, 910], [1024, 720]]) {
    await page.setViewportSize({ width, height });
    if (width === 1440) {
      await page.locator('#board-status').filter({ hasText: 'LAN 已连接' }).waitFor();
      const board = page.locator('#board');
      assert(!((await board.evaluate(el => el.outerHTML)).includes(device.device_id)));
      assert(await board.evaluate(el => {
        const center = node => node.getBoundingClientRect().left + node.getBoundingClientRect().width / 2;
        return ['.board-id', '#board-status'].every(selector => Math.abs(center(el.querySelector(selector)) - center(el)) < 1);
      }));
      await board.click();
      await page.locator('[data-page-view="devices"]:visible [data-device-tab="connection"][aria-pressed="true"]').waitFor();
      await page.locator('#nav-back').click();
      await cards.first().waitFor();
      await page.waitForFunction(() => !document.querySelector('#push-accounts').disabled);
    } else {
      await page.evaluate(() => sessionStorage.setItem('fixture-offline', '1'));
      await page.reload();
      await ready();
      await selected('mint');
      assert.equal(await page.locator('#board').getAttribute('data-connected'), 'false');
    }
    const colors = new Set();
    for (const [i, id] of skins.entries()) {
      await visit('settings');
      await picker.nth(i).click();
      await selected(id);
      if (i < 2) await capture('settings-' + id);
      await visit('dashboard');
      await selected(id);
      assert.equal(await cards.locator('.service-icon:visible').count(), accounts.length);
      assert.deepEqual(await cards.locator('.dashboard-account-name').allTextContents(), accounts.map(a => a.account_name));
      assert.deepEqual(await cards.locator('.dashboard-provider em').allTextContents(), ['PRO', 'PRO100', 'MAX', 'PRO', 'PRO']);
      assert.deepEqual(await cards.locator('.dashboard-updated > span:nth-child(2)').allTextContents(),
        ['桌面', '设备', '桌面', '设备', '桌面', '桌面']);
      assert.deepEqual(await cards.first().locator('.dashboard-metric-value').allTextContents(), ['¥128.64', '¥32.16', '¥96.48']);
      assert(await cards.first().locator('.balance-ring').isVisible());
      assert.match(await cards.nth(4).innerText(), /Kimi Code/);
      assert.deepEqual(await cards.nth(4).locator('.dashboard-metric-value').allTextContents(), ['61%', '84%', '42%', '76%']);
      assert.equal(await cards.getByRole('progressbar').count(), 14);
      colors.add(await cards.first().evaluate(n => getComputedStyle(n).backgroundColor));
      await capture(id);
    }
    assert.equal(colors.size, skins.length, 'Every skin has a distinct card background');
    assert.equal(await storedDrafts(), original);
    await visit('accounts');
    await capture('accounts');
    await page.locator('#add-account').click();
    const dialog = page.locator('.account-wizard[open]');
    await dialog.waitFor();
    await capture('wizard-mint');
    const contrast = await dialog.evaluate(el => {
      // Convert computed colors (including color-mix) to sRGB before measuring contrast.
      const ctx = document.createElement('canvas').getContext('2d');
      const luminance = color => {
        ctx.fillStyle = color;
        ctx.fillRect(0, 0, 1, 1);
        const [r, g, b] = Array.from(ctx.getImageData(0, 0, 1, 1).data, n => n / 255)
          .map(v => v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4);
        return .2126 * r + .7152 * g + .0722 * b;
      };
      const background = luminance(getComputedStyle(el).backgroundColor);
      return [...el.querySelectorAll('h2, label, .wizard-hint')].filter(n => n.clientHeight)
        .map(n => (background + .05) / (luminance(getComputedStyle(n).color) + .05));
    });
    if (!contrast.length || contrast.some(ratio => ratio < 4.5)) errors.push({ width, contrast });
    if (width === 1440) {
      await dialog.locator('#wizard-provider').selectOption('kimi-code');
      await dialog.locator('.wizard-hint').filter({ hasText: /API Key/ }).waitFor();
      assert.equal(await dialog.locator('#wizard-provider:enabled').inputValue(), 'kimi-code');
      await capture('wizard-kimi');
    }
    await page.keyboard.press('Escape');
    await dialog.waitFor({ state: 'hidden' });
    await visit('devices');
    if (width === 1440) {
      await page.locator('#v-connect').filter({ hasText: '断开 LAN' }).waitFor();
      assert.equal(await page.locator('#v-ip').inputValue(), device.host);
    }
    await capture('devices');
    await visit('dashboard');
    await cards.nth(1).click();
    await page.locator('#overview-metrics').waitFor();
    if (width === 1440) {
      await page.locator('#overview-device-refresh:enabled').waitFor();
      await page.locator('#push-current-account:enabled').waitFor();
      assert.doesNotMatch(await page.locator('#deployment-note').innerText(), /失败|缺少|请先/);
    }
    await capture('account-detail');
  }

  // Editing an account, navigating and changing appearance must leave unsaved fields intact.
  await page.locator('[data-account-tab="settings"]').click();
  const remark = page.locator('#account-remark');
  await remark.fill('保留未保存备注');
  await page.locator('header [data-choice="radar"]').click();
  await selected('radar');
  assert.equal(await remark.inputValue(), '保留未保存备注');
  await page.locator('#appearance').click();
  assert(await page.locator('#appearance-settings[open]').isVisible());
  await art.uncheck();
  await compact.check();
  await page.locator('#nav-back').click();
  assert.equal(await remark.inputValue(), '保留未保存备注');
  assert(await page.locator('#save-account').isEnabled());
  assert.equal(await storedDrafts(), original);
  await page.reload();
  await ready();
  await selected('radar');
  assert.equal(await storedDrafts(), original);
  assert(await page.locator('#app.compact.no-art').isVisible());
  assert(await page.locator('[data-page-view="dashboard"] .art').isHidden());
  await capture('compact-radar');
  await visit('settings');
  assert(!await art.isChecked());
  assert(await compact.isChecked());
  await art.check();
  await compact.uncheck();
  await picker.nth(3).click();
  await page.reload();
  await ready();
  await selected('dawn');
  assert(await page.locator('[data-page-view="dashboard"] .art svg').isVisible());
  assert.equal(await page.locator('#app.compact, #app.no-art').count(), 0);
  // The desktop theme must not tint or rescale either of the two mono device layouts.
  await cards.nth(1).click();
  await page.locator('[data-account-tab="design"]').click();
  await page.locator('#card.preview-ready').waitFor();
  await page.waitForFunction(() => {
    const companion = document.querySelector('#other-layout-preview');
    return companion.getContext('2d').getImageData(0, 0, 1, 1).data[3] === 255;
  });
  const editorState = () => page.evaluate(() => ({
    images: ['#editor-pixels', '#other-layout-preview'].map(id => {
      const canvas = document.querySelector(id);
      const style = getComputedStyle(canvas);
      return [canvas.toDataURL(), canvas.clientWidth, canvas.clientHeight, style.filter, style.opacity];
    }),
    widgets: [...document.querySelectorAll('#card .hit-overlay')].map(el =>
      [el.dataset.id, el.offsetLeft, el.offsetTop, el.offsetWidth, el.offsetHeight]),
  }));
  const before = await editorState();
  assert(before.widgets.length > 0);
  for (const id of skins) {
    await page.locator('header [data-choice="' + id + '"]').click();
    await selected(id);
    assert.deepEqual(await editorState(), before, 'unchanged device preview and layout in ' + id);
  }
  await page.locator('#appearance').click();
  await picker.nth(5).press('ArrowRight');
  await selected('tide');
  await page.evaluate(() => {
    const write = Storage.prototype.setItem;
    Storage.prototype.setItem = function(key, value) {
      if (key === 'aqm.desktop-appearance') throw new DOMException('full', 'QuotaExceededError');
      write.call(this, key, value);
    };
  });
  await picker.nth(1).click();
  await selected('glacier');
  assert.match(await page.locator('#appearance-status').innerText(), /无法保存/);
  await page.reload();
  await ready();
  await selected('tide');
  assert.deepEqual(errors, []);
  console.log('PASS six desktop skins, metrics, navigation, drafts, saved preferences, storage failure and mono canvas isolation');
} finally {
  await browser?.close();
  await server.close();
}
