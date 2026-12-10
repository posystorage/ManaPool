import { chromium } from "playwright-core";
import assert from "node:assert/strict";
import { mkdir } from "node:fs/promises";
import { createTestServer } from "./test-server.mjs";
const server = await createTestServer();
const browser = await chromium.launch({
  channel: process.env.AQM_BROWSER ?? "msedge",
  headless: true,
});
try {
  const page = await browser.newPage({
      viewport: { width: 1440, height: 1100 },
    }),
    errors = [];
  page.on("pageerror", (error) => errors.push(error.message));
  const openEditor = async id => {
    await page.locator('[data-page="accounts"]').click();
    await page.locator(`[data-account="${id}"]`).click();
    await page.locator('[data-account-tab="design"]').click();
  };
  const currentId = () =>
    page.locator("#accounts button.active").getAttribute("data-account");
  const draft = async () =>
    page.evaluate(
      (id) => JSON.parse(localStorage.getItem("aqm.account-drafts"))[id],
      await currentId(),
    );
  const add = async (provider, remark) => {
    // Fixture setup bypasses the real-network import wizard, tested separately.
    const id = await page.evaluate(
      ({ provider, remark }) => {
        const accounts = JSON.parse(
            localStorage.getItem("aqm.accounts") || "[]",
          ),
          id = "acc_" + crypto.randomUUID().replaceAll("-", "");
        accounts.push({
          id,
          provider,
          remark,
          account_name: provider + " fixture",
          enabled: true,
        });
        localStorage.setItem("aqm.accounts", JSON.stringify(accounts));
        return id;
      },
      { provider, remark },
    );
    await page.reload();
    await page.locator("#app:not([inert])").waitFor();
    await openEditor(id);
    return id;
  };
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator("#app:not([inert])").waitFor();
  assert.equal(await page.locator("#accounts button").count(), 0);
  await page.locator("#dashboard-add").waitFor();
  const first = await add("deepseek", "工作账号");
  for (const width of [760, 800, 850, 1024, 1440]) {
    const viewport = { width, height: width < 1440 ? 720 : 900 };
    await page.setViewportSize(viewport);
    for (const size of ["0", "1"]) {
      await page.locator("#size").selectOption(size);
      for (const zoom of ["1", "2"]) {
        await page.locator("#editor-zoom").selectOption(zoom);
        if (width <= 850) assert.equal(await page.locator('[data-account-view="design"]').evaluate(
          design => getComputedStyle(design).gridTemplateColumns.split(" ").length), 1);
        const fit = await page.locator(".card-scroll").evaluate(view => ({
          vertical: view.scrollHeight - view.clientHeight,
          horizontal: view.scrollWidth - view.clientWidth,
          workspaceOverflow: document.querySelector(".workspace").scrollWidth - document.querySelector(".workspace").clientWidth,
        }));
        assert(fit.vertical <= 1 && fit.workspaceOverflow <= 1, JSON.stringify({viewport, size, zoom, fit}));
        if (zoom === "1" || viewport.width === 1440) assert(fit.horizontal <= 1, JSON.stringify({viewport, size, zoom, fit}));
      }
    }
  }
  await page.locator("#size").selectOption("0");
  await page.locator("#editor-zoom").selectOption("1");
  assert.match(
    await page.locator("#editor-preview-status").textContent(),
    /未验证.*没有共享 LVGL/,
  );
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  assert.equal(
    await page.locator("#editor-pixels").evaluate((canvas) => canvas.width),
    186,
  );
  assert.equal(
    await page
      .locator("#card .hit-overlay")
      .evaluateAll((elements) => elements.map((el) => el.textContent).join("")),
    "",
  );
  assert.equal((await draft()).layout.schema, "aqm.card/v3");
  await page.locator('[data-account-tab="settings"]').click();
  await page.locator("#account-name").fill("first@example.com");
  await page.locator("#save-account").click();
  await page.locator("#app:not([inert])").waitFor();
  await page.locator('[data-account-tab="design"]').click();
  const identity = page.locator('.hit-overlay[aria-label*="display_name"]');
  await identity.click();
  await page.getByLabel("横向位置", { exact: true }).fill("17");
  await page.getByLabel("横向位置", { exact: true }).press("Tab");
  assert.equal((await draft()).autoLayout, false);
  const second = await add("deepseek", "");
  assert.notEqual(first, second);
  assert.notEqual(
    (await draft()).layout.widgets.find(
      (widget) => widget.binding === "display_name",
    ).x,
    17,
  );
  await openEditor(first);
  assert.equal(
    await page.locator("#account-name").inputValue(),
    "first@example.com",
  );
  assert.equal(await page.locator("#account-remark").inputValue(), "工作账号");
  assert.equal(
    (await draft()).layout.widgets.find(
      (widget) => widget.binding === "display_name",
    ).x,
    17,
  );
  await page.locator("#save-template").click();
  await page.locator("dialog input").fill("v3工作模板");
  await page
    .locator("dialog")
    .getByRole("button", { name: "确定", exact: true })
    .click();
  await page.locator("#app:not([inert])").waitFor();
  const saved = await page.evaluate(() =>
    JSON.parse(localStorage.getItem("aqm.templates")),
  );
  assert.equal(saved[0].provider, "deepseek");
  assert.equal(saved[0].layout.schema, "aqm.card/v3");
  await page.locator("#editor-zoom").selectOption("2");
  await page.locator("#size").selectOption("1");
  assert.equal(
    await page.locator("#card").evaluate((el) => el.style.width),
    "764px",
  );
  await page.locator("#editor-zoom").selectOption("1");
  assert.equal(
    await page.locator("#card").evaluate((el) => el.style.width),
    "382px",
  );
  await page.locator("#templates").selectOption(saved[0].id);
  await page.locator("#use-template").click();
  assert.equal(await page.locator("#size").inputValue(), "0");
  await page.locator("#editor-zoom").selectOption("2");
  const claude = await add("claude", "");
  assert(
    !(await page
      .locator("#templates")
      .textContent()
      .then((value) => value.includes("v3工作模板"))),
  );
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await page.locator("#oauth-auth").isVisible(), true);
  assert.equal(await page.locator("#api-key-auth").isVisible(), false);
  await page.locator('[data-account-tab="design"]').click();
  assert(
    (await draft()).layout.widgets.some(
      (widget) => widget.binding === "display_name",
    ),
  );
  await openEditor(first);
  const metrics = [
    {
      tag: "balance.CNY.total_balance",
      label: "人民币余额",
      value: 12.34,
      unit: "CNY",
    },
    {
      tag: "balance.USD.total_balance",
      label: "美元余额",
      value: 2.5,
      unit: "USD",
    },
    {
      tag: "balance.CNY.granted_balance",
      label: "赠送余额",
      value: 1,
      unit: "CNY",
    },
  ];
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-settings-open="logs"]').click();
  await page.locator(".studio-debug > summary").click();
  await page.locator("#v-hosts").fill("restricted.example.test");
  await openEditor(first);
  await page.locator('[data-account-tab="settings"]').click();
  await page.locator("#v-interval").fill("900");
  await page.locator('[data-account-tab="design"]').click();
  await page.evaluate(
    ({ account, metrics }) =>
      document.dispatchEvent(
        new CustomEvent("aqm-metrics", {
          detail: { account, metrics, data: { now: 1800000000 } },
        }),
      ),
    { account: first, metrics },
  );
  assert.equal((await draft()).hosts, "restricted.example.test");
  assert.equal((await draft()).interval, "900");
  await page.locator("#templates").selectOption("builtin-deepseek-narrow");
  await page.locator("#use-template").click();
  assert.deepEqual(
    [
      ...new Set(
        (await draft()).layout.widgets
          .map((widget) => widget.metric_tag)
          .filter(Boolean),
      ),
    ].sort(),
    ["balance.CNY.total_balance"],
  );
  await page.locator("#templates").selectOption("builtin-deepseek-detail");
  await page.locator("#use-template").click();
  assert.deepEqual(
    [
      ...new Set(
        (await draft()).layout.widgets
          .map((widget) => widget.metric_tag)
          .filter(Boolean),
      ),
    ].sort(),
    ["balance.CNY.granted_balance", "balance.CNY.total_balance"],
  );
  await page.locator('[data-add="value"]').click();
  const newId = (await draft()).layout.widgets.at(-1).id,
    value = page.locator(`[data-id="${newId}"]`);
  assert.equal((await draft()).layout.widgets.at(-1).metric_tag, undefined);
  assert.equal(
    await page
      .getByLabel("字号", { exact: true })
      .locator('option[value="10"]')
      .count(),
    0,
  );
  await page
    .getByLabel("已获取的指标", { exact: true })
    .selectOption("balance.USD.total_balance");
  await page.getByLabel("字号", { exact: true }).selectOption("12");
  assert.equal((await draft()).layout.widgets.at(-1).font, 12);
  await page.getByLabel("显示控件", { exact: true }).uncheck();
  assert.equal(await value.count(), 0);
  await page.getByLabel("显示控件", { exact: true }).check();
  await value.locator(".resize-handle").scrollIntoViewIfNeeded();
  const oldWidth = await value.evaluate((el) => parseFloat(el.style.width)),
    handle = await value.locator(".resize-handle").boundingBox();
  assert(handle);
  await page.mouse.move(
    handle.x + handle.width / 2,
    handle.y + handle.height / 2,
  );
  await page.mouse.down();
  await page.mouse.move(
    handle.x + handle.width / 2 + 20,
    handle.y + handle.height / 2 + 4,
  );
  await page.mouse.up();
  assert.equal(
    await value.evaluate((el) => parseFloat(el.style.width)),
    oldWidth + 20,
  );
  const bound = (await draft()).layout.widgets.at(-1);
  assert.equal(bound.metric_tag, "balance.USD.total_balance");
  await openEditor(second);
  await page.evaluate(
    (account) =>
      document.dispatchEvent(
        new CustomEvent("aqm-metrics", {
          detail: {
            account,
            metrics: [
              { tag: "stale", label: "旧结果", value: 999, unit: "USD" },
            ],
          },
        }),
      ),
    first,
  );
  assert(!(await draft()).metrics?.some((metric) => metric.tag === "stale"));
  await openEditor(first);
  assert.equal(
    (await draft()).layout.widgets.at(-1).metric_tag,
    bound.metric_tag,
  );
  await page.reload();
  await page.locator("#app:not([inert])").waitFor();
  await openEditor(first);
  assert.equal((await draft()).layout.widgets.at(-1).id, newId);
  assert.match(await page.locator("#templates").textContent(), /v3工作模板/);
  await page.evaluate(() =>
    localStorage.removeItem("aqm.layout-v3-migrated.local"),
  );
  await page.reload();
  await page.locator("#app:not([inert])").waitFor();
  await openEditor(first);
  assert.equal((await draft()).layout.widgets.at(-1).id, newId);
  assert.match(await page.locator("#templates").textContent(), /v3工作模板/);
  await openEditor(claude);
  await page.locator('[data-account-tab="settings"]').click();
  await page.locator("#delete-account").click();
  const confirmation = page.locator("dialog.removal-confirmation");
  assert.equal(await confirmation.locator("input").count(), 0);
  await confirmation.getByRole("button", { name: "继续", exact: true }).click();
  await confirmation.getByRole("button", { name: "确认删除本地账号", exact: true }).click();
  await page.locator("#app:not([inert])").waitFor();
  assert.equal(await page.locator("#accounts button").count(), 2);
  const codex = await add("codex", "单周账号");
  await page.evaluate(
    (account) =>
      document.dispatchEvent(
        new CustomEvent("aqm-metrics", {
          detail: {
            account,
            metrics: [
              {
                tag: "general.primary_window",
                label: "周额度",
                pool: "general",
                window: "week",
                value: 60,
                unit: "%",
                remaining_percent: 60,
                reset_at: 1800003600,
              },
              {
                tag: "reset_credits.available_count",
                label: "重置卡",
                value: 0,
                unit: "次",
              },
            ],
          },
        }),
      ),
    codex,
  );
  assert(
    !(await draft()).layout.widgets.some((widget) => widget.text === "5小时"),
  );
  assert.deepEqual(
    (await draft()).layout.widgets.filter(
      (widget) =>
        widget.visible_when_positive === "reset_credits.available_count",
    ).map(widget => widget.id).sort(),
    ["credits", "credits_divider", "credits_expiry", "credits_label"],
  );
  await page.locator('[data-id="credits_expiry"]').click();
  await page.getByLabel("日期时区偏移", { exact: true }).fill("345");
  await page.getByLabel("日期时区偏移", { exact: true }).press("Tab");
  assert.match(await page.locator("#properties").textContent(), /UTC\+05:45/);
  assert.equal(
    (await draft()).layout.widgets.find(
      (widget) => widget.binding === "date_time",
    ).utc_offset_minutes,
    345,
  );
  await page.getByLabel("日期时区偏移", { exact: true }).fill("841");
  await page.getByLabel("日期时区偏移", { exact: true }).press("Tab");
  assert.equal(
    (await draft()).layout.widgets.find(
      (widget) => widget.binding === "date_time",
    ).utc_offset_minutes,
    345,
  );
  await page.getByLabel("正值时显示", { exact: true }).fill("invalid tag");
  await page.getByLabel("正值时显示", { exact: true }).press("Tab");
  assert.equal(
    (await draft()).layout.widgets.find(
      (widget) => widget.binding === "date_time",
    ).visible_when_positive,
    "reset_credits.available_count",
  );
  await mkdir("test-results", { recursive: true });
  await page.screenshot({ path: "test-results/editor.png", fullPage: true });
  assert.deepEqual(errors, []);
  console.log(
    "PASS v3 editor: preview state, account/template isolation, bindings/resize, Codex weekly/date timezone and positive conditions",
  );
} finally {
  await browser.close();
  await server.close();
}
