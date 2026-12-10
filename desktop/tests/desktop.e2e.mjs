import { spawn } from "node:child_process";
import { chromium } from "playwright-core";
import { mkdtemp, mkdir } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { createServer as createSocket } from "node:net";
const reservation = createSocket();
await new Promise((resolve, reject) => {
  reservation.once("error", reject);
  reservation.listen(0, "127.0.0.1", resolve);
});
const debugPort = reservation.address().port;
await new Promise((resolve) => reservation.close(resolve));
const profile = await mkdtemp(join(tmpdir(), "aqm-webview-test-"));
const child = spawn(
  resolve(
    process.env.AQM_DESKTOP_EXE ?? "src-tauri/target/release/manapool.exe",
  ),
  [],
  {
    windowsHide: true,
    stdio: "pipe",
    env: {
      ...process.env,
      AQM_TEST_DISABLE_AUTO_REFRESH: "1",
      WEBVIEW2_USER_DATA_FOLDER: profile,
      WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${debugPort}`,
    },
  },
);
let browser, page;
const createdAccounts = [];
try {
  let endpoint;
  for (let i = 0; i < 60; i++) {
    if (child.exitCode !== null)
      throw new Error("Desktop exited: " + child.exitCode);
    try {
      const r = await fetch(`http://127.0.0.1:${debugPort}/json/version`);
      if (r.ok) {
        endpoint = await r.json();
        break;
      }
    } catch {}
    await new Promise((r) => setTimeout(r, 500));
  }
  assert(endpoint?.webSocketDebuggerUrl, "WebView2 debug endpoint unavailable");
  browser = await chromium.connectOverCDP(endpoint.webSocketDebuggerUrl);
  for (let i = 0; i < 40; i++) {
    page = browser
      .contexts()
      .flatMap((c) => c.pages())
      .find((p) => p.url().includes("tauri.localhost"));
    if (page) break;
    await new Promise((r) => setTimeout(r, 250));
  }
  assert(page, "Embedded release page did not load");
  await page.locator("#app:not([inert])").waitFor();
  assert.equal(
    await page.evaluate(() => Boolean(window.__TAURI_INTERNALS__)),
    true,
  );
  const selectAccount = async (id) => {
    await page.locator('[data-page="accounts"]').click();
    const node = page.locator(`[data-account="${id}"]`);
    await node.click();
    await page.locator('[data-account-tab="design"]').click();
  };
  const debug = async () => {
    await page.locator('[data-page="settings"]').click();
    await page.locator('[data-settings-open="logs"]').click();
    await page.locator(".studio-debug").evaluate((el) => (el.open = true));
  };
  const replay = async () =>
    page.locator("#v-replay").evaluate((el) => el.click());
  await page.locator("#app:not([inert])").waitFor();
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="connection"]').click();
  await page.locator("#scan").click();
  await page.locator("#app:not([inert])").waitFor();
  const message = await page.locator("#message").textContent();
  assert.match(message, /未发现 HID 设备|发现 \d+ 台设备/);
  const existingIds = new Set(
    (
      await page.evaluate(() =>
        window.__TAURI_INTERNALS__.invoke("account_list"),
      )
    ).map((a) => a.id),
  );
  for (const provider of ["deepseek", "codex", "claude", "antigravity"]) {
    const id = "acc_" + randomUUID().replaceAll("-", "");
    assert(!existingIds.has(id), "Generated test ID unexpectedly exists");
    // Track the exact ID before IPC so assertion/response failures still clean up only this fixture.
    const account = {
      id,
      provider,
      account_name: provider + "@example.test",
      remark: "desktop replay fixture",
      enabled: true,
    };
    createdAccounts.push(account);
    await page.evaluate(
      (account) =>
        window.__TAURI_INTERNALS__.invoke("account_save", { account }),
      account,
    );
    await page.reload();
    await page.locator("#app:not([inert])").waitFor();
    await selectAccount(id);
    if (provider === "antigravity") {
      await page.locator("#v-fake").evaluate((e) => {
        e.value = JSON.stringify({ access_token: "fixture-only" });
      });
      await page.locator("#v-fixtures").evaluate((e) => {
        const fixtures = JSON.parse(e.value);
        delete fixtures[0].body.cloudaicompanionProject;
        e.value = JSON.stringify(fixtures);
      });
    }
    await replay();
    await page.waitForFunction(() =>
      document.querySelector("#message").textContent.includes("离线回放完成"),
    );
    const report = JSON.parse(await page.locator("#v-report").textContent());
    assert.equal(report.ok, true, JSON.stringify(report));
    assert.equal(report.source, "replay");
    assert.equal(report.runtime_abi, 2);
    assert.equal(
      report.trace.length,
      provider === "antigravity" ? 3 : provider === "codex" ? 2 : 1,
    );
    assert(Array.isArray(report.data.metrics));
    assert(report.data.metrics.length > 0);
    if (provider === "codex") {
      assert.equal(report.data.subscription.plan, "plus");
      assert.equal(
        report.data.metrics.find(
          (m) => m.tag === "reset_credits.available_count",
        ).value,
        3,
      );
      assert.equal(
        report.data.metrics.find(
          (m) => m.tag === "reset_credits.next_expires_at",
        ).value,
        4086059400,
      );
      await page.locator("#recommended-layout").click();
      await replay();
      await page.waitForFunction(() =>
        document.querySelector("#message").textContent.includes("离线回放完成"),
      );
      await mkdir("test-results", { recursive: true });
      await page
        .locator("#editor-pixels")
        .screenshot({ path: "test-results/codex-card.png" });
    }
    const pixels = await page.locator("#v-canvas").evaluate((c) => {
      const data = c
        .getContext("2d")
        .getImageData(0, 0, c.width, c.height).data;
      return {
        width: c.width,
        height: c.height,
        black: Array.from(data).filter((v, i) => i % 4 === 0 && v === 0).length,
      };
    });
    assert.equal(pixels.width, 178);
    assert.equal(pixels.height, 138);
    assert(pixels.black > 10);
    await page.waitForFunction(() =>
      document
        .querySelector("#editor-preview-status")
        .textContent.startsWith("共享 LVGL 像素预览"),
    );
    const samePixels = await page.evaluate(() => {
      const editor = document.querySelector("#editor-pixels"),
        verified = document.querySelector("#v-canvas");
      const a = editor
        .getContext("2d")
        .getImageData(0, 0, editor.width, editor.height).data;
      const b = verified
        .getContext("2d")
        .getImageData(0, 0, verified.width, verified.height).data;
      return a.length === b.length && a.every((v, i) => v === b[i]);
    });
    assert(
      samePixels,
      provider +
        ": editor must use exactly the same native pixels as query verification",
    );
    await mkdir("test-results", { recursive: true });
    await page
      .locator("#editor-pixels")
      .screenshot({ path: `test-results/${provider}-card-v3.png` });
  }
  await debug();
  await page.locator("#v-hosts").fill("wrong.example.com");
  await replay();
  await page.waitForFunction(() =>
    document.querySelector("#v-source").textContent.includes("失败"),
  );
  const denied = JSON.parse(await page.locator("#v-report").textContent());
  assert.equal(denied.error, "HTTP_POLICY");
  const deepseek = createdAccounts.find((a) => a.provider === "deepseek");
  await selectAccount(deepseek.id);
  await replay();
  await page.waitForFunction(() =>
    document.querySelector("#message").textContent.includes("离线回放完成"),
  );
  const other = createdAccounts.find((a) => a.provider === "codex");
  const assertBlank = async () => {
    assert.equal(
      await page.locator("#v-source").textContent(),
      "尚未验证当前账号",
    );
    assert.equal(
      await page.locator("#v-report").textContent(),
      "当前账号尚未发起查询",
    );
    assert.equal(await page.locator("#v-evidence").textContent(), "");
    assert.equal(await page.locator("#message").textContent(), "");
    for (const id of ["v-canvas", "v-device-canvas"])
      assert.equal(
        await page
          .locator("#" + id)
          .evaluate((c) =>
            Array.from(
              c.getContext("2d").getImageData(0, 0, c.width, c.height).data,
            ).every((v) => v === 255),
          ),
        true,
      );
  };
  await selectAccount(other.id);
  await assertBlank();
  await page.locator("#v-zoom").evaluate((el) => {
    el.value = "2";
    el.dispatchEvent(new Event("change"));
  });
  await assertBlank();
  await selectAccount(deepseek.id);
  await assertBlank();
  await replay();
  await page.waitForFunction(() =>
    document.querySelector("#message").textContent.includes("离线回放完成"),
  );
  await mkdir("test-results", { recursive: true });
  await debug();
  await page
    .locator(".studio-debug")
    .screenshot({ path: "test-results/workbench.png" });
  await page.locator('[data-page="accounts"]').click();
  await page.locator(`[data-account="${deepseek.id}"]`).click();
  await page.locator('[data-account-tab="design"]').click();
  await page.screenshot({ path: "test-results/desktop.png" });
  console.log(
    "PASS desktop: native HID IPC, four provider Lua replay, editor pixels identical to native LVGL verification, host-policy rejection, account switch isolation",
  );
} finally {
  try {
    if (page && !page.isClosed()) {
      for (const { id } of createdAccounts) {
        try {
          await page.evaluate(
            (id) => window.__TAURI_INTERNALS__.invoke("account_delete", { id }),
            id,
          );
        } catch (error) {
          if (!String(error).includes("ACCOUNT_NOT_FOUND")) {
            console.error(
              "Test fixture cleanup failed for " + id + ": " + error,
            );
            process.exitCode = 1;
          }
        }
      }
    } else if (createdAccounts.length) {
      console.error(
        "Cannot clean test fixture accounts: native page unavailable",
      );
      process.exitCode = 1;
    }
  } finally {
    try {
      if (browser) await browser.close();
    } finally {
      child.kill();
    }
  }
}
