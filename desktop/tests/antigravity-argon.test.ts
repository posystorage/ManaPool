import test from "node:test";
import assert from "node:assert/strict";
import {
  builtins,
  copy,
  materializeTemplate,
  legacyAntigravityTemplateMode,
  isAntigravityArgonQuota,
  preferredMetric,
  recommendedCard,
  recommendedLayout,
  validateLayout,
  type Layout,
} from "../src/model.ts";
import {
  autoDraftLayout,
  migrateAntigravityLayouts,
  newAccount,
  upgradeBuiltinScript,
  type Draft,
  type Metric,
} from "../src/accounts.ts";

const four: Metric[] = ["3p-5h", "3p-weekly", "gemini-5h", "gemini-weekly"].map((pool) => ({
  tag: `quota.${pool}`, label: pool, pool,
  window: pool.endsWith("5h") ? "5H" : "week",
  value: 65.5, unit: "%", remaining_percent: 65.5, reset_at: 1800003600,
}));
const argon: Metric = {
  tag: "quota.gemini-argon-wtu-weekly", label: "gemini-argon-wtu-weekly",
  pool: "gemini-argon-wtu-weekly", window: "week", period_seconds: 604800,
  value: 99.89828, unit: "%", remaining_percent: 99.89828,
  reset_at: "2026-10-30T09:15:28Z",
};
const five = [argon, ...four];
function values(layout: Layout) {
  return layout.widgets.filter((w) => w.binding === "value_unit").map((w) => w.metric_tag);
}
function noOverlap(layout: Layout) {
  validateLayout(layout);
  for (let i = 0; i < layout.widgets.length; i++)
    for (let j = i + 1; j < layout.widgets.length; j++) {
      const a = layout.widgets[i], b = layout.widgets[j];
      assert(!(a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height), `${a.id}/${b.id}`);
    }
}
function builtin(mode: "narrow" | "wide" | "detail" | "rows", metrics = four): Layout {
  return materializeTemplate(builtins.find((template) => template.id === `builtin-antigravity-${mode}`)!, metrics, "antigravity");
}
function storage() {
  const values = new Map<string, string>();
  return {
    getItem: (key: string) => values.get(key) ?? null,
    setItem: (key: string, value: string) => { values.set(key, value); },
  } as Storage;
}

test("only complete previous Antigravity builtins adopt the enlarged automatic layouts", () => {
  for (const mode of ["narrow", "wide"] as const) {
    const account = newAccount("antigravity"), customAccount = newAccount("antigravity"), store = storage();
    // Swapping the input pool prefixes reconstructs the previous positions and keeps the original metric tags.
    const previous = recommendedLayout("antigravity", four.map((metric) => ({
      ...metric,
      pool: metric.pool!.replace(/^(3p|gemini)/, (family) => family === "3p" ? "gemini" : "3p"),
    })), mode === "wide");
    for (const widget of previous.widgets) {
      widget.text = widget.text.replace(/^(Claude|Gemini)\b/, (name) => name === "Gemini" ? "Claude" : "Gemini");
    }
    const custom = copy(previous);
    custom.widgets[0].x++;
    custom.widgets[0].width--;
    assert.equal(legacyAntigravityTemplateMode(previous, four), mode);
    assert.equal(legacyAntigravityTemplateMode(custom, four), undefined);
    const drafts: Record<string, Draft> = {
      [account.id]: { layout: previous, script: "CUSTOM", hosts: "custom.example", interval: "300", metrics: four, autoLayout: false },
      [customAccount.id]: { layout: custom, script: "OTHER", metrics: four, autoLayout: false },
    };
    assert(migrateAntigravityLayouts([account, customAccount], drafts, store));
    assert.equal(drafts[account.id].autoLayout, true);
    assert.equal(drafts[account.id].autoLayoutTemplate, undefined);
    assert.deepEqual(drafts[account.id].layout, recommendedCard("antigravity", four, mode === "wide"));
    assert.equal(drafts[account.id].script, "CUSTOM");
    assert.equal(drafts[account.id].hosts, "custom.example");
    assert.equal(drafts[account.id].interval, "300");
    assert.deepEqual(drafts[customAccount.id].layout, custom);
    assert.equal(drafts[customAccount.id].autoLayout, false);
    const snapshot = copy(drafts);
    assert.equal(migrateAntigravityLayouts([account, customAccount], drafts, store), false);
    assert.deepEqual(drafts, snapshot);
    assert.deepEqual(autoDraftLayout("antigravity", drafts[account.id], four), drafts[account.id].layout);
    const updated = autoDraftLayout("antigravity", drafts[account.id], five);
    assert.deepEqual(new Set(values(updated)), new Set(five.map((m) => m.tag)));
    noOverlap(updated);
  }
});

