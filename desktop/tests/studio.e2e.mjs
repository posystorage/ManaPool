import { chromium } from "playwright-core";
import assert from "node:assert/strict";
import { createTestServer } from "./test-server.mjs";
import { mkdir } from "node:fs/promises";
const server = await createTestServer();
const browser = await chromium.launch({
  channel: process.env.AQM_BROWSER ?? "msedge",
  headless: true,
});
try {
  const page = await browser.newPage({
    viewport: { width: 1365, height: 1000 },
  });
  const errors = [];
  page.on("pageerror", (error) => errors.push(error.message));
  await page.addInitScript(() => {
    localStorage.setItem(
      "aqm.accounts",
      JSON.stringify(
        Array.from({ length: 7 }, (_, i) => ({
          id: `acc_studio_${i}`,
          provider: i === 1 ? "codex" : "deepseek",
          account_name: i < 2 ? "shared@example.test" : `测试账号 ${i + 1}`,
          remark: "",
          enabled: true,
        })),
      ),
    );
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator("#app:not([inert])").waitFor();
  assert.deepEqual(errors, []);
  for (const [id, section] of [
    ["refresh", '[data-page-view="devices"] .device-account-refresh button'],
    ["v-pair", '[data-page-view="devices"] .connection button'],
    ["v-lan", '[data-page-view="devices"] #device-connection > div'],
    ["v-interval", '[data-account-view="settings"] #account-refresh-settings input'],
    ["v-callback", '[data-account-view="settings"] #oauth-auth input'],
    ["card", '[data-account-view="design"] .stage div'],
    ["layers", '[data-account-view="design"] .properties div'],
    ["v-log", '[data-page-view="logs"] #query-log pre'],
    ["read-layout", '[data-page-view="logs"] .studio-debug > button'],
  ]) {
    assert.equal(await page.locator(`#${id}`).count(), 1, id);
    assert.equal(await page.locator(`${section}#${id}`).count(), 1, id);
  }
  assert.equal(await page.locator("#add-provider, #v-validate-current, .validation").count(), 0);
  await mkdir("test-results", { recursive: true });
  await page.screenshot({
    path: "test-results/studio-overview.png",
    fullPage: true,
  });
  assert.equal(await page.locator("#dashboard-cards button[data-account-id]:visible").count(), 7);
  assert.equal(await page.locator("#dashboard-cards .dashboard-card-refresh:visible:disabled").count(), 7);
  await page.locator('[data-page="accounts"]').click();
  assert.equal(await page.locator("#accounts button:visible").count(), 7);
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="connection"]').click();
  assert(await page.locator("#connect").isVisible());
  await page.locator('[data-device-tab="home"]').click();
  assert.equal(
    await page.locator("#device-account-order .studio-order-row").count(),
    7,
  );
  const orderRows = page.locator("#device-account-order .studio-order-row");
  assert.deepEqual((await orderRows.locator("span").allTextContents()).slice(0, 2), [
    "1. DeepSeek · shared@example.test", "2. Codex · shared@example.test",
  ]);
  for (const side of ["left", "right"]) {
    assert.deepEqual((await page.locator(`#home-${side} option`).allTextContents()).slice(1, 3), [
      "DeepSeek · shared@example.test", "Codex · shared@example.test",
    ]);
  }
  await orderRows.nth(1).getByRole("button", { name: "上移" }).click();
  assert.deepEqual(await page.evaluate(() => JSON.parse(localStorage.getItem("aqm.device-order")).slice(0, 2)), [
    "acc_studio_1", "acc_studio_0",
  ]);
  await page.screenshot({
    path: "test-results/studio-devices.png",
    fullPage: true,
  });
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-account="acc_studio_0"]').click();
  await page.locator("#account-deploy-enabled").uncheck();
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="home"]').click();
  assert.equal(
    await page.locator("#device-account-order .studio-order-row").count(),
    6,
  );
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-account="acc_studio_0"]').click();
  await page.locator("#account-deploy-enabled").check();
  await page.locator('[data-account-tab="settings"]').click();
  const profile = page.getByRole("region", { name: "账号资料" });
  const save = profile.getByRole("button", { name: "保存账号资料" });
  const remark = profile.locator("#account-remark");
  assert((await save.boundingBox()).y > (await remark.boundingBox()).y);
  const interval = page.locator("#account-refresh-settings #v-interval");
  assert(await interval.isVisible());
  await interval.fill("720");
  const intervalAfterQuery = await page.evaluate(() => {
    const key = "aqm.account-drafts";
    const previous = JSON.parse(localStorage.getItem(key)).acc_studio_0.interval;
    document.dispatchEvent(new CustomEvent("aqm-metrics", { detail: {
      account: "acc_studio_1", metrics: [], source: "desktop_live", queriedAt: 1790000000,
    } }));
    return [previous, JSON.parse(localStorage.getItem(key)).acc_studio_0.interval];
  });
  assert.deepEqual(intervalAfterQuery, ["720", "720"]);
  await page.locator('[data-page="settings"]').click();
  await page.locator("#settings-account").selectOption("acc_studio_1");
  await page.locator("#settings-device-edit").click();
  assert.equal(await page.locator("#accounts .active").getAttribute("data-account"), "acc_studio_1");
  assert.equal(await interval.inputValue(), "300");
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-account="acc_studio_0"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await interval.inputValue(), "720");
  await remark.fill("已保存备注");
  await save.click();
  await page.getByRole("status").filter({ hasText: "账号资料已保存" }).waitFor();
  assert.equal(await page.locator("#title").textContent(), "已保存备注");
  await page.screenshot({ path: "test-results/studio-account-settings.png", fullPage: true });
  await page.locator('[data-account-tab="design"]').click();
  assert(await page.locator("#card").isVisible());
  assert.equal(await page.locator("#card canvas").count(), 1);
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  await page.screenshot({
    path: "test-results/studio-design.png",
    fullPage: true,
  });
  await page.locator('[data-page="templates"]').click();
  assert.equal(await page.locator('[data-template-provider="current"]').getAttribute("aria-pressed"), "true");
  assert.equal(await page.locator("#studio-templates article").count(), 4);
  await page.locator('[data-template-provider=""]').click();
  assert((await page.locator("#studio-templates article").count()) >= 20 * 4);
  await page.locator('#template-search').fill('Antigravity');
  assert.equal(await page.locator("#studio-templates article").count(), 5);
  await page.locator('#template-direction').selectOption("stack");
  assert.equal(await page.locator("#studio-templates article").count(), 2);
  await page.locator('#template-direction').selectOption("");
  await page.locator('[data-template-provider="antigravity"]').click();
  assert.equal(await page.locator("#studio-templates article").count(), 5);
  const before = await page.evaluate(() => JSON.parse(localStorage.getItem("aqm.account-drafts")));
  await page.locator('article[data-template="builtin-antigravity-wide-column"]').getByRole("button", { name: "应用到账号" }).click();
  const choose = page.getByRole("dialog", { name: "应用到账号" });
  await choose.getByRole("radio", { name: /Codex/ }).check();
  assert.match(await choose.locator(".template-compatibility").textContent(), /供应商不同/);
  await choose.getByRole("button", { name: "仍然应用" }).click();
  await page.locator("#card").waitFor();
  const after = await page.evaluate(() => JSON.parse(localStorage.getItem("aqm.account-drafts")));
  assert.deepEqual(after.acc_studio_0, before.acc_studio_0);
  assert.equal(after.acc_studio_1.layout.width, 382);
  assert.equal(after.acc_studio_1.autoLayout, false);
  const heading = after.acc_studio_1.layout.widgets.filter(w => ["provider", "identity", "plan"].includes(w.id));
  assert(heading[0].y < heading[1].y && heading[1].y < heading[2].y);
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-settings-open="logs"]').click();
  assert(await page.locator("#v-show-log").isVisible());
  await page.evaluate(() => document.dispatchEvent(new CustomEvent("aqm-sync-report", { detail: { device_id: "test-device", direction: "push", time: Date.now(), items: [{ name: "账号A", status: "failed", detail: "候选查询失败，旧配置保留" }] } })));
  assert.match(await page.locator("#sync-history").textContent(), /账号A.*失败.*旧配置保留/);
  assert.equal(await page.locator(".studio-debug").getAttribute("open"), null);
  await page.locator('[data-page="accounts"]').click();
  await page.locator("#add-account").click();
  await page.locator("#wizard-next").click();
  await page.locator("#wizard-name").fill("草稿账号");
  await page.locator("#wizard-input").fill("draft-test-key");
  await page.screenshot({
    path: "test-results/studio-wizard.png",
    fullPage: true,
  });
  await page.locator("#wizard-next").click();
  await page.waitForFunction(() =>
    document.querySelector("#wizard-status").textContent.includes("桌面应用"),
  );
  assert.equal(await page.locator("#accounts button").count(), 7);
  assert.equal(
    await page.locator("#wizard-input").inputValue(),
    "draft-test-key",
  );
  await page.locator("#wizard-back").click();
  await page.locator("#wizard-next").click();
  assert.equal(await page.locator("#wizard-input").inputValue(), "draft-test-key");
  await page.locator("#wizard-close").click();
  assert.deepEqual(errors, []);
  const desktopPage = await browser.newPage();
  desktopPage.on("pageerror", (error) => errors.push(error.message));
  await desktopPage.addInitScript(() => {
    window.probeCommits = [];
    window.savedProbeAccounts = [];
    window.__TAURI_INTERNALS__ = {
      invoke: async (command, args) => {
        if (command === "account_list") return window.savedProbeAccounts;
        if (
          ["templates_migrate_v3", "templates_read", "oauth_profiles"].includes(
            command,
          )
        )
          return [];
        if (command === "credential_import_cancel") return true;
        if (command === "credential_import_probe") {
          window.probeCommits.push(!!args.commit);
          const report = {
            ok: true,
            data: {
              metrics: [
                {
                  tag: "balance.CNY.total_balance",
                  label: "人民币余额",
                  value: 12.34,
                  unit: "CNY",
                },
              ],
            },
          };
          if (args.commit) window.savedProbeAccounts.push(args.account);
          return { account: args.account, report };
        }
        if (command === "render_card")
          return {
            width: args.layout.width,
            height: args.layout.height,
            encoding: "mono1-msb-black-hex",
            pixels: "00".repeat(
              Math.ceil((args.layout.width * args.layout.height) / 8),
            ),
          };
        throw Error("Unexpected test IPC: " + command);
      },
    };
  });
  await desktopPage.goto(
    `http://127.0.0.1:${server.httpServer.address().port}`,
  );
  await desktopPage.locator("#app:not([inert])").waitFor();
  await desktopPage.locator("#dashboard-add").click();
  await desktopPage.locator("#wizard-next").click();
  await desktopPage.locator("#wizard-name").fill("验证后保存");
  await desktopPage.locator("#wizard-input").fill("fixture-only-key");
  await desktopPage.locator("#wizard-next").click();
  await desktopPage.getByRole("button", { name: "确认保存", exact: true }).waitFor();
  assert.equal(await desktopPage.locator("#accounts button").count(), 0);
  assert.deepEqual(await desktopPage.evaluate(() => window.probeCommits), [
    false,
  ]);
  await desktopPage.locator("#wizard-remark").fill("确认阶段备注");
  await desktopPage.locator("#wizard-next").click();
  await desktopPage.locator(".account-wizard").waitFor({ state: "hidden" });
  assert.equal(await desktopPage.locator("#accounts button").count(), 1);
  assert.deepEqual(await desktopPage.evaluate(() => window.probeCommits), [
    false,
    true,
  ]);
  assert.equal(
    await desktopPage.locator("#account-name").inputValue(),
    "验证后保存",
  );
  assert.equal(
    await desktopPage.locator("#account-remark").inputValue(),
    "确认阶段备注",
  );
  assert.deepEqual(errors, []);
  await desktopPage.close();
  console.log(
    "PASS studio: navigation, account tree, deployment, native-only canvas, wizard failures retain drafts, successful probe saves only after confirmation",
  );
} finally {
  await browser.close();
  await server.close();
}
