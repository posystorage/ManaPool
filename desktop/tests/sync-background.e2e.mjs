import assert from "node:assert/strict";
import { chromium } from "playwright-core";
import { createTestServer } from "./test-server.mjs";

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? "msedge", headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 1280, height: 840 } });
  page.setDefaultTimeout(9000);
  const errors = [];
  page.on("pageerror", error => errors.push(error.message));
  await page.route("**/*", route => new URL(route.request().url()).hostname === "127.0.0.1" ? route.continue() : route.abort());
  await page.addInitScript(() => {
    const device = "AQM-123456789ABC";
    const accounts = ["acc_a", "acc_b"].map(id => ({ id, provider: "deepseek", account_name: id, remark: "", enabled: true, deploy_enabled: true }));
    localStorage.setItem("aqm.home-left", "acc_b");
    localStorage.setItem("aqm.home-right", "acc_a");
    localStorage.setItem("aqm.device-order", JSON.stringify(["acc_b", "acc_a"]));
    localStorage.setItem("aqm.account-drafts", JSON.stringify({ acc_b: { delivery: "snapshot" } }));
    const check = window.check = { calls: [], held: true, ready: [], noKey: false, blocked: 0, writes: 0 };
    document.addEventListener("aqm-deployment-preview", event => check.ready.push(event.detail));
    const record = Storage.prototype.setItem;
    Storage.prototype.setItem = function(key, value) {
      if (key === "aqm.account-drafts") check.writes++;
      return record.call(this, key, value);
    };
    const ok = result => ({ ok:true, result });
    window.__TAURI_INTERNALS__ = { invoke: async (command, args = {}) => {
      if (command === "desktop_auto_refresh_allowed") return false;
      if (command === "account_list") {
        await new Promise(resolve => { check.open = resolve; });
        return accounts;
      }
      if (["oauth_profiles", "templates_migrate_v3", "credential_import_pending", "lan_discover", "rom_boot_devices"].includes(command)) return [];
      if (command === "credential_status") return check.noKey ? { state:"missing" } : { owner:"desktop", has_api_key:true };
      if (command === "devices") return [{ serial:device, path:"fixture", name:"Fixture" }];
      if (command === "render_card") {
        const { width, height } = args.layout;
        return { width, height, encoding: "mono1-msb-black-hex", pixels: "00".repeat(Math.ceil(width * height / 8)) };
      }
      if (command !== "device_request") throw Error("Unexpected IPC " + command);
      const op = args.request.op;
      check.calls.push(op);
      if (op === "hello") return ok({ protocol:3, device_id:device, max_accounts:16, capabilities:{
        records:true, desktop_session:true, dual_card_layout:true, display_settings:true, account_registry:true,
        account_display_privacy:true, card_layout_v3:true, query_runtime:true, deferred_bundle_activation:true,
        large_card_layout:true, quota_snapshots:true, json_select:true,
      }});
      if (op === "account.list") return ok({ accounts:[] });
      if (op === "display.get") {
        if (check.held) {
          check.held = false;
          await new Promise(resolve => { check.resume = resolve; });
        }
        return ok({ revision:0, value:{order:[], home_left:null, home_right:null} });
      }
      if (op.startsWith("desktop.")) return ok({});
      if (op === "wifi.status") return ok({ state:"unconfigured", networks:[] });
      throw Error("Unexpected device op " + op);
    }};
  });
  await page.goto("http://127.0.0.1:" + server.httpServer.address().port);
  await page.waitForFunction(() => !!window.check.open);
  assert.deepEqual(await page.evaluate(() => ["left","right"].map(k => localStorage.getItem("aqm.home-"+k))), ["acc_b", "acc_a"]);
  await page.evaluate(() => window.check.open());
  const push = page.locator("#push-accounts");
  const single = page.locator("#push-current-account");
  const go = pageName => page.locator('[data-page="' + pageName + '"]').click();
  const choose = async id => {
    await go("accounts");
    await page.locator('[data-account="' + id + '"]').click();
  };
  const counts = () => page.evaluate(() => {
    const c = window.check;
    return [c.calls.filter(op => op === "account.list").length, c.calls.filter(op => op === "display.get").length, c.ready.length];
  });
  // Waiting on the dashboard must be enough. Display reads cannot block an
  // account-only push and leaving a page must not abort the in-flight check.
  await page.waitForFunction(() => !!window.check.resume);
  assert(await push.isEnabled());
  assert.equal(await page.locator("#home-left").inputValue(), "acc_b");
  assert.equal(await page.locator("#home-right").inputValue(), "acc_a");
  assert.match(await page.locator("#device-account-order span").first().textContent(), /acc_b/);
  const initial = await counts();
  await page.evaluate(() => {
    const button = document.querySelector("#push-accounts");
    const observer = new MutationObserver(records => {
      window.check.blocked += records.filter(record => record.oldValue === null).length;
    });
    observer.observe(button, { attributes:true, attributeFilter:["disabled"], attributeOldValue:true });
    window.check.observer = observer;
  });
  await choose("acc_b");
  assert(await single.isDisabled());
  assert.match(await single.getAttribute("title"), /查询额度/);
  await go("dashboard");
  await page.evaluate(() => window.check.resume());
  await page.waitForFunction(() => !document.querySelector('[data-sync="pull"]').disabled);
  await choose("acc_a");
  assert(await single.isEnabled());
  await page.locator('[data-account-tab="design"]').click();
  await page.locator("#size").selectOption("1");
  await go("devices");
  await page.locator('[data-device-tab="home"]').click();
  assert(await page.locator('[data-sync="push"]').isEnabled());
  assert.equal(await page.locator("#device-sync-checks").getAttribute("open"), null);
  for (const tab of ["accounts", "dashboard", "accounts", "about", "accounts"]) await go(tab);
  await page.evaluate(() => {
    document.dispatchEvent(new Event("aqm-library"));
    document.dispatchEvent(new Event("aqm-config"));
    document.dispatchEvent(new CustomEvent("aqm-metrics", { detail:{account:"acc_a", metrics:[], queriedAt:1800000000, source:"desktop_live"} }));
  });
  await page.waitForTimeout(550);
  assert.deepEqual(await counts(), initial);
  // Changing the home arrangement affects the full sync, not account-only actions.
  await go("devices");
  await page.locator('[data-device-tab="home"]').click();
  await page.locator("#home-left").selectOption("");
  await go("accounts");
  assert(await push.isEnabled());
  await page.waitForFunction(count => window.check.ready.length > count, initial[2]);
  assert.equal(await page.evaluate(() => window.check.blocked), 0);
  const writes = await page.evaluate(() => {
    window.check.observer.disconnect();
    window.check.noKey = true;
    document.dispatchEvent(new CustomEvent("aqm-auth-changed", { detail:{account:"acc_a"} }));
    return window.check.writes;
  });
  await page.waitForFunction(() => window.check.ready.at(-1).errors.acc_a);
  assert(await push.isDisabled());
  assert.equal(await page.evaluate(() => window.check.writes), writes, "prechecks may not persist a visible draft");
  // A live sample for a different account changes snapshot eligibility in the background.
  await go("about");
  await page.evaluate(() => document.dispatchEvent(new CustomEvent("aqm-metrics", {
    detail:{account:"acc_b", source:"desktop_live", queriedAt:1800000010,
      metrics:[{ tag:"balance.CNY.total_balance", label:"余额", value:0, unit:"CNY" }]},
  })));
  await page.waitForFunction(() => window.check.ready.at(-1).eligible.includes("acc_b"));
  await go("accounts");
  assert(await push.isEnabled());
  assert(await single.isDisabled());
  await choose("acc_b");
  assert(await single.isEnabled());
  assert(!await page.evaluate(() => window.check.calls.some(op => op.endsWith(".put"))));
  assert.deepEqual(errors, []);
  console.log("PASS background checks, delayed display, zero navigation invalidations, credential changes and inactive snapshots");
} finally {
  await browser.close();
  await server.close();
}
