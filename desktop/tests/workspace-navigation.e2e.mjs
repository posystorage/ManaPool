import assert from "node:assert/strict";
import { mkdtemp, mkdir } from "node:fs/promises";
import { join, resolve } from "node:path";
import { chromium } from "playwright-core";
import { createTestServer } from "./test-server.mjs";

// Exercises the production frontend with synthetic IPC responses. Every
// transport, account and credential response stays inside this browser.
const workspace = resolve(process.env.AQM_TEST_WORKSPACE ?? "../workspace");
const temp = join(workspace, "tmp");
const results = join(workspace, "test-results", "workspace-navigation");
await mkdir(temp, { recursive: true });
await mkdir(results, { recursive: true });

const server = await createTestServer();
const url = `http://127.0.0.1:${server.httpServer.address().port}`;
let context;
let page;
const errors = [];

async function launch(accounts, devices) {
  const profile = await mkdtemp(join(temp, "workspace-navigation-"));
  context = await chromium.launchPersistentContext(profile, {
    channel: process.env.AQM_BROWSER ?? "msedge",
    headless: true,
    viewport: { width: 1024, height: 720 },
  });
  page = context.pages()[0] ?? await context.newPage();
  page.on("pageerror", error => errors.push(error.message));
  await page.route("**/*", route => {
    const target = new URL(route.request().url());
    return target.hostname === "127.0.0.1" ? route.continue() : route.abort();
  });
  await page.addInitScript(({ accounts, devices }) => {
    const hello = {
      protocol: 3,
      device_id: "AQM-123456789ABC",
      firmware: "fixture",
      max_accounts: 16,
      capabilities: { records: true, desktop_session: true, dual_card_layout: true,
        account_registry: true, query_runtime: true, json_select: true, large_card_layout:true, card_layout_v3: true, deferred_bundle_activation: true,
        account_display_privacy: true, display_settings: true },
    };
    window.navigationFixture = { calls: [] };
    // Background checks can read the home arrangement between two pushes.
    // Scope the account-only assertion to the actual operation.
    let accountPushStart;
    document.addEventListener("aqm-push-accounts", () => {
      accountPushStart = window.navigationFixture.calls.length;
    });
    document.addEventListener("aqm-sync-report", ({ detail }) => {
      if (detail.direction === "push" && accountPushStart !== undefined) {
        window.navigationFixture.accountPushOps = window.navigationFixture.calls.slice(accountPushStart);
        accountPushStart = undefined;
      }
    });
    window.__TAURI_INTERNALS__ = {
      async invoke(command, args = {}) {
        window.navigationFixture.calls.push({ command, op: args.request?.op });
        if (command === "open_project_repository") return;
        if (command === "desktop_auto_refresh_allowed") return false;
        if (command === "account_list") return accounts;
        if (command === "account_delete") {
          const index = accounts.findIndex(account => account.id === args.id);
          if (index >= 0) accounts.splice(index, 1);
          return true;
        }
        if (["templates_migrate_v3", "oauth_profiles", "credential_import_pending", "rom_boot_devices"].includes(command)) return [];
        if (command === "credential_status") return args.account === "acc_navigation_oauth"
          ? { owner: "device", device_refresh_bound: true, device_id: hello.device_id }
          : { owner: "desktop", has_api_key:true, approval_version:"a".repeat(64) };
        if (command === "devices") return devices ? [{ path: "fixture-usb", serial: "AQM-123456789ABC", name: "模拟设备" }] : [];
        if (command === "lan_discover") return devices ? [{ device_id: "AQM-223456789ABC", host: "192.0.2.10" }] : [];
        if (command === "render_card") {
          const { width, height } = args.layout;
          return { width, height, encoding: "mono1-msb-black-hex", pixels: "00".repeat(Math.ceil(width * height / 8)) };
        }
        if (command === "device_request" || command === "lan_request") {
          const op = args.request.op;
          if (op === "hello") return { ok: true, result: { ...hello, device_id: args.deviceId || hello.device_id } };
          if (op === "account.list") return { ok: true, result: { accounts: [] } };
          if (op === "display.get") return { ok: true, result: { revision: 0, value: { order: [], home_left: null, home_right: null } } };
          if (["desktop.connect", "desktop.disconnect", "desktop.presence"].includes(op)) return { ok: true, result: {} };
          if (op === "wifi.status") return { ok: true, result: {
            state: "unconfigured", portal_active: false, saved: false, scan_busy: false,
            scan_state: "idle", connect_pending: false, wired_candidate: false,
            ssid: "", ip: "", message: "", networks: [],
          } };
        }
        throw Error(`Unexpected synthetic IPC: ${command}`);
      },
    };
  }, { accounts, devices });
  await page.goto(url);
  await page.locator("#app:not([inert])").waitFor();
}

