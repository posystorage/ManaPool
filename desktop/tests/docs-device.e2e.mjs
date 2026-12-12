import assert from 'node:assert/strict';
import { mkdir, mkdtempDisposable, readFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';

// Run in a staged desktop tree after the frontend build. Only the compiled page
// and its assets are served, never source files or the rest of the workspace.
const dist = fileURLToPath(new URL('../dist/', import.meta.url));
const workspace = resolve(process.env.AQM_TEST_WORKSPACE ?? '../workspace');
const output = resolve(process.env.AQM_TEST_OUTPUT ?? join(workspace, 'test-results'), 'docs-device');
const temp = join(workspace, 'tmp');
await mkdir(temp, { recursive: true });
await mkdir(output, { recursive: true });
await using run = await mkdtempDisposable(join(temp, 'docs-device-'));
Object.assign(process.env, { TEMP: run.path, TMP: run.path, TMPDIR: run.path });

const index = await readFile(join(dist, 'index.html'));
const server = createServer(async (req, res) => {
  if (req.url === '/') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' }).end(index);
    return;
  }
  const asset = /^\/assets\/([\w.-]+\.(js|css))$/.exec(req.url);
  if (asset) {
    try {
      const data = await readFile(join(dist, 'assets', asset[1]));
      res.writeHead(200, { 'Content-Type': asset[2] === 'js' ? 'text/javascript' : 'text/css' }).end(data);
      return;
    } catch { /* Fall through to the same response as any other missing file. */ }
  }
  res.writeHead(404).end();
});

const deviceId = 'AQM-123456789ABC';
const ssid = 'Studio-2.4G';
const ip = '192.168.1.36';
function installFixture({ deviceId, ssid, ip }) {
  window.isTauri = true;
  const accounts = [
    ['codex', '日常开发'], ['deepseek', '工作室 API'],
  ].map(([provider, account_name]) => ({
    id: 'acc_docs_' + provider, account_name, provider, remark: '', enabled: true, deploy_enabled: true,
  }));
  const hello = {
    protocol: 3, device_id: deviceId, max_accounts: 16,
    capabilities: {
      records: true, desktop_session: true, account_registry: true, account_display_privacy: true,
      query_runtime: true, json_select: true, query_proxy: true, dual_card_layout: true,
      large_card_layout: true, card_layout_v3: true, card_metric_visibility: true, card_date_time_colon: true,
      deferred_bundle_activation: true, display_settings: true, credential_backup: true, credential_reclaim: true,
    },
  };
  const ok = result => ({ ok: true, result });
  let scanned = false, connected = false;
  window.__TAURI_INTERNALS__ = {
    metadata: { currentWindow: { label: 'main' } },
    async invoke(command, args = {}) {
      switch (command) {
        case 'plugin:window|is_maximized':
        case 'desktop_auto_refresh_allowed': return false;
        case 'account_list': return accounts;
        case 'templates_migrate_v3':
        case 'credential_import_pending':
        case 'oauth_profiles':
        case 'rom_boot_devices': return [];
        case 'devices': return [{ path: 'docs-usb', serial: deviceId, name: 'ManaPool' }];
        case 'lan_store_pair':
          if (args.deviceId === deviceId && args.key === 'offline-pair-fixture') return;
          break;
        case 'lan_discover': return connected ? [{ device_id: deviceId, host: ip }] : [];
        case 'credential_status':
          return args.account === 'acc_docs_codex'
            ? { owner: 'desktop', has_access_token: true, has_refresh_token: true }
            : { owner: 'desktop', has_api_key: true };
        case 'desktop_proxy_get': return {
          enabled: true, protocol: 'http', host: '127.0.0.1', port: 7890,
          username: '', otherHttp: false, hasPassword: false, revision: 'docs',
        };
        case 'render_card': {
          const { width, height } = args.layout;
          return { width, height, encoding: 'mono1-msb-black-hex', pixels: '00'.repeat(Math.ceil(width * height / 8)) };
        }
        case 'device_request':
          switch (args.request.op) {
            case 'hello': return ok(hello);
            case 'lan.pair': return ok({ device_id: deviceId, key: 'offline-pair-fixture' });
            case 'desktop.connect':
            case 'desktop.disconnect':
            case 'desktop.presence': return ok({});
            case 'account.list': return ok({ accounts: [] });
            case 'display.get': return ok({ revision: 0, value: { order: [], home_left: null, home_right: null } });
            case 'wifi.scan':
              scanned = true;
              return ok({ accepted: true });
            case 'wifi.connect':
              connected = scanned && args.request.ssid === ssid;
              return ok({ accepted: connected });
            case 'wifi.status': return ok({
              state: connected ? 'connected' : 'unconfigured', saved: connected, portal_active: false,
              scan_busy: false, scan_state: scanned ? 'done' : 'idle', connect_pending: false, wired_candidate: false,
              ssid: connected ? ssid : '', ip: connected ? ip : '', message: '',
              networks: scanned ? [{ ssid, rssi: -42, secured: true }] : [],
            });
            case 'proxy.get': return ok({ proxy: {
              revision: 1, enabled: true, other_http: false, scheme: 'http', host: '192.168.1.10', port: 7890,
              has_credentials: false, username: '',
            } });
          }
      }
      // Reject all unmodelled commands, including any attempt to write or transfer data.
      const unexpected = 'Unexpected IPC: ' + (args.request?.op ?? command);
      console.error(unexpected);
      throw Error(unexpected);
    },
  };
}

