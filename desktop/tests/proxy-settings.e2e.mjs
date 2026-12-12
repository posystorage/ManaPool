import assert from 'node:assert/strict';
import { mkdir, mkdtempDisposable } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';
import { createServer } from 'vite';

// Run from desktop with node tests/proxy-settings.e2e.mjs.
// AQM_TEST_WORKSPACE can point a staged build back to the project's workspace.
const appRoot = fileURLToPath(new URL('../', import.meta.url));
const workspace = resolve(process.env.AQM_TEST_WORKSPACE ?? join(appRoot, '../workspace'));
const temp = join(workspace, 'tmp');
await mkdir(temp, { recursive: true });
await using run = await mkdtempDisposable(join(temp, 'proxy-settings-'));
Object.assign(process.env, { TEMP: run.path, TMP: run.path, TMPDIR: run.path });

const server = await createServer({
  root: appRoot,
  configFile: false,
  cacheDir: join(run.path, 'vite'),
  optimizeDeps: { noDiscovery: true, include: [] },
  server: { host: '127.0.0.1', port: 0, strictPort: true, hmr: false, watch: null },
});
let browser;
try {
  await server.listen();
  const origin = `http://127.0.0.1:${server.httpServer.address().port}`;
  browser = await chromium.launchPersistentContext(join(run.path, 'browser'), {
    channel: process.env.AQM_BROWSER ?? 'msedge',
    headless: true,
    viewport: { width: 1024, height: 720 },
    args: ['--disable-background-networking', '--disable-component-update'],
  });
  await browser.route('**/*', route => route.request().url().startsWith(origin + '/') ? route.continue() : route.abort());
  const page = browser.pages()[0] ?? await browser.newPage();
  const pageErrors = [];
  page.on('pageerror', error => pageErrors.push(error.stack ?? error.message));

  // The production page sees only synthetic Tauri replies. No service, vault or device is contacted.
  await page.addInitScript(() => {
    const desktopProxy = {
      protocol: 'https', host: '127.0.0.1', port: 8888, username: 'test-user',
      enabled: true, otherHttp: false, hasPassword: true, revision: 'fixture-0',
    };
    let desktopVersion = 0;
    const changeDesktop = config => Object.assign(desktopProxy, config, { revision: `fixture-${++desktopVersion}` });
    const deviceProxy = {
      revision: 0, enabled: false, other_http: false, scheme: null, host: '', port: 0,
      has_credentials: false, username: '',
    };
    const deviceId = 'AQM-123456789ABC';
    const path = 'fixture-usb';
    const fixture = window.proxyFixture = {
      desktopProxy, changeDesktop, deviceProxy, writes: [], reads: 0, changeOnReadback: false, unexpected: [],
    };
    const ok = result => ({ ok: true, result });
    const view = () => ok({ proxy: { ...deviceProxy } });
    const write = body => {
      if (deviceProxy.revision !== body.expected_revision) return { ok: false, error: 'REVISION_CONFLICT' };
      deviceProxy.revision++;
      deviceProxy.enabled = body.enabled ?? deviceProxy.enabled;
      deviceProxy.other_http = body.other_http ?? deviceProxy.other_http;
      for (const key of ['scheme', 'host', 'port']) deviceProxy[key] = body[key];
      if (body.credential_action === 'replace') {
        deviceProxy.username = body.username;
        deviceProxy.has_credentials = true;
      } else if (body.credential_action === 'clear') {
        deviceProxy.username = '';
        deviceProxy.has_credentials = false;
      }
      return view();
    };
    window.__TAURI_INTERNALS__ = {
      async invoke(command, args = {}) {
        switch (command) {
          case 'desktop_proxy_get':
            return { ...desktopProxy };
          case 'desktop_proxy_set': {
            const { password, ...config } = args.config;
            fixture.writes.push({ command, args });
            if (args.expectedRevision !== desktopProxy.revision) throw 'PROXY_DESKTOP_REVISION_CONFLICT';
            changeDesktop({ ...config, ...(password === undefined ? {} : { hasPassword: !!password }) });
            return { ...desktopProxy };
          }
          case 'devices':
            return [{ path, serial: deviceId, name: 'Fixture' }];
          case 'device_proxy_copy_desktop':
            fixture.writes.push({ command, args });
            if (args.sourceRevision !== desktopProxy.revision) throw 'PROXY_SOURCE_CHANGED';
            return write(args.body);
          case 'device_request': {
            switch (args.request.op) {
              case 'hello':
                return ok({
                  protocol: 3, device_id: deviceId,
                  capabilities: { records: true, desktop_session: true, query_proxy: true },
                });
              case 'account.list':
                return ok({ accounts: [] });
              case 'desktop.connect':
              case 'desktop.presence':
              case 'desktop.disconnect':
                return ok({});
              case 'proxy.get':
                fixture.reads++;
                if (fixture.reads === 1) return new Promise(resolve => { fixture.resume = () => resolve(view()); });
                if (fixture.proxyRecovery) return { ok: false, error: 'PROXY_STORAGE_RECOVERY_REQUIRED' };
                if (fixture.changeOnReadback) {
                  fixture.changeOnReadback = false;
                  deviceProxy.revision++;
                  deviceProxy.enabled = !deviceProxy.enabled;
                }
                return view();
              case 'proxy.put':
                fixture.writes.push({ command, args });
                return write(args.request);
              case 'proxy.reset': {
                fixture.writes.push({ command, args });
                if (args.request.device_id !== deviceId || args.request.confirm !== true) {
                  return { ok: false, error: 'DEVICE_ID_MISMATCH' };
                }
                if (!fixture.proxyRecovery) return { ok: false, error: 'PROXY_RECOVERY_NOT_REQUIRED' };
                if (fixture.rejectProxyReset) return { ok: false, error: 'PROXY_STORAGE_ERROR' };
                fixture.proxyRecovery = false;
                Object.assign(deviceProxy, {
                  revision: 1073741825, enabled: false, other_http: false,
                  scheme: null, host: '', port: 0, has_credentials: false, username: '',
                });
                return view();
              }
            }
            break;
          }
          case 'account_list':
          case 'oauth_profiles':
          case 'templates_migrate_v3':
          case 'lan_discover':
          case 'rom_boot_devices':
            return [];
          case 'desktop_auto_refresh_allowed':
            return false;
        }
        fixture.unexpected.push(args.request?.op ?? command);
        throw Error('Unexpected synthetic IPC');
      },
    };
  });

  await page.goto(origin);
  await page.locator('#app:not([inert])').waitFor();
  await page.locator('[data-page="settings"]').click();
  const desktop = page.locator('[data-proxy-desktop]');
  const device = page.locator('[data-proxy-device]');
  const copy = device.locator('[data-copy]');
  const save = device.locator('[data-save]');
  const deviceStatus = text => device.locator('[data-status]').filter({ hasText: text }).waitFor();
  const saveDesktop = async () => {
    await desktop.locator('[data-save]').click();
    await desktop.locator('[data-status]').filter({ hasText: '上位机代理已保存' }).waitFor();
  };
  const takeWrites = () => page.evaluate(() => window.proxyFixture.writes.splice(0));
  const takeWrite = async (command) => {
    const writes = await takeWrites();
    assert.equal(writes.length, 1);
    assert.equal(writes[0].command, command);
    return writes[0].args;
  };
  const readCount = () => page.evaluate(() => window.proxyFixture.reads);

  await desktop.locator('[data-status]').filter({ hasText: '上位机代理已启用' }).waitFor();
  await page.waitForFunction(() => !!window.proxyFixture.resume);
  assert.equal(await page.locator('#app').evaluate(element => element.inert), false);
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-page="settings"]').click();
  await page.evaluate(() => window.proxyFixture.resume());
  await deviceStatus('设备代理已关闭');
  const initialReads = await readCount();
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-page="settings"]').click();
  await deviceStatus('设备代理已关闭');
  assert.equal(await readCount(), initialReads, '切换页面不应强制重读同一连接的代理设置');
  assert(await copy.isDisabled());
  assert.match(await device.locator('[data-copy-note]').textContent(), /HTTPS/);
  assert.equal(await desktop.locator('[data-password]').inputValue(), '');
  await desktop.locator('[data-protocol]').selectOption('socks5');
  await desktop.locator('[data-other]').check();
  await saveDesktop();
  const { config: retained, expectedRevision } = await takeWrite('desktop_proxy_set');
  assert.equal(expectedRevision, 'fixture-0');
  assert.equal('password' in retained, false);
  assert.equal(retained.otherHttp, true);
  await desktop.locator('[data-protocol]').selectOption('https');
  assert(await copy.isDisabled());
  assert.match(await device.locator('[data-copy-note]').textContent(), /保存或取消/);
  await desktop.locator('[data-cancel]').click();

  await copy.click();
  assert.equal(await device.locator('[data-host]').inputValue(), '127.0.0.1');
  assert.equal(await device.locator('[data-username]').inputValue(), 'test-user');
  assert.equal(await device.locator('[data-password]').inputValue(), '');
  assert.equal(await device.locator('[data-enabled]').isChecked(), false);
  assert.equal(await device.locator('[data-other]').isChecked(), false);
  assert(await save.isDisabled());
  assert(await device.locator('[data-address-note]').isVisible());
  assert.deepEqual(await takeWrites(), []);
  await device.locator('[data-host]').fill('192.0.2.3');
  await desktop.locator('[data-password]').fill('unsaved-test-password');
  assert(await save.isDisabled());
  assert(await copy.isDisabled());
  await desktop.locator('[data-cancel]').click();
  const readsBeforeSave = await readCount();
  await save.click();
  await deviceStatus('已保存并回读核验');
  assert.deepEqual(await takeWrite('device_proxy_copy_desktop'), {
    path: 'fixture-usb', expectedDeviceId: 'AQM-123456789ABC',
    body: {
      op: 'proxy.put', expected_revision: 0, scheme: 'socks5', host: '192.0.2.3', port: 8888,
      credential_action: 'replace', username: 'test-user',
    },
    source: { protocol: 'socks5', host: '127.0.0.1', port: 8888, username: 'test-user' },
    sourceRevision: 'fixture-1',
  });
  assert.equal(await readCount(), readsBeforeSave + 1);

  await device.locator('[data-enabled]').check();
  await device.locator('[data-other]').check();
  await save.click();
  await deviceStatus('已保存并回读核验。设备代理已启用');
  assert.deepEqual(await takeWrite('device_request'), {
    path: 'fixture-usb', expectedDeviceId: 'AQM-123456789ABC',
    request: {
      op: 'proxy.put', expected_revision: 1, enabled: true, other_http: true,
      scheme: 'socks5', host: '192.0.2.3', port: 8888, credential_action: 'keep',
    },
  });

  // A device-side edit between read and write invalidates the revision.
  await page.evaluate(() => { window.proxyFixture.deviceProxy.revision++; });
  await device.locator('[data-clear]').check();
  await save.click();
  await deviceStatus('设备代理已在别处修改');
  const rejected = (await takeWrite('device_request')).request;
  assert.equal(rejected.expected_revision, 2);
  assert.equal(await page.evaluate(() => window.proxyFixture.deviceProxy.has_credentials), true);
  assert(await save.isDisabled());
  await device.locator('[data-reload]').click();
  await deviceStatus('设备代理已启用');
  await device.locator('[data-clear]').check();
  await save.click();
  await deviceStatus('已保存并回读核验');
  const cleared = (await takeWrite('device_request')).request;
  assert.equal(cleared.expected_revision, 3);
  assert.equal(cleared.credential_action, 'clear');
  assert.equal('password' in cleared, false);
  assert.equal('username' in cleared, false);

  await desktop.locator('[data-clear]').check();
  await saveDesktop();
  const { config: clearedDesktop } = await takeWrite('desktop_proxy_set');
  assert.equal(clearedDesktop.password, '');
  assert.equal(clearedDesktop.username, '');

  await device.locator('[data-username]').fill('test-user ');
  await device.locator('[data-password]').fill('test-password');
  await save.click();
  await deviceStatus('已保存并回读核验');
  const manual = (await takeWrite('device_request')).request;
  assert.equal(manual.username, 'test-user ');
  assert.equal(manual.password, 'test-password');
  assert.equal(await device.locator('[data-password]').inputValue(), '');

  // Updating the desktop password invalidates a device draft that referenced it.
  await desktop.locator('[data-username]').fill('desktop-user');
  await desktop.locator('[data-password]').fill('old-source-password');
  await saveDesktop();
  await takeWrite('desktop_proxy_set');
  await copy.click();
  await device.locator('[data-host]').fill('192.0.2.4');
  await desktop.locator('[data-password]').fill('new-source-password');
  await saveDesktop();
  await takeWrite('desktop_proxy_set');
  await device.locator('[data-copy-note]').filter({ hasText: '上位机代理设置已变化' }).waitFor();
  assert(await save.isDisabled());
  await device.locator('[data-password]').fill('manual-device-password');
  await save.click();
  await deviceStatus('已保存并回读核验');
  const replacement = (await takeWrite('device_request')).request;
  assert.equal(replacement.password, 'manual-device-password');
  assert.equal('enabled' in replacement, false);
  assert.equal('other_http' in replacement, false);

  // The write acknowledgement alone cannot confirm success if the device changes before readback.
  await page.evaluate(() => { window.proxyFixture.changeOnReadback = true; });
  await device.locator('[data-port]').fill('8889');
  await save.click();
  await deviceStatus('设备写入结果未确认');
  await takeWrite('device_request');
  assert(await save.isDisabled());
  await device.locator('[data-reload]').click();
  await deviceStatus('设备代理已关闭');
  assert.equal(await device.locator('[data-port]').inputValue(), '8889');

  // A second instance can rotate the password at the same endpoint.
  await copy.click();
  await device.locator('[data-host]').fill('192.0.2.5');
  const beforeExternalChange = await page.evaluate(() => ({
    desktop: window.proxyFixture.desktopProxy.revision,
    device: window.proxyFixture.deviceProxy.revision,
  }));
  await page.evaluate(() => window.proxyFixture.changeDesktop({ hasPassword: true }));
  await save.click();
  await deviceStatus('上位机代理设置已变化');
  const staleCopy = await takeWrite('device_proxy_copy_desktop');
  assert.equal(staleCopy.sourceRevision, beforeExternalChange.desktop);
  assert.equal(await page.evaluate(() => window.proxyFixture.deviceProxy.revision), beforeExternalChange.device);
  assert(await copy.isDisabled());
  assert(await save.isDisabled());
  await desktop.locator('[data-retry]').click();
  await desktop.locator('[data-status]').filter({ hasText: '上位机代理已启用' }).waitFor();
  assert(await copy.isEnabled());
  assert(await save.isDisabled());

  // An older desktop form cannot reapply its endpoint or inherit a newer password.
  await desktop.locator('[data-other]').uncheck();
  await page.evaluate(() => window.proxyFixture.changeDesktop({ host: '192.0.2.6' }));
  await desktop.locator('[data-save]').click();
  await desktop.locator('[data-status]').filter({ hasText: '上位机代理已在别处修改' }).waitFor();
  assert.equal((await takeWrite('desktop_proxy_set')).config.host, '127.0.0.1');
  assert.equal(await page.evaluate(() => window.proxyFixture.desktopProxy.host), '192.0.2.6');
  assert(await desktop.locator('[data-save]').isDisabled());
  await desktop.locator('[data-retry]').click();
  await desktop.locator('[data-status]').filter({ hasText: '上位机代理已启用' }).waitFor();
  assert.equal(await desktop.locator('[data-host]').inputValue(), '192.0.2.6');

  // Recovery needs explicit confirmation, retries a read, and accepts only durable readback.
  const reloadProxy = device.locator('[data-reload]');
  const resetProxy = device.locator('[data-reset-proxy]');
  await page.evaluate(() => { window.proxyFixture.proxyRecovery = true; });
  await reloadProxy.click();
  await deviceStatus('设备代理设置缺失或损坏');
  assert(await save.isDisabled());
  await resetProxy.click();
  assert.equal(await resetProxy.textContent(), '确认清空并关闭代理');
  assert.deepEqual(await takeWrites(), []);
  await device.locator('[data-cancel-reset]').click();
  assert.equal(await resetProxy.textContent(), '重置设备代理');
  await page.evaluate(() => { window.proxyFixture.proxyRecovery = false; });
  await reloadProxy.click();
  await deviceStatus('设备代理已关闭');
  await resetProxy.waitFor({ state: 'hidden' });
  await page.evaluate(() => {
    window.proxyFixture.proxyRecovery = true;
    window.proxyFixture.rejectProxyReset = true;
  });
  await reloadProxy.click();
  await deviceStatus('设备代理设置缺失或损坏');
  await resetProxy.click();
  await resetProxy.click();
  await deviceStatus('无法读写已保存的代理设置');
  await takeWrite('device_request');
  assert(await save.isDisabled());
  await page.evaluate(() => { window.proxyFixture.rejectProxyReset = false; });
  await resetProxy.click();
  await resetProxy.click();
  await deviceStatus('设备代理已清空并关闭');
  assert.deepEqual(await takeWrite('device_request'), {
    path: 'fixture-usb', expectedDeviceId: 'AQM-123456789ABC',
    request: { op: 'proxy.reset', device_id: 'AQM-123456789ABC', confirm: true },
  });
  assert.equal(await device.locator('[data-host]').inputValue(), '');
  assert.equal(await device.locator('[data-password]').inputValue(), '');
  await resetProxy.waitFor({ state: 'hidden' });

  assert.deepEqual(await page.evaluate(() => window.proxyFixture.unexpected), []);
  assert.deepEqual(pageErrors, []);
  console.log('Proxy settings browser regressions passed.');
} finally {
  try {
    await browser?.close();
  } finally {
    await server.close();
  }
}
