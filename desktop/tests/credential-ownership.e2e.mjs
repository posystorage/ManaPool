import assert from 'node:assert/strict';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage();
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.route('**/*', route => new URL(route.request().url()).hostname === '127.0.0.1' ? route.continue() : route.abort());
  await page.addInitScript(() => {
    const deviceId = 'fixture-board', devicePath = 'fixture-hid', account = 'acc_oauth';
    const meta = { id: account, provider: 'codex', account_name: '合成账号', remark: '', enabled: true, deploy_enabled: true };
    const fixture = window.fixture = { calls: [], local: true, remote: true, owner: 'device', backups: 1, failReclaim: false };
    window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
      fixture.calls.push({ command, args });
      if (command === 'account_list') return fixture.local ? [meta] : [];
      if (command === 'account_delete') { fixture.local = false; return; }
      if (command === 'desktop_auto_refresh_allowed') return false;
      if (command === 'devices') return [{ path: devicePath, serial: 'fixture', name: 'Fixture' }];
      if (['templates_migrate_v3', 'templates_read', 'oauth_profiles', 'credential_import_pending'].includes(command)) return [];
      if (command === 'credential_status') return {
        owner: fixture.owner,
        device_id: fixture.owner === 'desktop' ? undefined : deviceId,
        device_refresh_bound: fixture.owner !== 'desktop' && fixture.bound !== false,
        has_access_token: true, has_refresh_token: fixture.owner === 'desktop',
        backup_count: fixture.backups, backup_revision: 7,
      };
      if (command === 'credential_sync_backup') { fixture.backups = 2; return {}; }
      if (command === 'credential_import') throw Error(fixture.importError + ' synthetic-private');
      if (command === 'credential_reclaim') {
        if (fixture.reclaimError) throw Error(fixture.reclaimError + ' synthetic-private');
        fixture.owner = 'desktop';
        return {};
      }
      if (command === 'credential_delete_device') {
        assertDeleteArgs(args);
        if (args.reclaim && fixture.failReclaim) throw Error('QUERY_BUSY');
        fixture.remote = false;
        fixture.owner = args.reclaim ? 'desktop' : 'device_removed';
        return {};
      }
      if (command === 'render_card') {
        const { width, height } = args.layout;
        return { width, height, encoding: 'mono1-msb-black-hex', pixels: '00'.repeat(Math.ceil(width * height / 8)) };
      }
      if (command === 'device_request') {
        const op = args.request.op;
        if (['desktop.connect','desktop.presence','desktop.disconnect'].includes(op)) return { ok:true, result:{} };
        if (op === 'hello') return { ok: true, result: {
          protocol: 3, device_id: deviceId,
          capabilities: { desktop_session: true, records: true, query_runtime: true, credential_backup: true, credential_reclaim: true },
        } };
        if (op === 'account.list') return { ok: true, result: { accounts: fixture.remote ? [{ ...meta, revision: 4 }] : [] } };
        if (op === 'record.get' && args.request.kind === 'credentials') return { ok: true, result: {
          device_id: deviceId, has_refresh_token: fixture.owner !== 'desktop', redacted: true,
        } };
      }
      throw Error('Unexpected fixture IPC: ' + command + ' ' + (args?.request?.op ?? ''));
    } };
    function assertDeleteArgs(args) {
      if (args.account !== account || args.path !== devicePath || args.deviceId !== deviceId || args.accountRevision !== 4)
        throw Error('Fixture delete identity/revision binding missing');
    }
  });
  const url = `http://127.0.0.1:${server.httpServer.address().port}`;
  await page.goto(url);
  await page.locator('[data-account-id="acc_oauth"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  await page.waitForFunction(() => document.querySelector('#settings-auth-summary').textContent.includes('2 份'));
  assert.match(await page.locator('#settings-auth-summary').textContent(), /设备负责续期.*历史续期备份.*备份修订 7/);
  assert.equal(await page.locator('#credential-reclaim').isEnabled(), true);
  const dialog = page.locator('dialog.removal-confirmation[open]');
  const choose = name => dialog.getByRole('button', { name, exact: true }).click();
  const calls = command => page.evaluate(command => window.fixture.calls.filter(item => item.command === command), command);
  const waitIdle = () => page.locator('#app:not([inert])').waitFor();

  await page.locator('#authentication details summary').click();
  const credentials = page.locator('#credentials');
  const input = '{"refresh_token":"synthetic-private"}';
  for (const [code, words] of [
    ['AUTH_REFRESH_OWNED_BY_DEVICE', '先取回续期凭据'],
    ['AUTH_OWNERSHIP_UNVERIFIABLE', '凭据损坏，无法核验续期归属'],
  ]) {
    await page.evaluate(code => { window.fixture.importError = code; }, code);
    await credentials.fill(input);
    await page.locator('#import-auth-json').click();
    const status = page.locator('#auth-json-status', { hasText: words });
    await status.waitFor();
    assert.doesNotMatch(await status.textContent(), /synthetic-private|AUTH_/);
    assert.equal(await credentials.inputValue(), input);
  }
  await credentials.fill('');
  await page.locator('#authentication details summary').click();

  await page.locator('#remove-device-account').click();
  await dialog.waitFor();
  assert.equal(await dialog.locator('input').count(), 0);
  await choose('先取回再删除');
  await choose('取消');
  await waitIdle();
  assert.equal((await calls('credential_reclaim')).length, 0);
  assert.equal((await calls('credential_delete_device')).length, 0);

  await page.evaluate(() => { window.fixture.failReclaim = true; });
  await page.locator('#remove-device-account').click();
  await choose('先取回再删除');
  await choose('确认取回并移除');
  await waitIdle();
  assert.equal(await page.evaluate(() => window.fixture.remote), true);
  assert.match(await page.locator('#message').textContent(), /取回并移除未完成/);
  assert.equal((await calls('credential_delete_device'))[0].args.reclaim, true);

  await page.locator('#remove-device-account').click();
  await choose('不取回，继续删除');
  assert.match(await dialog.locator('p').textContent(), /历史备份可能已经失效.*重新授权/);
  await choose('确认不取回并移除');
  await waitIdle();
  assert.deepEqual((await calls('credential_delete_device')).map(item => item.args.reclaim), [true, false]);
  assert.equal(await page.evaluate(() => window.fixture.remote), false);
  assert.equal(await page.evaluate(() => window.fixture.local), true);
  assert.equal(await page.locator('#account-deploy-enabled').isChecked(), false);
  assert.equal(await page.evaluate(() => localStorage.getItem('aqm.excluded.v1:fixture-board:acc_oauth')), '1');
  assert.equal(await page.evaluate(() => localStorage.getItem('aqm.excluded.v1:other-board:acc_oauth')), null);
  assert.match(await page.locator('#settings-auth-summary').textContent(), /设备续期凭据已移除.*2 份/);
  assert.equal((await calls('device_request')).some(item => item.args.request.op === 'account.delete'), false);

  await page.evaluate(() => {
    window.fixture.owner = 'device';
    window.fixture.remote = true;
    window.fixture.bound = false;
    document.dispatchEvent(new Event('aqm-auth-changed'));
  });
  await page.locator('#credential-reclaim-help', { hasText: '没有此账号的设备移交记录' }).waitFor();
  assert.equal(await page.locator('#credential-reclaim').isDisabled(), true);
  await page.evaluate(() => {
    window.fixture.owner = 'reclaim_pending';
    window.fixture.bound = true;
    window.fixture.reclaimError = 'FIRMWARE_CREDENTIAL_BACKUP_REQUIRED';
    document.dispatchEvent(new Event('aqm-auth-changed'));
  });
  await page.getByRole('button', { name: '继续取回续期凭据', exact: true }).click();
  await waitIdle();
  assert.match(await page.locator('#message').textContent(), /固件.*备份和取回.*升级固件/);
  assert.doesNotMatch(await page.locator('#message').textContent(), /FIRMWARE_|synthetic-private/);
  await page.evaluate(() => { window.fixture.reclaimError = ''; });
  await page.getByRole('button', { name: '继续取回续期凭据', exact: true }).click();
  await waitIdle();
  assert.match(await page.locator('#settings-auth-summary').textContent(), /桌面负责续期/);
  assert.equal((await calls('credential_reclaim')).length, 2);

  await page.evaluate(() => {
    window.fixture.owner = 'device';
    window.fixture.failReclaim = false;
    document.dispatchEvent(new Event('aqm-auth-changed'));
  });
  await page.locator('#remove-device-account').click();
  await choose('先取回再删除');
  await choose('确认取回并移除');
  await waitIdle();
  assert.equal(await page.evaluate(() => window.fixture.remote), false);
  assert.match(await page.locator('#settings-auth-summary').textContent(), /桌面负责续期/);
  assert.deepEqual((await calls('credential_delete_device')).map(item => item.args.reclaim), [true, false, true]);
  await page.evaluate(() => { window.fixture.remote = true; });

  await page.locator('#delete-account').click();
  await choose('继续');
  await choose('取消');
  await waitIdle();
  assert.equal((await calls('account_delete')).length, 0);
  await page.locator('#delete-account').click();
  await dialog.waitFor();
  assert.equal(await dialog.locator('input').count(), 0);
  await choose('继续');
  await choose('确认删除本地账号');
  await waitIdle();
  assert.equal((await calls('account_delete')).length, 1);
  assert.equal(await page.evaluate(() => window.fixture.remote), true);
  assert.deepEqual(errors, []);
  console.log('PASS mocked credential backup, reclaim, bound device deletion and local confirmations');
} finally {
  await browser.close();
  await server.close();
}