async function expectRoute(name, tab) {
  await page.locator(`[data-page-view="${name}"]:visible`).waitFor();
  if (tab) {
    await page.locator(`[data-device-panel="${tab}"]:visible`).waitFor();
    assert.equal(await page.locator(`[data-device-tab="${tab}"]`).getAttribute("aria-pressed"), "true");
    assert.equal(await page.locator("[data-device-panel]:visible").count(), 1);
  }
}

async function checkWidth(label) {
  const overflow = await page.evaluate(() => {
    const nodes = [document.documentElement, document.body, document.querySelector(".workspace")];
    return nodes.filter(node => node && node.scrollWidth > node.clientWidth + 2)
      .map(node => ({ name: node.className || node.tagName, width: node.clientWidth, scroll: node.scrollWidth }));
  });
  assert.deepEqual(overflow, [], `${label} horizontal overflow: ${JSON.stringify(overflow)}`);
}

try {
  const accounts = [{
    id: "acc_navigation_fixture",
    provider: "deepseek",
    account_name: "navigation@example.test",
    remark: "合成导航账号",
    enabled: true,
    deploy_enabled: true,
  }, {
    id: "acc_navigation_oauth", provider: "codex", account_name: "oauth@example.test",
    remark: "第二个账号", enabled: true, deploy_enabled: false,
  }];
  await launch(accounts, true);
  await expectRoute("dashboard");
  await page.locator('[data-page="about"]').click();
  await expectRoute("about");
  const about = page.locator('[data-page-view="about"]');
  assert.match(await about.innerText(), /posystorage/);
  assert.match(await about.innerText(), /Apache License 2.0/);
  assert.equal(await about.locator("a").getAttribute("href"), "https://github.com/posystorage/ManaPool");
  await about.locator("a").click();
  assert(await page.evaluate(() => window.navigationFixture.calls.some(c => c.command === "open_project_repository")));
  const version = await page.locator(".sidebar-version").boundingBox();
  const menu = await page.locator('[data-page="devices"]').boundingBox();
  assert.equal(version.width, menu.width);
  await checkWidth("about");
  await page.screenshot({ path: join(results, "about.png") });
  await page.locator("#nav-back").click();
  await expectRoute("dashboard");
  await page.locator("#dashboard-add").click();
  await page.locator(".account-wizard[open]").waitFor();
  await page.locator("#wizard-close").click();
  await expectRoute("dashboard");
  await page.locator("#dashboard-cards button[data-account-id]").first().click();
  await expectRoute("account");
  await page.locator('[data-account-tab="settings"]').click();
  const savedScroll = await page.locator(".workspace").evaluate(node => {
    node.scrollTop = 120;
    return node.scrollTop;
  });
  assert(savedScroll > 0);
  await page.locator('[data-page="templates"]').click();
  await expectRoute("templates");
  await page.locator("#nav-back").click();
  await expectRoute("account");
  assert.equal(await page.locator(".workspace").evaluate(node => node.scrollTop), savedScroll);
  await page.locator('[data-account-tab="design"]').click();
  await page.locator('[data-account-tab="overview"]').click();
  assert.equal(await page.locator('#nav-location [aria-current="page"]').textContent(), "额度概览");
  await page.locator("#nav-back").click();
  await expectRoute("dashboard");
  await checkWidth("dashboard");

  await page.locator('[data-page="accounts"]').click();
  await page.waitForFunction(() => !document.querySelector("#push-accounts").disabled);
  const callIndex = await page.evaluate(() => window.navigationFixture.calls.length);
  page.once("dialog", async prompt => {
    assert.match(prompt.message(), /AQM-123456789ABC/);
    assert.match(prompt.message(), /复制查询密钥/);
    await prompt.dismiss();
  });
  await page.locator("#push-accounts").click();
  await page.waitForFunction(() => document.querySelector("#message").textContent.includes("已取消"));
  assert(!await page.evaluate(start => window.navigationFixture.calls.slice(start).some(c => c.op === 'account.put' || c.command === 'credential_transfer'), callIndex));
  page.once("dialog", prompt => prompt.accept());
  await page.locator("#push-accounts").click();
  await page.waitForFunction(() => document.querySelector("#message").textContent.includes("下发完成"));
  await expectRoute("accounts");
  const accountPushOps = await page.evaluate(() => window.navigationFixture.accountPushOps);
  assert(accountPushOps.some(c => c.op === "account.list"));
  assert(!accountPushOps.some(c => c.op?.startsWith("display.")));
  assert(!await page.evaluate(start => window.navigationFixture.calls.slice(start).some(
    c => c.op?.startsWith("display.") && c.op !== "display.get"), callIndex));
  const accountSearch = page.locator("#account-search");
  await accountSearch.fill("Codex oauth");
  assert.equal(await page.locator("#accounts [data-account]").count(), 1);
  const oauth = page.locator('#accounts [data-account="acc_navigation_oauth"]');
  await oauth.getByText("设备续期", { exact: true }).waitFor();
  assert(await oauth.getByText("未选下发", { exact: true }).isVisible());
  await accountSearch.fill("不存在");
  assert(await page.locator("#account-search-empty").isVisible());
  await accountSearch.clear();
  await oauth.click();
  await page.locator('[data-account-tab="settings"]').click();
  await page.locator("#nav-location").getByRole("button", { name: "账号管理", exact: true }).click();
  await expectRoute("accounts");
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-settings-open="logs"]').click();
  await page.locator("#diagnostics-account").selectOption("acc_navigation_fixture");
  await page.locator("#diagnostics-open-account").click();
  await expectRoute("account");
  assert.equal(await page.locator("#title").textContent(), "合成导航账号");
  await page.locator("#nav-back").click();
  await expectRoute("logs");
  assert.equal(await page.locator("#diagnostics-account").inputValue(), "acc_navigation_fixture");
  await page.locator("#nav-location").getByRole("button", { name: "设置与诊断", exact: true }).click();
  await page.locator("#nav-back").click();
  await expectRoute("accounts");
  await oauth.click();
  await page.locator('[data-account-tab="settings"]').click();
  await page.locator("#delete-account").click();
  await page.locator("dialog[open]").getByRole("button", { name: "继续", exact: true }).click();
  await page.locator("dialog[open]").getByRole("button", { name: "确认删除本地账号", exact: true }).click();
  await expectRoute("accounts");
  assert.equal(await oauth.count(), 0);
  await page.locator("#nav-back").click();
  await expectRoute("dashboard");

  await page.locator('[data-page="templates"]').click();
  await expectRoute("templates");
  await checkWidth("templates");
  await page.locator('[data-page="settings"]').click();
  await expectRoute("settings");
  await checkWidth("settings");
  const settings = page.locator('[data-page-view="settings"]');
  assert.equal(await settings.locator('[data-settings-open="devices"]').count(), 0);
  assert.doesNotMatch(await settings.innerText(), /设备显示与连接管理|打开设备管理/);
  assert.equal(await settings.locator("[data-proxy-device]").count(), 1);
  await page.locator('[data-settings-open="logs"]').click();
  await expectRoute("logs");
  assert.equal(await page.locator("#diagnostics-account").inputValue(), "acc_navigation_fixture");
  await page.locator("#nav-location").getByRole("button", { name: "设置与诊断", exact: true }).click();
  await expectRoute("settings");
  await page.locator("#nav-back").click();
  await expectRoute("templates");

  await page.locator('[data-page="devices"]').click();
  await expectRoute("devices", "connection");
  await page.locator("#device-connection-summary").getByText(/HID 已连接/).waitFor();
  const syncPush = page.locator('[data-sync="push"]');
  const preview = page.locator("#device-sync-preview");
  const waitForPlan = id => page.waitForFunction(id =>
    !document.querySelector('[data-sync="push"]').disabled &&
    document.querySelector("#device-sync-preview").textContent.includes(id), id);
  await page.locator('[data-device-tab="home"]').click();
  await waitForPlan("AQM-123456789ABC");
  const checks = page.locator("#device-sync-checks");
  const summary = checks.locator(":scope > summary");
  assert.equal(await checks.getAttribute("open"), null);
  assert(await summary.isVisible());
  assert(await preview.isHidden());
  assert.match(await syncPush.textContent(), /下发已选的 1 个账号/);
  assert.equal(await page.locator('[data-sync="pull"]').textContent(), "从设备读取");
  await summary.click();
  assert(await preview.isVisible());
  assert(await checks.getByRole("button", { name: "重新检查" }).isVisible());
  await summary.click();
  const pull = page.locator('[data-sync="pull"]');
  await page.waitForFunction(() => !document.querySelector('[data-sync="pull"]').disabled);
  // A failed direction must remain discoverable without opening the details.
  await page.evaluate(() => {
    for (const detail of [
      { direction: "push", ready: false, summary: "预检失败：设备未响应", notice: "预检失败：设备未响应" },
      { direction: "pull", ready: true, summary: "仍有可读取的账号", notice: "预检失败 1 项" },
    ]) document.dispatchEvent(new CustomEvent("aqm-sync-preview", { detail }));
  });
  assert(await preview.isHidden());
  assert(await syncPush.isDisabled());
  assert(await pull.isEnabled());
  assert.match(await summary.innerText(), /下发：预检失败：设备未响应/);
  assert.match(await summary.innerText(), /读取：预检失败 1 项/);
  await checkWidth("sync preview notices");
  await page.screenshot({ path: join(results, "device-sync-notices.png") });
  await summary.press("Enter");
  await checks.getByRole("button", { name: "重新检查" }).click();
  await waitForPlan("AQM-123456789ABC");
  await page.waitForFunction(() => !document.querySelector('[data-sync="pull"]').disabled);
  assert.equal(await summary.innerText(), "同步预检");
  assert(await preview.isVisible());
  await summary.click();
  await page.locator("#device-query-sync").click();
  assert(await preview.isVisible());
  assert(await summary.evaluate(node => node === document.activeElement));
  await summary.click();
  await pull.click();
  await page.locator("dialog[open]").getByRole("button", { name: "保留桌面配置" }).click();
  await page.locator("#device-sync-result h3", { hasText: "读取结果 · AQM-123456789ABC" }).waitFor();
  assert.match(await page.locator("#device-sync-result").innerText(), /保留桌面安排/);
  assert(await page.locator("#show-sync-history").isVisible());
  assert(await preview.isHidden());
  await page.locator('[data-device-tab="connection"]').click();
  await page.locator('#v-lan-list option[value="AQM-223456789ABC"]').waitFor({ state: "attached" });
  await page.locator("#v-connect").click();
  await page.locator("#device-connection-summary").getByText(/LAN 已连接/).waitFor();
  assert.equal(await page.locator("#v-ip").inputValue(), "192.0.2.10");
  await checkWidth("device connection");
  await page.locator('[data-device-tab="home"]').click();
  await expectRoute("devices", "home");
  await waitForPlan("AQM-223456789ABC");
  assert.equal(await page.locator("#device-sync-result h3").count(), 0);
  assert.doesNotMatch(await preview.textContent(), /AQM-123456789ABC/);
  assert.match(await page.locator("#device-sync-target").textContent(), /AQM-223456789ABC/);
  assert(await page.locator("#home-left").isVisible());
  assert.equal(await page.locator("#message").textContent(), "");
  await checkWidth("device home and sync");
  await page.screenshot({ path: join(results, "device-sync-preview.png") });
  await page.locator('[data-device-tab="maintenance"]').click();
  await expectRoute("devices", "maintenance");
  assert(await page.locator("#ota-image").isVisible());
  await checkWidth("device maintenance");
  await page.evaluate(() => window.dispatchEvent(new CustomEvent("aqm-ota-active", { detail: true })));
  await page.locator('[data-device-tab="home"]').click();
  await expectRoute("devices", "home");
  assert(await syncPush.isDisabled());
  assert.match(await page.locator("#device-sync-target").textContent(), /固件升级完成后可同步/);
  await page.evaluate(() => window.dispatchEvent(new CustomEvent("aqm-ota-active", { detail: false })));
  await waitForPlan("AQM-223456789ABC");
  await page.locator("#nav-back").click();
  await expectRoute("templates");
  await page.locator('[data-page="devices"]').click();
  await expectRoute("devices", "connection");
  assert.equal(await page.locator("#device-connection-summary").getByText(/LAN 已连接/).count(), 1);
  const calls = await page.evaluate(() => window.navigationFixture.calls);
  assert(calls.some(call => call.command === "device_request" && call.op === "desktop.connect"));
  assert(calls.some(call => call.command === "lan_request" && call.op === "desktop.connect"));
  await context.close();
  context = undefined;

  await launch([], false);
  await expectRoute("dashboard");
  assert(await page.getByRole("heading", { name: "还没有账号" }).isVisible());
  assert.equal(await page.locator("#dashboard-onboarding").getByRole("button", { name: "添加第一个账号" }).count(), 1);
  assert(await page.locator("#dashboard-add").isVisible());
  assert.equal(await page.locator("#dashboard-cards button[data-account-id]").count(), 0);
  await checkWidth("empty dashboard");
  await page.getByRole("button", { name: "未连接设备", exact: true }).click();
  await expectRoute("devices", "connection");
  const usb = await page.locator("#devices").boundingBox();
  assert(usb.height <= 44 && usb.width <= 300);
  await checkWidth("empty device connection");
  await page.locator('[data-device-tab="home"]').click();
  assert(await page.locator('[data-sync="push"]').isDisabled());
  assert(await page.locator("#device-sync-preview").isHidden());
  await page.locator('[data-sync-connect]').click();
  await expectRoute("devices", "connection");
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-settings-open="logs"]').click();
  await expectRoute("logs");
  assert(await page.locator("#diagnostics-empty").isVisible());
  assert(await page.locator(".studio-debug").isHidden());
  assert(await page.locator("#sync-history").isVisible());
  assert.deepEqual(errors, [], "frontend page errors");
  console.log("PASS workspace navigation: synthetic account and empty library, USB/LAN mock, route history and 1024×720 layout");
} catch (error) {
  if (page && !page.isClosed()) await page.screenshot({ path: join(results, "failure.png") }).catch(() => {});
  throw error;
} finally {
  if (context) await context.close();
  await server.close();
}
