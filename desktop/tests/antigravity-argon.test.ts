import test from "node:test";
import assert from "node:assert/strict";
import {
  builtins,
  copy,
  materializeTemplate,
  legacyAntigravityTemplateMode,
  isAntigravityArgonQuota,
  isLegacyArgonMetric,
  preferredMetric,
  recommendedCard,
  recommendedLayout,
  validateLayout,
  type Layout,
} from "../src/model.ts";
import {
  autoDraftLayout,
  accountDraft,
  migrateAntigravityLayouts,
  newAccount,
  upgradeBuiltinScript,
  type Draft,
  type Metric,
} from "../src/accounts.ts";

import { deviceDefaultLayout, migrateAntigravityLayout } from "../src/device-card-defaults.ts";
import { tallCardHeader, widget } from "../src/model/layout-widgets.ts";
import { resolveDraftLayouts } from "../src/device-layouts.ts";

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
function builtin(mode: "narrow" | "wide" | "detail" | "rows" | "wide-column", metrics = four): Layout {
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
    assert.deepEqual(new Set(values(updated)), new Set(four.map((m) => m.tag)));
    noOverlap(updated);
  }
});

test("every built-in ignores legacy Argon, keeps four complete windows and separates the header", () => {
  assert.equal(preferredMetric(five, "antigravity")?.tag, "quota.gemini-5h");
  for (const mode of ["narrow", "wide", "detail", "rows", "wide-column"] as const) {
    const layout = builtin(mode, five);
    noOverlap(layout);
    assert.deepEqual(layout, builtin(mode, four));
    assert.deepEqual(layout, builtin(mode, [...five].reverse()));
    assert.deepEqual(new Set(values(layout)), new Set(four.map((m) => m.tag)));
    assert(layout.widgets.length <= 24);
    assert(!JSON.stringify(layout).toLowerCase().includes("argon"));
    for (const name of ["Gemini", "Claude"]) assert(layout.widgets.some(w => w.text.startsWith(name)));
    assert(layout.widgets.some(w => w.type === "line" && w.height === 1 && w.width >= 165));
    assert.equal(layout.widgets.filter(w => w.type === "bar").length, 4);
    assert.equal(layout.widgets.filter(w => w.binding === "reset_in").length, 4);
    assert(layout.widgets.filter(w => w.binding === "value_unit").every(w => w.width >= 44));
    assert(layout.widgets.filter(w => w.metric_tag).every(w => w.hide_when_unavailable));
  }
  for (const wide of [false, true]) {
    assert.deepEqual(recommendedCard("antigravity", five, wide), recommendedCard("antigravity", four, wide));
    assert.deepEqual(recommendedCard("antigravity", [], wide), deviceDefaultLayout("antigravity", wide));
  }
});

test("retired tags and pool IDs are filtered even without a verified report; labels stay independent", () => {
  assert.equal(isAntigravityArgonQuota(argon), true);
  assert.equal(isLegacyArgonMetric({ tag: argon.tag }), true);
  assert.equal(isLegacyArgonMetric({ tag: "quota.legacy", pool: argon.pool }), true);
  assert.equal(isLegacyArgonMetric({ tag: "quota.normal", label: "Argon" }), false);
  assert.equal(preferredMetric([argon], "antigravity"), undefined);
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
  for (const metrics of [[argon], [argon, ...four.slice(0, 2)], five.filter((m) => m.window === "week"), five]) {
    for (const wide of [false, true]) {
      const layout = recommendedLayout("antigravity", metrics, wide);
      noOverlap(layout);
      assert.deepEqual(new Set(values(layout)), new Set(metrics.filter(m => m !== argon).map(m => m.tag)));
      if (!wide) assert(layout.widgets.some(w => w.type === "line" && w.height === 1));
    }
  }
});

// Reconstruct the previous shipped presets, including the hidden fifth binding on an empty account.
function previousDefault(wide: boolean, metrics: Metric[]) {
  const old = builtin(wide ? "wide" : "narrow", metrics);
  const conditional = (w: ReturnType<typeof widget>) => ({ ...w, hide_when_unavailable: true });
  if (wide) {
    old.widgets.push(
      conditional(widget("argon_label", "text", 272, 35, 48, 18, 12, "", "Argon", argon.tag)),
      conditional(widget("argon_value", "value", 323, 35, 49, 18, 12, "value_unit", "", argon.tag)),
    );
  } else {
    old.widgets = old.widgets.filter(w => w.type !== "line");
    for (const w of old.widgets) {
      if (w.id.startsWith("pool")) w.y = 80;
      if (w.id.startsWith("q")) {
        w.y = (w.id[2] === "0" ? 105 : 153) + (w.type === "bar" ? 19 : w.binding === "reset_in" ? 26 : 0);
        if (w.type === "bar") w.height = 5;
      }
    }
    old.widgets.splice(3, 0,
      conditional(widget("argon_label", "text", 10, 53, 62, 18, 12, "", "Argon", argon.tag)),
      conditional(widget("argon_value", "value", 75, 53, 48, 18, 12, "value_unit", "", argon.tag)),
      conditional(widget("argon_bar", "bar", 127, 61, 49, 5, 10, "remaining_percent", "", argon.tag)),
    );
  }
  return old;
}