test("verified Argon pool has its own section beside or above the original families within 24 widgets", () => {
  assert.equal(preferredMetric(five, "antigravity")?.tag, argon.tag);
  for (const mode of ["narrow", "wide", "detail", "rows"] as const) {
    const layout = builtin(mode, five), wide = mode === "wide";
    noOverlap(layout);
    assert.deepEqual(new Set(values(layout)), new Set(five.map((m) => m.tag)));
    assert(layout.widgets.length <= 24);
    assert(layout.widgets.some((w) => w.text === "Argon"));
    assert.equal(layout.widgets.find((w) => w.id === "pool0")?.text, "Gemini");
    assert.equal(layout.widgets.find((w) => w.id === "pool1")?.text, "Claude");
    assert.equal(layout.widgets.filter((w) => w.type === "bar").length, mode === "narrow" || mode === "detail" ? 5 : 4);
    assert.equal(layout.widgets.filter((w) => w.binding === "reset_in").length, 4);
    assert(!layout.widgets.some((w) => w.binding === "reset_in" && w.metric_tag === argon.tag));
    assert(layout.widgets.filter((w) => w.binding === "reset_in").every((w) => w.font === 12));
    if (!wide) {
      const argonY = layout.widgets.find((w) => w.id === "argon_label")!.y;
      assert(layout.widgets.filter((w) => w.binding === "reset_in").every((w) => w.y > argonY));
      assert(layout.widgets.filter((w) => w.binding === "value_unit" && w.metric_tag !== argon.tag).every((w) => w.width >= 44));
    }
    assert.deepEqual(layout.widgets, builtin(mode, [...five].reverse()).widgets);
  }
  const column = builtins.find((t) => t.id === "builtin-antigravity-wide-column")!;
  const compact = materializeTemplate(column, five, "antigravity");
  noOverlap(compact);
  assert.deepEqual(new Set(values(compact)), new Set(five.map((m) => m.tag)));
});

test("Argon names alone, absent values and different windows do not activate the compact card", () => {
  for (const unproven of [
    { ...argon, pool: "gemini-argon-unverified", label: "Argon" },
    { ...argon, tag: "model.argon" },
    { ...argon, pool: undefined },
    { ...argon, window: "5H", period_seconds: 18000 },
    { ...argon, value: null },
    { ...argon, status: "unavailable" },
  ]) {
    assert.equal(isAntigravityArgonQuota(unproven), false);
    assert.deepEqual(recommendedCard("antigravity", [...four, unproven]), recommendedCard("antigravity", four));
  }
  for (const metrics of [[argon], [argon, ...four.slice(0, 2)], five.filter((m) => m.window === "week")]) {
    for (const wide of [false, true]) {
      const layout = recommendedLayout("antigravity", metrics, wide);
      noOverlap(layout);
      assert.deepEqual(new Set(values(layout)), new Set(metrics.map((m) => m.tag)));
    }
  }
});

test("automatic builtin script upgrades leave custom and already-current scripts untouched", async () => {
  const custom: Draft = { layout: builtin("narrow"), script: "return function() end", scriptBackups: ["earlier"] };
  const before = copy(custom);
  assert.equal(await upgradeBuiltinScript(custom, "antigravity", "new shipped script"), false);
  assert.deepEqual(custom, before);
  assert.equal(await upgradeBuiltinScript(custom, "antigravity", custom.script), false);
  assert.deepEqual(custom, before);
});
