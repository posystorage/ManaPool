import assert from "node:assert/strict";
import { chromium } from "playwright-core";
import { createTestServer } from "./test-server.mjs";

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? "msedge", headless: true });
try {
  const page = await browser.newPage();
  await page.route("**/*", (route) =>
    new URL(route.request().url()).hostname === "127.0.0.1" ? route.continue() : route.abort()
  );
  await page.addInitScript(() => {
    const fixture = window.wifiFixture = {
      lanScans: 0, scans: 0, joined: null, portal: false, rejectJoin: true, joinFailed: false, joinRequests: 0,
      holdStatus: false, releaseStatus: null, failStatus: false, statusRequests: 0,
      missLanScan: false, lanHost: "192.168.1.21", secondLanDevice: false, secondHidDevice: false, lanRequests: [], paired: false,
    };
    window.__TAURI_INTERNALS__ = {
      async invoke(command, args) {
        if (command === "desktop_auto_refresh_allowed") return false;
        if (["account_list", "templates_migrate_v3", "credential_import_pending"].includes(command)) return [];
        if (command === "devices") {
          const devices = [{ path: "fixture-usb", serial: "AQM-123456789ABC", name: "Monitor" }];
          if (fixture.secondHidDevice) devices.push({ path: "fixture-usb-2", serial: "AQM-000000000001", name: "Monitor" });
          return devices;
        }
        if (command === "lan_discover") {
          fixture.lanScans++;
          if (fixture.lanScans <= 1 || fixture.missLanScan) return [];
          const found = [{ device_id: "AQM-123456789ABC", host: fixture.lanHost }];
          if (fixture.secondLanDevice) found.push({ device_id: "AQM-000000000001", host: "192.168.1.23" });
          return found;
        }
        if (command === "lan_store_pair") {
          fixture.paired = args.deviceId === "AQM-123456789ABC";
          return;
        }
        if (command === "lan_request") {
          if (args.request.op === "hello") fixture.lanRequests.push(args.host);
          if (!fixture.paired) throw Error("VAULT_NOT_FOUND_OR_LOCKED");
          return { ok: true, result: { protocol: 3, device_id: args.deviceId, capabilities: { records: true, desktop_session: true } } };
        }
        if (command !== "device_request" || !["fixture-usb", "fixture-usb-2"].includes(args.path)) throw Error("Unexpected IPC");
        const { op, ssid, password } = args.request;
        if (['desktop.connect', 'desktop.presence', 'desktop.disconnect'].includes(op)) return { ok: true, result: {} };
        if (op === "hello") return { ok: true, result: { protocol: 3, device_id: args.path === "fixture-usb" ? "AQM-123456789ABC" : "AQM-000000000001", capabilities: { records: true, desktop_session: true } } };
        if (op === "lan.pair") return { ok: true, result: { device_id: "AQM-123456789ABC", key: "fixture-key" } };
        if (op === "wifi.scan") {
          fixture.scans++;
          return { ok: true, result: { accepted: true } };
        }
        if (op === "wifi.connect") {
          fixture.joined = { ssid, password };
          fixture.joinFailed = fixture.rejectJoin;
          fixture.joinRequests++;
          return { ok: true, result: { accepted: true } };
        }
        if (op === "wifi.status") {
          fixture.statusRequests++;
          if (fixture.failStatus) throw Error("HID_SEQUENCE_INVALID");
          const connected = !!fixture.joined && !fixture.joinFailed;
          const failed = !!fixture.joined && fixture.joinFailed;
          const result = {
            state: failed ? "error" : connected ? "connected" : "unconfigured",
            portal_active: fixture.portal, saved: connected, scan_busy: false,
            scan_state: fixture.scans ? "done" : "idle", connect_pending: false, wired_candidate: false,
            ssid: fixture.joined?.ssid ?? "", ip: connected ? "192.168.1.21" : "",
            message: failed ? "无线认证超时或被路由器终止" : "", disconnect_reason: failed ? 2 : 0,
            networks: fixture.scans ? [{ ssid: "lab-network", rssi: -42, secured: true }] : [],
          };
          if (fixture.holdStatus) {
            fixture.holdStatus = false;
            await new Promise((resolve) => { fixture.releaseStatus = resolve; });
          }
          return { ok: true, result };
        }
        throw Error("Unexpected HID request");
      },
    };
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('[data-page="devices"]').click();
  assert(await page.locator('[data-device-panel="connection"]').isVisible());
  await page.locator("#device-connection-summary").getByText("HID 已连接 · AQM-123456789ABC", { exact: true }).waitFor();
  const setup = page.locator("[data-wifi-mount] .studio-wifi-box");
  await setup.getByRole("heading", { name: "USB 配置设备 Wi-Fi", exact: true }).waitFor();
  await setup.getByText("尚未配置 Wi-Fi", { exact: true }).waitFor();
  await page.locator('[data-device-tab="home"]').click();
  const requestCounts = await page.evaluate(() => [window.wifiFixture.statusRequests, window.wifiFixture.lanScans]);
  await page.waitForTimeout(2200);
  assert.deepEqual(await page.evaluate(() => [window.wifiFixture.statusRequests, window.wifiFixture.lanScans]), requestCounts);
  await page.locator('[data-device-tab="connection"]').click();
  await page.waitForFunction(([wifi, lan]) => window.wifiFixture.statusRequests > wifi && window.wifiFixture.lanScans > lan,
    requestCounts, { timeout: 1500 });
  await setup.getByRole("button", { name: "扫描网络", exact: true }).click();
  await setup.locator("[data-networks]").selectOption("lab-network");
  await setup.locator("[data-password]").fill("fixture-password");
  const connect = setup.getByRole("button", { name: "连接", exact: true });
  await page.evaluate(() => { window.wifiFixture.holdStatus = true; });
  await page.waitForFunction(() => !!window.wifiFixture.releaseStatus);
  assert(await connect.isEnabled(), "background status requests should keep the connect button enabled");
  await connect.click();
  await page.waitForFunction(() => !!window.wifiFixture.joined);
  await page.evaluate(() => { window.wifiFixture.releaseStatus(); window.wifiFixture.releaseStatus = null; });
  const failure = setup.getByText("连接失败 · 无线认证超时或被路由器终止", { exact: true });
  await failure.waitFor();
  assert.match(await page.locator('pre[aria-label="Wi-Fi 诊断"]').textContent(), /"disconnect_reason": 2/);
  assert.equal(await setup.locator("[data-password]").inputValue(), "");
  assert(await connect.isEnabled());
  await connect.click();
  await setup.getByText("该网络已加密，请输入 Wi-Fi 密码后重试。").waitFor();
  assert.equal(await page.evaluate(() => window.wifiFixture.joinRequests), 1);
  await page.evaluate(() => { window.wifiFixture.rejectJoin = false; window.wifiFixture.failStatus = true; });
  await setup.getByText("USB 配网请求失败，请检查设备连接后重试。").waitFor();
  assert(await connect.isEnabled(), "failed status read must allow retry while HID stays selected");
  await setup.locator("[data-password]").fill("fixture-password");
  await connect.click();
  await page.waitForFunction(() => window.wifiFixture.joinRequests === 2);
  await page.evaluate(() => { window.wifiFixture.failStatus = false; });
  await setup.getByText("已连接 · lab-network · IP：192.168.1.21", { exact: true }).waitFor();
  assert.equal(await setup.locator("[data-password]").inputValue(), "");
  assert.deepEqual(await page.evaluate(() => window.wifiFixture.joined), { ssid: "lab-network", password: "fixture-password" });
  assert.equal(await page.evaluate(() => window.wifiFixture.joinRequests), 2);
  await page.waitForFunction(() => document.querySelector("#v-lan-list")?.options.length === 2);
  assert((await page.evaluate(() => window.wifiFixture.lanScans)) >= 2);
  await page.evaluate(() => { window.wifiFixture.portal = true; });
  await setup.getByText(/设备热点配网正在使用/).waitFor();
  assert(await setup.getByRole("button", { name: "扫描网络", exact: true }).isDisabled());
  const connection = page.locator("#device-connection");
  const hid = connection.locator(".connection");
  const lan = connection.locator("#v-lan");
  assert.deepEqual(await hid.getByRole("button").allTextContents(), ["刷新设备", "断开设备", "配对管理密钥"]);
  assert.equal(await lan.locator("#v-device-id").count(), 0);
  assert.doesNotMatch(await lan.textContent(), /AES-GCM/);
  const list = lan.locator("#v-lan-list");
  assert.equal(await list.inputValue(), "AQM-123456789ABC");
  assert.equal(await lan.locator("#v-ip").inputValue(), "192.168.1.21");
  await page.evaluate(() => { window.wifiFixture.secondLanDevice = true; });
  await list.locator('option[value="AQM-000000000001"]').waitFor({ state: "attached" });
  assert.equal(await list.inputValue(), "AQM-123456789ABC");
  await list.selectOption("AQM-000000000001");
  assert.equal(await lan.locator("#v-ip").inputValue(), "192.168.1.23");
  await list.selectOption("AQM-123456789ABC");
  assert.equal(await lan.locator("#v-ip").inputValue(), "192.168.1.21");
  assert.equal(await page.evaluate(() => window.wifiFixture.lanRequests.length), 0);
  await page.evaluate(() => {
    window.wifiFixture.missLanScan = true;
    window.lanSelectedOption = document.querySelector("#v-lan-list").selectedOptions[0];
  });
  await lan.getByRole("button", { name: "刷新 LAN 设备" }).click();
  await page.getByText("发现 0 台；发现信息将在连接时认证", { exact: true }).waitFor();
  assert.equal(await list.inputValue(), "AQM-123456789ABC");
  await page.evaluate(() => {
    window.wifiFixture.missLanScan = false;
    window.wifiFixture.lanHost = "192.168.1.22";
  });
  await page.waitForFunction(() => document.querySelector("#v-ip").value === "192.168.1.22");
  assert(await page.evaluate(() => document.querySelector("#v-lan-list").selectedOptions[0] === window.lanSelectedOption));
  await lan.getByRole("button", { name: "连接 LAN" }).click();
  await page.getByText("无法读取这台设备的管理密钥。请接上 USB，在 HID 区配对后重试。", { exact: true }).waitFor();
  await hid.getByRole("button", { name: "配对管理密钥" }).click();
  await page.getByText("配对密钥已存入系统凭据库，旧管理密钥已撤销", { exact: true }).waitFor();
  await lan.getByRole("button", { name: "连接 LAN" }).click();
  await page.locator("#device-connection-summary").getByText("LAN 已连接 · AQM-123456789ABC", { exact: true }).waitFor();
  const lanRequests = await page.evaluate(() => window.wifiFixture.lanRequests);
  assert(lanRequests.length >= 2 && lanRequests.every(host => host === "192.168.1.22"));
  await lan.getByRole("button", { name: "断开 LAN" }).waitFor();
  await list.selectOption("AQM-000000000001");
  await lan.getByRole("button", { name: "连接 LAN" }).click();
  await page.locator("#device-connection-summary").getByText("LAN 已连接 · AQM-000000000001", { exact: true }).waitFor();
  await lan.getByRole("button", { name: "断开 LAN" }).waitFor();
  await list.selectOption("AQM-123456789ABC");
  await lan.getByRole("button", { name: "连接 LAN" }).waitFor();
  await list.selectOption("AQM-000000000001");
  await lan.getByRole("button", { name: "断开 LAN" }).click();
  await page.getByText("未连接设备", { exact: true }).first().waitFor();
  await page.waitForTimeout(1200);
  await page.getByText("未连接设备", { exact: true }).first().waitFor();
  await page.evaluate(() => { window.wifiFixture.secondHidDevice = true; });
  const hidList = hid.locator("#devices");
  await hidList.locator('option[value="fixture-usb-2"]').waitFor({ state: "attached" });
  await hidList.selectOption("fixture-usb");
  await hid.getByRole("button", { name: "连接设备" }).click();
  await page.locator("#device-connection-summary").getByText("HID 已连接 · AQM-123456789ABC", { exact: true }).waitFor();
  await hidList.selectOption("fixture-usb-2");
  await hid.getByRole("button", { name: "连接设备" }).click();
  await page.locator("#device-connection-summary").getByText("HID 已连接 · AQM-000000000001", { exact: true }).waitFor();
  await hidList.selectOption("fixture-usb");
  await hid.getByRole("button", { name: "连接设备" }).waitFor();
  await hidList.selectOption("fixture-usb-2");
  await hid.getByRole("button", { name: "断开设备" }).click();
  await page.waitForTimeout(1200);
  await page.getByText("未连接设备", { exact: true }).first().waitFor();
  console.log("PASS: HID and LAN layout, stable discovery selection, manual authenticated LAN connection, Wi-Fi status and retry");
} finally {
  await browser.close();
  await server.close();
}
