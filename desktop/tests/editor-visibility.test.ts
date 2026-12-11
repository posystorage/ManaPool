import assert from "node:assert/strict";
import test from "node:test";
import type { Metric } from "../src/accounts.ts";
import type { Widget } from "../src/card-layout.ts";
import { resolveEditorMetric, widgetHint } from "../src/editor-visibility.ts";
import { codexQuotaCard } from "../src/model/recommended-cards.ts";

function metric(tag: string, fields: Partial<Metric> = {}): Metric {
  return { tag, label: "剩余额度", value: 0, unit: "%", ...fields };
}

function widget(binding: string, fields: Partial<Widget> = {}): Widget {
  return { id: "sample", type: "text", binding, text: "", x: 0, y: 0, width: 80, height: 18, font: 12, ...fields };
}

test("exact tags override ordinal and alias matching, preserving source order and identity", () => {
  const metrics = [metric("later"), metric("earlier"), metric("aqm:metric:2"), metric("aqm:balance:total")];
  assert.equal(resolveEditorMetric("aqm:metric:1", metrics), metrics[0]);
  assert.equal(resolveEditorMetric("aqm:metric:2", metrics), metrics[2]);
  assert.equal(resolveEditorMetric("aqm:balance:total", metrics), metrics[3]);
  for (const key of [undefined, "", "aqm:metric:0", "aqm:metric:5", "aqm:metric:01", "constructor"]) {
    assert.equal(resolveEditorMetric(key, metrics), undefined);
  }
  assert.equal(resolveEditorMetric("aqm:metric:7", Array(7).fill(metrics[0])), undefined);
});

test("preferred groups take precedence, fallback uses one segment and stable ASCII ordering", () => {
  const costs = [metric("cost.X.extra"), metric("cost."), metric("cost.a"), metric("cost.Z")];
  assert.equal(resolveEditorMetric("aqm:openai:cost", costs), costs[3]);
  const usd = metric("cost.USD");
  assert.equal(resolveEditorMetric("aqm:openai:cost", [...costs, usd]), usd);
  const eur = metric("balance.EUR.granted_balance");
  const cny = metric("balance.CNY.granted_balance", { status: "unavailable" });
  assert.equal(resolveEditorMetric("aqm:balance:granted", [eur, cny]), cny);
  assert.equal(resolveEditorMetric("aqm:balance:granted", [eur]), eur);
  const gemini = metric("quota.gemini_3aweekly");
  assert.equal(resolveEditorMetric("aqm:antigravity:gemini-week", [gemini]), gemini);
  const tokens = metric("tokens.5h");
  assert.equal(resolveEditorMetric("aqm:glm:5h", [tokens]), tokens);
});

test("Codex resolves reversed windows by actual duration and ignores unavailable windows", () => {
  const weekly = metric("general.primary_window", { period_seconds: 604800, window: "5h" });
  const short = metric("general.secondary_window", { window: "5H", value: null, remaining_percent: 0 });
  const metrics = [weekly, short];
  assert.equal(resolveEditorMetric("aqm:codex:5h", metrics), short);
  assert.equal(resolveEditorMetric("aqm:codex:week", metrics), weekly);
  assert.equal(resolveEditorMetric("aqm:codex:week", [metric("general.week", { window: "seven_day" })]), undefined);
  const fallback = metric("general.5h", { period_seconds: 18000 });
  assert.equal(resolveEditorMetric("aqm:codex:5h", [{ ...short, status: "error" }, fallback]), fallback);
  for (const mode of ["side", "stack"] as const) {
    const controls = codexQuotaCard(mode).widgets.filter(w => w.metric_tag === "aqm:codex:5h" && w.hide_when_unavailable);
    assert.ok(controls.length);
    for (const control of controls) {
      assert.ok(widgetHint(control, { metrics: [weekly] }));
      if (control.binding === "remaining_percent" || control.binding === "value_unit") {
        assert.equal(widgetHint(control, { metrics }), undefined);
      }
    }
  }
});

