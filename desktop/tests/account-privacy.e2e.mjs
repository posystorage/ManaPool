import assert from 'node:assert/strict';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage();
  await page.addInitScript(() => localStorage.setItem('aqm.accounts', JSON.stringify([
    { id: 'private_one', provider: 'codex', account_name: 'alice@example.test', remark: '', enabled: true },
    { id: 'private_two', provider: 'codex', account_name: '13812345678', remark: '', enabled: true },
  ])));
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  await page.evaluate(() => {
    window.profileConfigChanges = 0;
    document.addEventListener('aqm-config', () => ++window.profileConfigChanges);
  });
  await page.locator('[data-account-id="private_one"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  const privacy = page.getByRole('checkbox', { name: '遮盖设备上的账号名' });
  const profileStatus = page.locator('#account-profile-status');
  const remark = page.locator('#account-remark');
  const enabled = page.getByRole('checkbox', { name: '启用此账号' });
  const save = page.locator('#save-account');
  const cancel = page.locator('#cancel-account-edit');
  const accountList = page.locator('[data-page="accounts"]');
  const stored = () => page.evaluate(() => JSON.parse(localStorage.getItem('aqm.accounts'))[0]);
  assert(await save.isDisabled());
  await privacy.check();
  await remark.fill('尚未保存的备注');
  await enabled.uncheck();
  assert.match(await profileStatus.textContent(), /未保存/);
  assert.equal((await stored()).hide_name_on_device, undefined);
  assert.equal((await stored()).enabled, true);
  await accountList.click();
  await page.locator('#accounts [data-account="private_two"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await privacy.isChecked(), false);
  await accountList.click();
  await page.locator('#accounts [data-account="private_one"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await privacy.isChecked(), true);
  assert.equal(await remark.inputValue(), '尚未保存的备注');
  assert.equal(await enabled.isChecked(), false);
  assert.match(await profileStatus.textContent(), /未保存/);
  assert.equal(await page.evaluate(() => window.profileConfigChanges), 0);
  await cancel.click();
  assert.equal(await privacy.isChecked(), false);
  assert.equal(await remark.inputValue(), '');
  assert.equal(await enabled.isChecked(), true);
  assert(await save.isDisabled());
  const tooLong = 'a'.repeat(193);
  await remark.fill(tooLong);
  await save.click();
  await profileStatus.filter({ hasText: '保存失败' }).waitFor();
  assert.equal(await remark.inputValue(), tooLong);
  assert.equal((await stored()).remark, '');
  assert(await save.isEnabled());
  await cancel.click();
  await privacy.check();
  await save.click();
  await page.waitForFunction(() => document.querySelector('#account-profile-status').textContent.includes('账号资料已保存'));
  assert.equal((await stored()).hide_name_on_device, true);
  assert.equal(await page.evaluate(() => window.profileConfigChanges), 1);
  assert.equal(await page.locator('#account-name').inputValue(), 'alice@example.test');

  page.on('dialog', async dialog => {
    assert.equal(dialog.type(), 'confirm');
    assert.match(dialog.message(), /privacy-device/);
    await dialog.accept();
  });
  const observed = await page.evaluate(async () => {
    const { resolveDraftLayouts } = await import('/src/device-layouts.ts');
    const { mountSync } = await import('/src/sync.ts');
    const cards = resolveDraftLayouts('codex', {});
    const [account] = JSON.parse(localStorage.getItem('aqm.accounts'));
    const bundle = { runtime_abi: 2, script: 'return function() return {} end', layout: cards.side, hosts: ['example.test'], interval_seconds: 300 };
    const { hide_name_on_device, ...original } = account;
    let metadata = { ...original, revision: 1 }, supported = true;
    const writes = [], unexpected = [], reports = [];
    const version = 'a'.repeat(64);
    window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
      const { request } = args;
      if (command === 'credential_status') return {
        owner: 'device', device_id: 'privacy-device', device_refresh_bound: true, approval_version: version,
      };
      if (command === 'credential_transfer') {
        if (args.deviceId !== 'privacy-device' || args.approvalVersion !== version) unexpected.push('target or version');
        return { owner: 'device', revision: 1, changed: false };
      }
      if (command !== 'device_request') {
        unexpected.push(command);
        throw Error(`Unexpected credential or renderer call ${command}`);
      }
      let result;
      switch (request.op) {
        case 'hello': result = { protocol: supported ? 3 : 2, device_id: 'privacy-device', max_accounts: 16, capabilities: {
          account_registry: true, query_runtime: true, card_layout_v3: true, dual_card_layout: true, large_card_layout: true,
          card_metric_visibility: true, card_date_time_colon: true, account_display_privacy: supported, deferred_bundle_activation: supported,
          credential_backup: true, credential_reclaim: true,
        } }; break;
        case 'account.list': result = { accounts: [metadata] }; break;
        case 'record.get': result = request.kind === 'credentials'
          ? { revision: 1, redacted: true, has_refresh_token: true }
          : { revision: 1, value: bundle }; break;
        case 'cards.get': result = { revision: 1, value: cards }; break;
        case 'account.put':
          if (request.revision !== metadata.revision) throw Error('Expected compare-and-swap metadata revision');
          writes.push(structuredClone(request.value));
          metadata = { ...request.value, revision: metadata.revision + 1 };
          result = { revision: metadata.revision };
          break;
        default: unexpected.push(request.op); throw Error(`Unexpected operation ${request.op}`);
      }
      return { ok: true, result };
    } };
    const sync = mountSync({ path: () => 'mock-device', snapshots: () => [{ metadata: account, bundle, cards }],
      merge: async () => { throw Error('Unexpected pull'); }, work: fn => fn(), message: () => {}, resolveConflict: async () => 'cancel' });
    document.addEventListener('aqm-sync-report', event => reports.push(event.detail));
    await sync.pushAccount(account.id);
    await sync.pushAccount(account.id);
    account.hide_name_on_device = false;
    await sync.pushAccount(account.id);
    supported = false;
    account.hide_name_on_device = true;
    let blocked;
    try { await sync.pushAccount(account.id); } catch (error) { blocked = String(error); }
    return { writes, unexpected, reports, blocked };
  });
  assert.equal(observed.writes.length, 2);
  assert.equal(observed.writes[0].account_name, 'alice@example.test');
  assert.equal(observed.writes[0].device_display_name, 'a***e@example.test');
  assert.ok(!Object.hasOwn(observed.writes[0], 'hide_name_on_device'));
  assert.ok(!Object.hasOwn(observed.writes[1], 'device_display_name'));
  assert.deepEqual(observed.unexpected, []);
  assert.deepEqual(observed.reports.slice(0, -1).map(report => report.items[0].status), ['success', 'same', 'success']);
  assert.equal(observed.reports.at(-1).status, 'failed');
  assert.match(observed.blocked, /0\.14/);
  console.log('PASS: reversible per-account privacy, metadata-only device synchronization, legacy device guard');
} finally {
  await browser.close();
  await server.close();
}
