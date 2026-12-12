import assert from "node:assert/strict";
import { chromium } from "playwright-core";
import { createTestServer } from "./test-server.mjs";

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? "msedge", headless: true });
try {
  const page = await browser.newPage();
  const origin = `http://127.0.0.1:${server.httpServer.address().port}`;
  await page.route("**/*", route => route.request().url().startsWith(origin) ? route.continue() : route.abort());
  await page.addInitScript(() => {
    const account = { id: "acc_refresh_fixture", provider: "deepseek", account_name: "测试账号", remark: "", enabled: true };
    const other = { ...account, id: "acc_refresh_other", account_name: "另一账号" };
    const sample = [{ path: "fixture-usb", serial: "AQM-123456789ABC", name: "Monitor" },
      { path: "fixture-usb-b", serial: "AQM-123456789ABD", name: "Monitor B" }];
    const state = window.refreshFixture = { job: 0, reads: 0, state: "wifi", transient: 0, failures: 0, presence: 0, updates: [],
      repair: { job: 0, state: "idle" }, repairStarts: 0, repairReads: 0, refreshCommands: 0, otaPrepare: 0, listFailures: 1 };
    const manifest = { schema: 2, product: 'fixture', board_id: 'fixture', target: 'esp32s3', version: 'fixture', size: 1024,
      sha256: 'a'.repeat(64), baseline_id: 'aqm-s3-flex-v2', layout_id: 'aqm-app4x2-res7-cfgflex-v2', config_schema: 1,
      ota_protocol: 2, resource_sha256: 'b'.repeat(64), signature_algorithm: 'ecdsa-p256-sha256', signing_key_sha256: 'c'.repeat(64), signature: 'd'.repeat(128) };
    document.addEventListener('aqm-metrics', event => state.updates.push(event.detail));
    window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
      if (command === "desktop_auto_refresh_allowed") return false;
      if (command === "account_list") return [account, other];
      if (command === "devices") return sample;
      if (command === 'firmware_release') return;
      if (command === 'firmware_prepare') {
        if (++state.otaPrepare === 2) await new Promise((_, reject) => { state.failOta = () => reject(Error('fixture stop')); });
        return { lease: 'fixture', image_sha256: manifest.sha256, manifest };
      }
      if (["templates_migrate_v3", "templates_read", "credential_import_pending", "lan_discover", "rom_boot_devices"].includes(command)) return [];
      if (command === "credential_status") return { owner: "desktop", has_credentials: false };
      if (command === "run_query") {
        if (args.account !== account.id) throw Error("Incorrect desktop query account");
        return { ok: true, queried_at: 1800000020, data: { metrics: [{ tag: "balance.available", label: "余额", value: 73, unit: "CNY" }] } };
      }
      if (command === "render_card") {
        const { width, height } = args.layout;
        return { width, height, pixels: "00".repeat(Math.ceil(width * height / 8)), encoding: "mono1-msb-black-hex" };
      }
      if (command !== "device_request" || !sample.some(item => item.path === args.path)) throw Error("Unexpected synthetic IPC");
      const success = result => ({ ok: true, result });
      switch (args.request.op) {
        case "hello":
          return success({ protocol: 3, device_id: sample.find(item => item.path === args.path).serial,
            capabilities: { records: true, query_runtime: true, desktop_session: true },
            ota: { ...manifest, desktop_confirmation: true, boot_id: 'fixture-boot', boot_state: 'confirmed', busy: false,
              pending: false, ota_signed_release: true } });
        case "account.list":
          if (state.listFailures-- > 0) return { ok: false, error: 'STORAGE_READ_FAILED' };
          return success({ accounts: [{ ...account, revision: 1 }] });
        case "desktop.presence":
          state.presence++;
          return success({});
        case "status":
          return success({ storage_ready: false, storage_state: "recovery_required", device_id: sample[0].serial,
            capabilities: { storage_repair_job: true } });
        case "storage.repair.start":
          if (args.request.confirmation !== sample[0].serial) throw Error("Incorrect storage confirmation");
          if (!args.request.job || args.request.mode !== "rebuild") throw Error("Missing repair job");
          state.repairStarts++;
          state.repair = { job: args.request.job, state: "running" };
          throw "DEVICE_TIMEOUT"; // Lost start reply after the device queued the worker.
        case "storage.repair.status":
          state.repairReads++;
          return success({ ...state.repair });
        case "refresh":
          state.refreshCommands++;
          if (args.request.id !== account.id) throw Error("Incorrect refresh account");
          if (state.state === "reject") return { ok: false, error: "QUERY_BUSY" };
          return success({ job: ++state.job });
        case "query.result": {
          state.reads++;
          const requested_job = state.job;
          if (state.transient > 0) {
            --state.transient;
            ++state.failures;
            throw "LAN_BUSY";
          }
          if (state.state === "wifi") return success({ requested_job, pending: true, wait_reason: "NETWORK_UNAVAILABLE" });
          if (state.state === "time") return success({ requested_job, pending: true, wait_reason: "TIME_NOT_SYNCED" });
          if (state.state === "running") return success({ requested_job, running: true });
          if (state.state === "timed-out") return success({ requested_job, job: requested_job, ok: false, error: "TIME_NOT_SYNCED" });
          if (state.state === "hold") await new Promise(resolve => { state.finishRead = resolve; });
          return success({ requested_job, job: requested_job, ok: true, queried_at: 1790000000,
            data: { metrics: [{ tag: "balance.available", label: "余额", value: 42, unit: "CNY" }] } });
        }
        default:
          return success({});
      }
    } };
  });
  await page.goto(origin);
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="connection"]').click();
  await page.locator("#device-connection-summary").getByText("HID 已连接 · AQM-123456789ABC", { exact: true }).waitFor();
  const openDeviceTab = tab => page.locator(`[data-device-tab="${tab}"]`).click();
  await openDeviceTab('home');
  const refresh = page.getByRole("button", { name: "在设备上查询此账号额度" });
  const message = page.locator("#message");
  const waitForMessage = text => page.waitForFunction(expected =>
    document.querySelector("#message")?.textContent?.includes(expected), text);
  const setState = state => page.evaluate(value => { window.refreshFixture.state = value; }, state);
  await page.locator('#device-query-retry').waitFor({ state: 'visible' });
  assert.match(await page.locator('#device-refresh-target').textContent(), /无法读取设备账号/);
  await page.locator('#device-query-retry').click();
  await openDeviceTab('home');
  await page.waitForFunction(() => document.querySelector('#device-query-account')?.value === 'acc_refresh_fixture');
  assert(await page.locator('#device-query-retry').isHidden());
  assert.match(await page.locator('#device-query-account option').nth(0).textContent(), /设备已有/);
  await page.locator('#device-query-account').selectOption('acc_refresh_other');
  assert(await refresh.isDisabled());
  assert.match(await page.locator('#device-refresh-target').textContent(), /尚未下发/);
  assert(await page.locator('#device-query-sync').isVisible());
  await page.locator('#device-query-sync').click();
  assert(await page.locator('[data-device-panel="home"]').isVisible());
  assert(await page.locator('#device-sync-checks').evaluate(element => element.open));
  assert(await page.locator('#device-sync-checks > summary').evaluate(element => element === document.activeElement));
  await page.locator('#device-query-account').selectOption('acc_refresh_fixture');
  await page.locator('[data-page="accounts"]').click();
  await page.locator('#accounts [data-account="acc_refresh_other"]').click();
  await page.locator('[data-page="devices"]').click();
  await openDeviceTab('home');
  assert.equal(await page.locator('#device-query-account').inputValue(), 'acc_refresh_fixture');
  await refresh.click();
  await waitForMessage("设备查询等待 Wi-Fi 连接");
  assert.match(await page.locator('#device-query-status').textContent(), /AQM-123456789ABC.*测试账号.*设备查询等待 Wi-Fi/);
  assert.equal(await page.locator("#app").getAttribute("inert"), null);
  await setState("time");
  await waitForMessage("设备查询等待校时");
  await setState("running");
  await waitForMessage("设备正在查询");
  await page.evaluate(() => { window.refreshFixture.state = "complete"; window.refreshFixture.transient = 1; });
  await waitForMessage("设备查询已完成");
  assert.match(await page.locator('#device-query-status').textContent(), /测试账号.*设备查询已完成/);
  assert(!(await message.getAttribute("class"))?.includes("error"));
  const completed = await page.evaluate(() => ({
    failures: window.refreshFixture.failures, updates: window.refreshFixture.updates,
    draft: JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_refresh_fixture,
  }));
  assert.equal(completed.failures, 1);
  assert.equal(completed.updates.length, 1);
  assert.equal(completed.updates[0].source, 'device');
  assert.equal(completed.draft.queriedAt, 1790000000);
  assert.equal(completed.draft.metrics[0].value, 42);

  await setState("hold");
  await refresh.click();
  await page.waitForFunction(() => typeof window.refreshFixture.finishRead === 'function');
  await page.locator('#device-query-account').selectOption('acc_refresh_other');
  assert.equal(await page.locator('#device-query-status').textContent(), '');
  await page.locator('#device-query-account').selectOption('acc_refresh_fixture');
  await page.evaluate(() => window.refreshFixture.finishRead());
  await page.waitForTimeout(1200);
  assert.equal(await page.evaluate(() => window.refreshFixture.updates.length), 1);
  await page.locator('[data-page="devices"]').click();
  await openDeviceTab('home');

  await page.evaluate(() => { window.refreshFixture.finishRead = undefined; });
  await setState('hold');
  await refresh.click();
  await page.waitForFunction(() => typeof window.refreshFixture.finishRead === 'function');
  await openDeviceTab('connection');
  await page.locator('#devices').selectOption('fixture-usb-b');
  await page.locator('#connect').click();
  await page.locator('#device-connection-summary').getByText('HID 已连接 · AQM-123456789ABD', { exact: true }).waitFor();
  assert.equal(await page.locator('#device-query-status').textContent(), '');
  await page.evaluate(() => window.refreshFixture.finishRead());
  await page.waitForTimeout(200);
  assert.equal(await page.evaluate(() => window.refreshFixture.updates.length), 1);
  await page.locator('#devices').selectOption('fixture-usb');
  await page.locator('#connect').click();
  await page.locator('#device-connection-summary').getByText('HID 已连接 · AQM-123456789ABC', { exact: true }).waitFor();
  await openDeviceTab('home');
  await page.waitForFunction(() => document.querySelector('#device-query-account')?.value === 'acc_refresh_fixture');

  await page.evaluate(() => { window.refreshFixture.finishRead = undefined; });
  await setState('hold');
  await refresh.click();
  await page.waitForFunction(() => typeof window.refreshFixture.finishRead === 'function');
  await openDeviceTab('connection');
  await page.locator('#connect').click();
  await page.evaluate(() => window.refreshFixture.finishRead());
  await page.waitForTimeout(200);
  assert.equal(await page.evaluate(() => window.refreshFixture.updates.length), 1);
  assert(await page.locator('#refresh').isDisabled());
  await page.locator('#connect').click();
  await openDeviceTab('home');
  await page.waitForFunction(() => document.querySelector('#device-query-account')?.value === 'acc_refresh_fixture');

  await setState("timed-out");
  await refresh.click();
  await waitForMessage("设备时间尚未同步");
  assert.match(await page.locator('#device-query-status').textContent(), /测试账号.*设备时间尚未同步/);
  assert((await message.getAttribute("class"))?.includes("error"));
  const reads = await page.evaluate(() => window.refreshFixture.reads);
  await setState("reject");
  await refresh.click();
  await waitForMessage("设备暂未接受查询");
  assert.equal(await page.evaluate(() => window.refreshFixture.reads), reads);
  console.log("PASS device refresh selects device targets, identifies desktop-only accounts, reports progress, retries reads, and drops stale target results");

  await page.locator('[data-device-tab="maintenance"]').click();
  await page.locator('#ota-image').setInputFiles({ name: 'fixture.bin', mimeType: 'application/octet-stream', buffer: Buffer.from('fixture') });
  await page.locator('#ota-start:not([disabled])').waitFor();
  await page.locator('#ota-start').click();
  await page.waitForFunction(() => typeof window.refreshFixture.failOta === 'function');
  assert(await page.locator('#refresh').isDisabled());
  const beforeOta = await page.evaluate(() => window.refreshFixture.refreshCommands);
  await page.evaluate(() => document.querySelector('#refresh').onclick(new MouseEvent('click')));
  assert.equal(await page.evaluate(() => window.refreshFixture.refreshCommands), beforeOta);
  await page.evaluate(() => window.refreshFixture.failOta());
  await page.locator('#ota-state').getByText(/fixture stop/).waitFor();
  await page.waitForFunction(() => !document.querySelector('#refresh').disabled);
  console.log('PASS OTA active state blocks both query UI and forced handler and restores query after exit');

  assert(await page.locator("#initialize").isHidden());
  await page.getByText("设备诊断与配置卷维护", { exact: true }).click();
  await page.locator("#initialize").click();
  await page.locator('dialog[open] input').fill('AQM-123456789ABC');
  await page.locator('dialog[open]').getByRole('button', { name: '确定' }).click();
  await waitForMessage("设备正在后台恢复配置卷");
  const presence = await page.evaluate(() => window.refreshFixture.presence);
  await page.waitForFunction(before => window.refreshFixture.presence > before &&
    window.refreshFixture.repairReads >= 3, presence);
  assert.equal(await page.locator("#status").isEnabled(), true);
  assert.equal(await page.locator("#initialize").isDisabled(), true);
  await page.evaluate(() => { window.refreshFixture.repair.state = 'succeeded'; });
  await waitForMessage("内部配置卷已建立");
  assert.equal(await page.evaluate(() => window.refreshFixture.repairStarts), 1);
  console.log("PASS storage recovery polls the same job after a lost start response while HID presence continues");

  await page.locator('[data-page="accounts"]').click();
  await page.locator('#accounts [data-account="acc_refresh_fixture"]').click();
  await page.locator('#overview-refresh').click();
  await waitForMessage('当前账号验证通过');
  await page.locator('[data-account-tab="design"]').click();
  await setState('complete');
  await page.locator('#editor-read-device-quota').click();
  await page.waitForFunction(() => document.querySelector('#v-source').textContent.includes('设备结果回读'));
  const sources = await page.evaluate(() => window.refreshFixture.updates.slice(1).map(update => [update.source, update.metrics[0].value]));
  assert.deepEqual(sources, [['desktop_live', 73]]);
  const kept = await page.evaluate(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_refresh_fixture);
  assert.equal(kept.metrics[0].value, 73);
  assert.equal(kept.queriedAt, 1800000020);
  await page.locator('[data-account-tab="overview"]').click();
  await page.locator('#overview-device-refresh').click();
  await page.waitForFunction(() => window.refreshFixture.updates.length === 3);
  assert.equal(await page.evaluate(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_refresh_fixture.metrics[0].value), 73);
  console.log('PASS account overview refresh and editor device-result actions use the current account');
} finally {
  await browser.close();
  await server.close();
}