let browser;
try {
  await new Promise((ready, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', ready);
  });
  const origin = 'http://127.0.0.1:' + server.address().port;
  browser = await chromium.launchPersistentContext(join(run.path, 'browser'), {
    channel: process.env.AQM_BROWSER ?? 'msedge', headless: true, serviceWorkers: 'block',
    viewport: { width: 1440, height: 910 }, reducedMotion: 'reduce', deviceScaleFactor: 1,
    locale: 'zh-CN', timezoneId: 'Asia/Singapore',
    args: ['--disable-background-networking', '--disable-component-update'],
  });
  const errors = [];
  await browser.route('**/*', route => {
    const request = route.request();
    if (request.method() === 'GET' && new URL(request.url()).origin === origin) return route.continue();
    errors.push('Blocked external request or write');
    return route.abort();
  });
  const page = browser.pages()[0] ?? await browser.newPage();
  page.setDefaultTimeout(8000);
  page.on('pageerror', error => errors.push(error.message));
  page.on('console', msg => { if (msg.text().startsWith('Unexpected IPC:')) errors.push(msg.text()); });
  await page.addInitScript(installFixture, { deviceId, ssid, ip });
  await page.goto(origin);
  const capture = async (name, anchor) => {
    await page.mouse.move(0, 0);
    await page.evaluate(async selector => {
      await document.fonts.ready;
      document.activeElement.blur();
      const pane = document.querySelector('.workspace');
      const target = document.querySelector(selector);
      pane.scrollTop += target.getBoundingClientRect().top - pane.getBoundingClientRect().top - 18;
    }, anchor);
    assert.deepEqual(errors, []);
    await page.screenshot({ path: join(output, name + '.png'), animations: 'disabled', caret: 'hide' });
  };

  await page.locator('#app:not([inert])').waitFor();
  await page.locator('#window-controls #window-maximize').waitFor();
  await page.locator('[data-page="devices"]').click();
  await page.locator('#device-connection-summary').getByText('HID 已连接 · ' + deviceId).waitFor();
  const wifi = page.locator('.studio-wifi-box');
  await wifi.getByText('尚未配置 Wi-Fi').waitFor();
  await wifi.locator('[data-scan]').click();
  await wifi.locator('[data-networks]').selectOption(ssid);
  await capture('usb', '[data-page-view="devices"]');
  await wifi.locator('[data-password]').fill('x'.repeat(12));
  await wifi.locator('[data-connect]').click();
  await wifi.getByText('已连接 · ' + ssid + ' · IP：' + ip).waitFor();
  await page.waitForFunction(ip => document.querySelector('#v-ip').value === ip, ip);
  assert.equal(await wifi.locator('[data-password]').inputValue(), '');
  await capture('wifi', '.studio-wifi-box');
  await page.locator('#v-pair').click();
  await page.locator('#message').filter({ hasText: '配对密钥已存入系统凭据库' }).waitFor();
  await capture('pair', '.studio-wifi-box');
  await page.locator('#message:empty').waitFor({ state: 'attached', timeout: 10000 });

  await page.locator('[data-device-tab="home"]').click();
  await page.locator('#home-left').selectOption('acc_docs_codex');
  await page.locator('#home-right').selectOption('acc_docs_deepseek');
  await page.locator('[data-sync="push"]:enabled').filter({ hasText: '下发已选的 2 个账号' }).waitFor();
  await page.locator('[data-sync="pull"]:enabled').waitFor();
  await capture('home', '[data-page-view="devices"]');
  await page.locator('#device-sync-checks > summary').click();
  await page.locator('[data-preview="push"] summary').click();
  const preview = page.locator('#device-sync-preview');
  assert.doesNotMatch(await preview.innerText(), /预检失败|读取失败/);
  await capture('sync', '[data-page-view="devices"]');

  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-proxy-desktop]').getByText('上位机代理已启用。').waitFor();
  await page.locator('[data-proxy-device]').getByText('设备代理已启用。').waitFor();
  await capture('desktop-proxy', '[data-proxy-desktop]');
  await capture('proxy', '[data-proxy-device]');
  console.log('PASS device guide screenshots from the production build using synthetic IPC');
} finally {
  await browser?.close();
  server.close();
}
