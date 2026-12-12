import { chromium } from "playwright-core";
import { createTestServer } from "./test-server.mjs";
import assert from "node:assert/strict";
const server = await createTestServer();
const browser = await chromium.launch({ channel: "msedge", headless: true });
try {
  const page = await browser.newPage();
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  await page.route('**/*', route => new URL(route.request().url()).hostname === '127.0.0.1' ? route.continue() : route.abort());
  await page.clock.install({ time: new Date("2026-10-20T00:00:00Z") });
  await page.addInitScript(() => {
    const accounts = ["a", "b"].map((x) => ({
      id: "acc_" + x,
      provider: "deepseek",
      account_name: x + "@example.test",
      remark: "",
      enabled: true,
    }));
    accounts.push({
      id: "acc_c",
      provider: "antigravity",
      account_name: "c@example.test",
      remark: "",
      enabled: true,
    });
    accounts.push({ ...accounts[2], id: "acc_d", provider: "claude", account_name: "d@example.test" });
    accounts.push({ ...accounts[2], id: "acc_e", provider: "grok", account_name: "e@example.test" });
    const sessions = new Map();
    const auth = window.auth = { polls: [], completed: [], cancellations: [], replies: [] };
    document.addEventListener("aqm-auth-changed", event => auth.completed.push(event.detail?.account));
    window.__TAURI_INTERNALS__ = {
      invoke: async (command, args) => {
        if (command === "desktop_auto_refresh_allowed") return false;
        if (command === "export_diagnostic") {
          window.exportedDiagnostic = JSON.stringify(args.report);
          return "test-results/diagnostic.json";
        }
        if (command === "account_list") return accounts;
        if (command === "devices" || command === "lan_discover") return [];
        if (command === "credential_status") return { state: "missing" };
        if (command === "oauth_profiles") return [{ provider: "claude" }, { provider: "antigravity" }];
        if (command === "oauth_start" || command === "provider_login_start") {
          const session = "fixture-" + sessions.size;
          sessions.set(session, args.account);
          return { session, manual: args.account === "acc_d", expires_in: auth.ttl ?? 300 };
        }
        if (command === "oauth_cancel" || command === "provider_login_cancel") {
          auth.cancellations.push(sessions.get(args.session));
          return;
        }
        if (command === "oauth_finish" || command === "provider_login_status") {
          const account = sessions.get(args.session);
          auth.polls.push(account);
          const reply = auth.replies.shift();
          if (reply === "hold") return new Promise(resolve => {
            auth.complete = () => resolve({ state: "complete", account });
          });
          if (reply === "invalid") throw Error("OAUTH_INVALID_CALLBACK");
          if (reply === "expired") throw Error("PROVIDER_LOGIN_SESSION");
          return { state: reply ?? "waiting", account, callback_received: !!args.callbackUrl };
        }
        if (
          command === "templates_migrate_v3" ||
          command === "templates_read"
        )
          return [];
        if (command === "run_query")
          return new Promise((resolve, reject) => {
            window.pendingQuery = resolve;
            window.rejectQuery = reject;
          });
        if (command === "antigravity_prepare")
          return new Promise((resolve, reject) => {
            window.prepareAccount = args.account;
            window.pendingPrepare = { resolve, reject };
          });
        if (command === "render_card") {
          const result = {
            width: args.layout.width,
            height: args.layout.height,
            pixels: "ff".repeat(
              Math.ceil((args.layout.width * args.layout.height) / 8),
            ),
            encoding: "mono1-msb-black-hex",
          };
          const primary = document.querySelector("#editor-pixels");
          if (window.holdEditor && args.data.marker !== "workbench" &&
              args.layout.width === primary?.width && args.layout.height === primary.height)
            return new Promise((resolve, reject) => {
              window.editorFrames ??= [];
              window.editorFrames.push({
                account: args.data.account.id,
                resolve: () => resolve(result),
                reject,
              });
            });
          if (window.holdRender && args.data.marker === "workbench")
            return new Promise((resolve) => {
              window.pendingRender = () => resolve(result);
            });
          return result;
        }
        throw new Error("Unexpected test IPC: " + command);
      },
    };
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator("#dashboard-cards button").first().click();
  await page.locator("#app:not([inert])").waitFor();
  await page.locator('[data-account-tab="design"]').click();
  await page.locator("#card.preview-ready").waitFor();
  assert.equal(
    await page
      .locator("#editor-pixels")
      .evaluate(
        (canvas) => canvas.getContext("2d").getImageData(0, 0, 1, 1).data[0],
      ),
    0,
  );
  assert.equal(
    await page
      .locator("#card .hit-overlay")
      .evaluateAll((elements) => elements.map((el) => el.textContent).join("")),
    "",
  );
  await page.locator(".studio-debug").evaluate((el) => (el.open = true));
  const select = async (id) => {
    await page.locator('[data-page="accounts"]').click();
    await page.locator(`[data-account="acc_${id}"]`).click();
    await page.locator('[data-account-tab="design"]').click();
  };
  const blank = async () => {
    assert.equal(
      await page.locator("#v-source").textContent(),
      "尚未验证当前账号",
    );
    assert.equal(await page.locator("#message").textContent(), "");
    for (const id of ["v-canvas", "v-device-canvas"])
      assert(
        await page
          .locator("#" + id)
          .evaluate((c) =>
            Array.from(
              c.getContext("2d").getImageData(0, 0, c.width, c.height).data,
            ).every((v) => v === 255),
          ),
      );
  };
  const result = {
    ok: true,
    data: {
      marker: "workbench",
      now: 1800000000,
      metrics: [
        {
          tag: "balance.CNY.total_balance",
          value: 4.32,
          label: "total",
          unit: "CNY",
        },
      ],
    },
  };
  // First show a successful image. Switching must clear it and the success report.
  await page.locator("#v-live").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await page.evaluate((r) => {
    window.pendingQuery(r);
    delete window.pendingQuery;
  }, result);
  await page.waitForFunction(() =>
    document.querySelector("#message").textContent.includes("验证通过"),
  );
  await select("b");
  await blank();
  await select("a");
  await blank();
  for (const r of [{ ok: false, error: "OLD_FAILURE" }, result]) {
    await page.locator("#v-live").evaluate((el) => el.click());
    await page.waitForFunction(() => window.pendingQuery);
    await select("b");
    await blank();
    await select("a");
    await blank();
    await page.evaluate((r) => {
      window.pendingQuery(r);
      delete window.pendingQuery;
    }, r);
    await page.evaluate(
      () => new Promise((resolve) => setTimeout(resolve, 30)),
    );
    await blank();
  }
  // Persist the initiating account's terminal result even while another account
  // is visible; neither a failed report nor an IPC failure may leave it loading.
  const saved = id => page.evaluate(id => JSON.parse(localStorage.getItem('aqm.account-drafts'))[id], id);
  await page.locator("#v-live").evaluate(el => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await select("b");
  const beforeBusy = await saved("acc_b");
  await page.locator("#v-live").evaluate(el => el.click());
  await page.waitForFunction(() => document.querySelector("#message").textContent.includes("正在查询"));
  assert.deepEqual(await saved("acc_b"), beforeBusy, "A rejected click must leave B's state untouched");
  await page.evaluate(r => { window.pendingQuery(r); delete window.pendingQuery; }, result);
  await page.waitForFunction(() => JSON.parse(localStorage.getItem("aqm.account-drafts")).acc_a.queryState === "success");
  for (const outcome of ['success', 'report-error', 'ipc-error']) {
    await select('a');
    await page.locator('#v-live').evaluate(el => el.click());
    await page.waitForFunction(() => window.pendingQuery);
    assert.equal((await saved('acc_a')).queryState, 'loading');
    await select('b');
    const other = await saved('acc_b');
    await page.evaluate(outcome => {
      if (outcome === 'ipc-error') window.rejectQuery(Error('HTTP_TRANSPORT'));
      else window.pendingQuery(outcome === 'success'
        ? {ok:true,queried_at:1800000010,data:{metrics:[{tag:'balance.CNY.total_balance',value:17.5,label:'余额',unit:'CNY'}]}}
        : {ok:false,error:'HTTP_UNAUTHORIZED'});
      delete window.pendingQuery; delete window.rejectQuery;
    }, outcome);
    await page.waitForFunction(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_a.queryState !== 'loading');
    const finished = await saved('acc_a');
    assert.equal(finished.queryState, outcome === 'success' ? 'success' : 'error');
    assert.equal(finished.metrics[0].value, 17.5, 'Failures must retain the last successful quota');
    assert.deepEqual(await saved('acc_b'), other, 'Background completion must not change the visible account');
    await blank();
  }
  // A new preview invalidates painting, not the account's query result.
  await select('a');
  await page.locator('#v-live').evaluate(el => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await page.locator('#v-preview').evaluate(el => el.click());
  await page.waitForFunction(() => document.querySelector('#v-source').textContent.includes('示例排版'));
  await page.evaluate(r => { window.pendingQuery(r); delete window.pendingQuery; }, result);
  await page.waitForFunction(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_a.queryState === 'success');
  assert.equal((await saved('acc_a')).metrics[0].value, 17.5, 'An untimed result must not replace a later timestamped sample');
  assert.equal((await saved('acc_a')).queriedAt, 1800000010);
  assert.match(await page.locator('#v-source').textContent(), /示例排版/);
  // Query completes, but native rendering returns only after navigating away and back.
  await page.evaluate(() => {
    window.holdRender = true;
  });
  await page.locator("#v-live").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await page.evaluate((r) => {
    window.pendingQuery(r);
    delete window.pendingQuery;
  }, result);
  await page.waitForFunction(() => window.pendingRender);
  await select("b");
  await select("a");
  await page.evaluate(() => window.pendingRender());
  await page.evaluate(() => new Promise((resolve) => setTimeout(resolve, 30)));
  await blank();
  await page.evaluate(() => {
    window.holdRender = false;
  });
  await select("c");
  await page.locator("#antigravity-prepare").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingPrepare);
  assert.equal(await page.evaluate(() => window.prepareAccount), "acc_c");
  assert(await page.locator("#antigravity-prepare").isDisabled());
  await select("b");
  assert(await page.locator("#antigravity-prepare").isHidden());
  await page.evaluate(() => {
    window.pendingPrepare.resolve({ ready: true });
    delete window.pendingPrepare;
  });
  await blank();
  await select("c");
  assert.match(
    await page.locator("#antigravity-prepare-status").textContent(),
    /项目已就绪/,
  );
  await page.locator("#antigravity-prepare").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingPrepare);
  await page.evaluate(() => {
    window.pendingPrepare.resolve({ ready: false, status: "PROJECT_PENDING" });
    delete window.pendingPrepare;
  });
  await page.waitForFunction(() =>
    document
      .querySelector("#antigravity-prepare-status")
      .textContent.includes("PROJECT_PENDING"),
  );
  await page.locator("#antigravity-prepare").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingPrepare);
  await page.evaluate(() => {
    window.pendingPrepare.reject("AUTH_OWNED_BY_DEVICE_OR_TRANSFER_PENDING");
    delete window.pendingPrepare;
  });
  await page.waitForFunction(() =>
    document
      .querySelector("#antigravity-prepare-status")
      .textContent.includes("认证已移交"),
  );
  await page.locator('[data-account-tab="overview"]').click();
  await page.locator("#overview-refresh").click();
  await page.waitForFunction(() => window.pendingQuery);
  await page.evaluate(() => {
    const metrics = ["3p-5h", "3p-weekly", "gemini-5h", "gemini-weekly"].map(pool => ({
      tag: `quota.${pool}`, pool, window: pool.endsWith("-5h") ? "5H" : "week",
      value: 80, unit: "%", remaining_percent: 80,
    }));
    window.pendingQuery({ ok: true, source: "desktop_live", data: { metrics } });
    delete window.pendingQuery;
  });
  const quotaFamilies = page.locator(".quota-overview-family");
  await quotaFamilies.nth(1).waitFor();
  assert.deepEqual(await quotaFamilies.locator("h3").allTextContents(), ["Gemini", "Claude"]);
  const [gemini, claude] = await Promise.all([quotaFamilies.nth(0).boundingBox(), quotaFamilies.nth(1).boundingBox()]);
  assert(gemini.x + gemini.width <= claude.x);
  const card = (await saved("acc_c")).layout;
  assert.deepEqual(card.widgets.filter(widget => /^pool\d+$/.test(widget.id)).map(widget => widget.text), ["Gemini", "Claude"]);
  await page.locator('[data-account-tab="design"]').click();
  await page.locator("#v-live").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await page.evaluate(() => {
    window.pendingQuery({
      ok: true,
      data: {
        status: "SUMMARY_RATE_LIMIT",
        now: 1800000000,
        metrics: [{ tag: "model.test", value: 50, label: "model", unit: "%" }],
      },
    });
    delete window.pendingQuery;
  });
  await page.waitForFunction(() =>
    document.querySelector("#v-source").textContent.includes("窗口汇总失败"),
  );
  assert.match(await page.locator("#message").textContent(), /频繁/);
  await page.locator("#v-live").evaluate((el) => el.click());
  await page.waitForFunction(() => window.pendingQuery);
  await page.evaluate(() => {
    window.pendingQuery({
      ok: false,
      error: "HTTP_TRANSPORT",
      source: "desktop_live",
      account: { account_name: "PRIVATE_EMAIL" },
      diagnostics: [
        {
          step: 1,
          status: 200,
          operation: "loadCodeAssist",
          host: "daily-cloudcode-pa.googleapis.com",
          method: "POST",
        },
        {
          step: 2,
          status: 200,
          error: "HTTP_RESPONSE_LIMIT",
          operation: "fetchAvailableModels",
          host: "daily-cloudcode-pa.googleapis.com",
          method: "POST",
          response_bytes: 60001,
        },
      ],
      trace: [{ step: 1, status: 200 }],
    });
    delete window.pendingQuery;
  });
  await page.waitForFunction(() =>
    document
      .querySelector("#v-log-summary")
      .textContent.includes("HTTP_RESPONSE_LIMIT"),
  );
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-settings-open="logs"]').click();
  assert(await page.locator("#v-log").isVisible());
  await page.locator("#v-export-log").click();
  await page.waitForFunction(() => window.exportedDiagnostic);
  const contents = await page.evaluate(() => window.exportedDiagnostic);
  const diagnostic = JSON.parse(contents);
  assert.equal(diagnostic.diagnostics[1].response_bytes, 60001);
  assert(!contents.includes("PRIVATE_EMAIL"));
  await select("b");
  assert(await page.locator("#v-export-log").isDisabled());
  assert(!(await page.locator("#v-log").isVisible()));
  // The primary editor must reject an old frame even when the user navigates back.
  await page.evaluate(() => {
    window.holdEditor = true;
    window.editorFrames = [];
  });
  await select("a");
  await page.waitForFunction(() => window.editorFrames.length === 1);
  await select("b");
  await page.waitForFunction(() => window.editorFrames.length === 2);
  await select("a");
  await page.waitForFunction(() => window.editorFrames.length === 3);
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  await page.evaluate(() => window.editorFrames[0].resolve());
  await page.evaluate(() => new Promise((resolve) => setTimeout(resolve, 30)));
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  await page.evaluate(() =>
    window.editorFrames[1].reject(Error("OLD_EDITOR_ERROR")),
  );
  await page.evaluate(() => new Promise((resolve) => setTimeout(resolve, 30)));
  assert.match(
    await page.locator("#editor-preview-status").textContent(),
    /正在生成/,
  );
  await page.evaluate(() => window.editorFrames[2].resolve());
  await page.locator("#card.preview-ready").waitFor();
  await page.locator('[data-add="badge"]').click();
  await page.waitForFunction(() => window.editorFrames.length === 4);
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  await page.evaluate(() =>
    window.editorFrames[3].reject(Error("CURRENT_EDITOR_ERROR")),
  );
  await page.waitForFunction(() =>
    document
      .querySelector("#editor-preview-status")
      .textContent.includes("生成失败"),
  );
  assert.equal(await page.locator("#card.preview-ready").count(), 0);
  await page.evaluate(() => { window.holdEditor = false; });
  const settings = async id => {
    await select(id);
    await page.locator('[data-account-tab="settings"]').click();
  };
  const login = page.locator("#oauth-login"), restart = page.locator("#oauth-restart");
  const cancel = page.locator("#oauth-cancel"), finish = page.locator("#oauth-finish");
  await settings("c");
  assert(await restart.isHidden());
  await page.evaluate(() => { window.auth.replies.push("hold"); });
  await login.click();
  await page.waitForFunction(() => window.auth.complete);
  await settings("d");
  assert(await restart.isHidden());
  await page.evaluate(() => window.auth.complete());
  assert.deepEqual(await page.evaluate(() => window.auth.completed), ["acc_c"]);
  assert(await login.isVisible());
  await settings("c");
  assert(await restart.isHidden());
  assert.match(await page.locator("#oauth-state").textContent(), /授权成功/);

  // Manual Claude callbacks must not race a background status check.
  await settings("d");
  await login.click();
  await finish.waitFor();
  await settings("c");
  assert(await finish.isHidden());
  await settings("d");
  assert(await restart.isVisible() && await finish.isVisible());
  await page.clock.fastForward(2000);
  assert.deepEqual(await page.evaluate(() => window.auth.polls), ["acc_c"]);
  await page.evaluate(() => window.auth.replies.push("invalid", "waiting", "complete"));
  await page.locator("#v-callback").fill("fixture-invalid");
  await finish.click();
  await page.clock.fastForward(2000);
  assert.deepEqual(await page.evaluate(() => window.auth.polls), ["acc_c", "acc_d"]);
  await page.locator("#v-callback").fill("fixture-code#fixture-state");
  await finish.click();
  await finish.waitFor({ state: "hidden" });
  assert.equal(await page.locator("#v-callback").inputValue(), "");
  await page.clock.fastForward(2000);
  await login.waitFor();
  assert.deepEqual(await page.evaluate(() => window.auth.completed), ["acc_c", "acc_d"]);
  assert(await restart.isHidden() && await cancel.isHidden());
  await page.evaluate(() => { window.auth.ttl = 3; });
  await login.click();
  await finish.waitFor();
  await page.clock.fastForward(4000);
  await login.waitFor();
  assert.match(await page.locator("#oauth-state").textContent(), /超时/);

  // Cancellation, a late successful reply and a backend-expired session all stop polling.
  await settings("e");
  await page.evaluate(() => { window.auth.ttl = 300; window.auth.replies.push("hold", "expired"); });
  await login.click();
  await cancel.click();
  await login.waitFor();
  await page.evaluate(() => window.auth.complete());
  await login.click();
  await page.waitForFunction(() => document.querySelector("#oauth-state").textContent.includes("超时"));
  await page.clock.fastForward(5000);
  assert.deepEqual(await page.evaluate(() => window.auth.cancellations), ["acc_e"]);
  assert.deepEqual(await page.evaluate(() => window.auth.polls), ["acc_c", "acc_d", "acc_d", "acc_d", "acc_e", "acc_e"]);
  assert.deepEqual(await page.evaluate(() => window.auth.completed), ["acc_c", "acc_d"]);

  // Isolate the workbench's own refresh notification from the sync module's listeners.
  const writes = await page.evaluate(async () => {
    const { mountWorkbench } = await import("/src/workbench.ts");
    const fixture = document.querySelector("#app").cloneNode(true);
    const get = id => fixture.querySelector("#" + id);
    const metadata = { id: "fixture", provider: "deepseek", enabled: true, account_name: "test", remark: "" };
    const layout = JSON.parse(localStorage.getItem("aqm.account-drafts")).acc_a.layout;
    const events = [];
    let fail = false, pending;
    const retry = () => events.push("retry");
    document.addEventListener("aqm-sync-preview-retry", retry);
    const invoke = window.__TAURI_INTERNALS__.invoke;
    window.__TAURI_INTERNALS__.invoke = async (command, args) => {
      if (command !== "device_request") return invoke(command, args);
      if (args.path !== "fixture-only") throw Error("unexpected device target");
      if (args.request.op === "hello") return { ok: true, result: { protocol: 3, device_id: "test-board" } };
      if (args.request.op === "record.get") return { ok: true, result: { revision: 0 } };
      if (args.request.op !== "record.put") throw Error("unexpected operation");
      events.push("candidate");
      if (fail) throw Error("interrupted");
      return { ok: true, result: { revision: 1 } };
    };
    try {
      mountWorkbench(fixture, {
        state: () => ({ account: metadata.id, metadata, provider: metadata.provider, layout,
          deviceId: "test-board", path: "fixture-only", script: "return function() end" }),
        queryOptions: () => ({}),
        oauth: { panel: get("oauth-auth"), status: get("oauth-state"), login: get("oauth-login"),
          finish: get("oauth-finish"), cancel: get("oauth-cancel"), restart: get("oauth-restart") },
        syncAccount: async () => { events.push("account"); return 1; },
        pushAccount: async () => { events.push("push"); if (fail) throw Error("interrupted"); },
        work: run => pending = run().catch(error => events.push(error.message)),
      });
      for (fail of [false, true]) {
        get("v-stage").click();
        await pending;
        get("v-activate").click();
        await pending;
      }
      return events;
    } finally {
      window.__TAURI_INTERNALS__.invoke = invoke;
      document.removeEventListener("aqm-sync-preview-retry", retry);
    }
  });
  assert.deepEqual(writes, [
    "account", "candidate", "retry", "push", "retry",
    "account", "candidate", "retry", "interrupted", "push", "retry", "interrupted",
  ]);
  assert.deepEqual(errors, []);
  console.log(
    "PASS preview races, quota display, account-bound OAuth, cancellation and diagnostic write notifications",
  );
} finally {
  await browser.close();
  await server.close();
}