test("old device and desktop defaults migrate independently, including drafts marked by the prior release", () => {
  const account = newAccount("antigravity");
  for (const metrics of [[], four, five]) {
    const oldSide = previousDefault(false, metrics), oldStack = previousDefault(true, metrics);
    const custom = copy(oldStack);
    custom.widgets[1].x++;
    assert.deepEqual(migrateAntigravityLayout(oldStack), builtin("wide", metrics));
    assert.equal(migrateAntigravityLayout(custom), custom);
    const before: Draft = { layout: oldSide, cardLayouts: { side: oldSide, stack: custom },
      script: "custom", metrics, autoLayout: false };
    const drafts = { [account.id]: before }, store = storage();
    const template = { id: "user", provider: "antigravity" as const, name: "custom", layout: oldSide };
    store.setItem("aqm.templates", JSON.stringify([template]));
    store.setItem("aqm.antigravity-argon-layout-migrated.v1", JSON.stringify({ [account.id]: true }));
    const loaded = accountDraft(drafts, account, "script");
    assert.deepEqual(resolveDraftLayouts("antigravity", loaded).side, builtin("narrow", metrics));
    assert.deepEqual(loaded.cardLayouts?.stack, custom);
    assert.deepEqual(loaded.metrics, metrics);
    assert.equal(loaded.script, "custom");
    assert(migrateAntigravityLayouts([account], drafts, store));
    assert.deepEqual(drafts[account.id], loaded);
    assert.equal(migrateAntigravityLayouts([account], drafts, store), false);
    assert.deepEqual(JSON.parse(store.getItem("aqm.templates")!), [template]);
    assert.deepEqual(materializeTemplate(template, four, "antigravity"), oldSide);
    assert.deepEqual(accountDraft({ [account.id]: { layout: custom, script: "" } }, account, "").cardLayouts?.stack, custom);
  }
});

test("the former automatic card upgrades without touching a hand-removed timer or a user template", () => {
  const old = tallCardHeader(false);
  old.widgets.push(
    widget("argon_label", "text", 10, 62, 63, 18, 12, "", "Argon", argon.tag),
    widget("argon_value", "value", 78, 62, 44, 18, 12, "value_unit", "", argon.tag),
    widget("argon_bar", "bar", 126, 69, 48, 5, 10, "remaining_percent", "", argon.tag),
  );
  for (const [i, label] of ["Gemini", "3P"].entries()) {
    const y = 82 + i * 63;
    old.widgets.push(widget("pool" + i, "text", 10, y, 165, 20, 14, "", label));
    for (const [index, window] of ["5时", "每周"].entries()) {
      const tag = four[(1 - i) * 2 + index].tag;
      const id = `q${i}${index}`, x = index ? 100 : 10;
      old.widgets.push(
        widget(id + "label", "text", x, y + 20, 28, 18, 12, "", window, tag),
        widget(id + "value", "value", x + 30, y + 20, 44, 18, 12, "value_unit", "", tag),
        widget(id + "bar", "bar", x, y + 39, 74, 4, 10, "remaining_percent", "", tag),
        widget(id + "reset", "text", x, y + 44, 74, 18, 12, "reset_in", "", tag),
      );
    }
  }
  const expected = recommendedCard("antigravity", four);
  assert.deepEqual(migrateAntigravityLayout(old, five), expected);
  assert.deepEqual(migrateAntigravityLayout(old), expected);
  const custom = copy(old);
  custom.widgets.pop();
  const a = newAccount("antigravity"), b = newAccount("antigravity");
  const drafts: Record<string, Draft> = {
    [a.id]: { layout: old, metrics: five, script: "script", autoLayout: true },
    [b.id]: { layout: custom, metrics: five, script: "script", autoLayout: false },
  };
  const original = copy(drafts[b.id]);
  assert(migrateAntigravityLayouts([a, b], drafts, storage()));
  assert.deepEqual(drafts[a.id].layout, expected);
  assert.deepEqual(drafts[a.id].cardLayouts?.side, expected);
  assert.deepEqual(drafts[b.id], original);
  assert.deepEqual(materializeTemplate({ id: "manual", name: "custom", layout: old }, four), old);
});

test("editing one field prevents automatic replacement even if the draft still has its auto flag", () => {
  const account = newAccount("antigravity");
  for (const wide of [false, true]) {
    const key = wide ? "stack" : "side";
    for (const patch of [{ x: 9 }, { text: "自建" }, { metric_tag: "quota.personal" }, { hide_when_unavailable: false }]) {
      const layout = previousDefault(wide, four);
      Object.assign(layout.widgets.find(w => w.id === "argon_label")!, patch);
      const draft = { layout, cardLayouts: { [key]: layout }, autoLayout: true, script: "custom", metrics: five };
      assert.deepEqual(accountDraft({ [account.id]: draft }, account, ""), draft);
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