test("positive guards require the raw tag's own positive amount, even on lines and static labels", () => {
  const label = widget("", { text: "重置卡", visible_when_positive: "count" });
  for (const value of [null, 0, "0", -1, "2x", "2 ", Infinity]) {
    const data = { metrics: [metric("count", { value, remaining_percent: 90 })] };
    assert.equal(widgetHint(label, data)?.label, "条件隐藏");
    assert.match(widgetHint({ ...label, type: "line" }, data)!.reason, /count/);
  }
  const data = { metrics: [metric("count", { value: "2" })] };
  assert.equal(widgetHint(label, data), undefined);
  assert.ok(widgetHint({ ...label, visible_when_positive: "aqm:metric:1" }, data));
  assert.ok(widgetHint(label, { ...data, valid: false }));
  assert.equal(widgetHint({ ...label, visible: false }, {}), undefined);
  assert.equal(widgetHint(widget("", { text: "固定说明", metric_tag: "missing" }), {}), undefined);
  assert.ok(widgetHint(widget("", { text: "额度", metric_tag: "missing", hide_when_unavailable: true }), {}));
  assert.equal(widgetHint(widget("", { type: "line" }), {}), undefined);
  assert.ok(widgetHint(widget("", { text: "  " }), {}));
});

test("zero amounts, percentages and meaningful strings stay visible, missing readings have hints", () => {
  const tagged = { metric_tag: "q" };
  const data = { metrics: [metric("q", { remaining_percent: 0 })] };
  for (const binding of ["value", "value_unit", "remaining_percent", "unit", "metric_label"]) {
    assert.equal(widgetHint(widget(binding, tagged), data), undefined);
    assert.ok(widgetHint(widget(binding, tagged), {}));
  }
  const bar = widget("remaining_percent", { ...tagged, type: "bar" });
  assert.equal(widgetHint(bar, data), undefined);
  assert.ok(widgetHint(bar, { metrics: [metric("q")] }));
  const percentOnly = { metrics: [metric("q", { value: null, remaining_percent: 0 })] };
  assert.ok(widgetHint(widget("value", tagged), percentOnly));
  assert.equal(widgetHint(widget("value_unit", tagged), percentOnly), undefined);
  assert.equal(widgetHint(widget("value"), { value: "Unlimited" }), undefined);
  assert.equal(widgetHint(widget("value"), { value: 0 }), undefined);
  assert.ok(widgetHint(widget("value"), { value: "--" }));
  assert.ok(widgetHint(widget("value", tagged), { ...data, valid: false }));
  const failed = { metrics: [metric("q", { status: "unavailable" })] };
  assert.ok(widgetHint(widget("value", tagged), failed));
  assert.equal(widgetHint(widget("metric_label", tagged), failed), undefined);
  assert.equal(widgetHint(widget("status", tagged), failed), undefined);
  assert.ok(widgetHint(widget("metric_label", { ...tagged, hide_when_unavailable: true }), failed));
});

test("plan badges follow device aliases and identity fallback without fabricated values", () => {
  const plan = widget("plan_name", { type: "badge" });
  const account = { provider: "codex", remark: " ", account_name: "示例账号" };
  assert.equal(widgetHint(plan, { account, subscription: { plan: "pro_lite" } }), undefined);
  assert.ok(widgetHint(plan, { account, subscription: { plan: "unknown" } }));
  assert.ok(widgetHint(plan, { account }));
  assert.equal(widgetHint(plan, { provider: "kiro", subscription: { plan: "Custom" } }), undefined);
  assert.ok(widgetHint(plan, { provider: "kiro", subscription: { plan: "--" } }));
  assert.equal(widgetHint(widget("display_name"), { account }), undefined);
  assert.ok(widgetHint(widget("remark"), { account }));
  assert.equal(widgetHint(widget("updated"), {}), undefined);
  assert.ok(widgetHint(widget("status"), {}));
  assert.equal(widgetHint(widget("status"), { valid: false }), undefined);
});

test("dates use device seconds or ISO timestamps and countdown requires a valid clock", () => {
  const date = widget("date_time", { metric_tag: "expires", text: "到期 " });
  for (const value of [0, 1800000000, "2028-02-29T00:00:00+08:00"]) {
    assert.equal(widgetHint(date, { metrics: [metric("expires", { value })] }), undefined);
  }
  for (const value of [1800000000000, "2027-02-29T00:00:00Z", "tomorrow", null]) {
    assert.ok(widgetHint(date, { metrics: [metric("expires", { value })] }));
  }
  const reset = widget("reset_in", { metric_tag: "q" });
  const metrics = [metric("q", { reset_at: 1700000000 })];
  assert.ok(widgetHint(reset, { metrics }));
  assert.ok(widgetHint(reset, { metrics, now: NaN }));
  assert.equal(widgetHint(reset, { metrics, now: 1800000000 }), undefined);
  assert.ok(widgetHint(reset, { metrics: [metric("q")], now: 1800000000 }));
});
