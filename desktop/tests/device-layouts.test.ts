import assert from "node:assert/strict";
import test from "node:test";
import { resolveDraftLayouts, validateDeviceLayouts } from "../src/device-layouts.ts";
import { accountDraft, type Account } from "../src/accounts.ts";
import { deviceCardLayouts } from "../src/device-card-defaults-data.ts";

test("each orientation has its own default and override", () => {
  const defaults = resolveDraftLayouts("deepseek", {});
  assert.deepEqual([defaults.side.width, defaults.side.height], [186, 211]);
  assert.deepEqual([defaults.stack.width, defaults.stack.height], [382, 101]);
  const side = structuredClone(defaults.side);
  side.widgets.pop();
  const pair = resolveDraftLayouts("deepseek", { cardLayouts: { side } });
  assert.deepEqual(pair.side, side);
  assert.deepEqual(pair.stack, defaults.stack);
  pair.side.widgets.length = 0;
  assert.notDeepEqual(pair.side, side);
});

test("retired Codex default is replaced without overwriting custom layouts or cached quotas", () => {
  const account: Account = { id: "a", provider: "codex", account_name: "name", remark: "", enabled: true };
  const old = structuredClone(deviceCardLayouts.codex);
  const custom = { ...old.stack, widgets: [...old.stack.widgets.slice(1)] };
  const metrics = [{ tag: "general.primary_window", label: "week", value: 20, unit: "%" }];
  const draft = accountDraft({ a: { layout: old.side, cardLayouts: { side: old.side, stack: custom }, metrics, script: "custom" } }, account, "default");
  const cards = resolveDraftLayouts("codex", draft);
  assert.deepEqual(cards.stack, custom);
  assert.deepEqual(draft.metrics, metrics);
  assert.equal(draft.script, "custom");
  assert(cards.side.widgets.some((w) => w.metric_tag === "aqm:codex:week" && w.hide_when_unavailable));
  assert(cards.side.widgets.some((w) => w.id === "credits_expiry" && w.binding === "date_time"));
});

test("rejects wrong orientation and schema without accepting legacy geometry", () => {
  const pair = resolveDraftLayouts("deepseek", {});
  assert.throws(() => validateDeviceLayouts({ ...pair, side: pair.stack, stack: pair.side }));
  assert.throws(() => validateDeviceLayouts({ ...pair, schema: "AQM.layouts/v1" }));
  assert.throws(() => validateDeviceLayouts({ ...pair, extra: true }));
});

test("replaces a legacy single layout once while preserving other draft fields", () => {
  const account: Account = { id: "a", provider: "deepseek", account_name: "name", remark: "", enabled: true };
  const old = { layout: resolveDraftLayouts("deepseek", {}).stack, script: "custom", hosts: "example.com", autoLayout: true };
  const draft = accountDraft({ a: old }, account, "default");
  assert.equal(draft.script, "custom");
  assert.equal(draft.hosts, "example.com");
  assert.deepEqual(draft.cardLayouts, {});
  assert.deepEqual(draft.layout, resolveDraftLayouts("deepseek", {}).side);
  draft.cardLayouts = { stack: old.layout };
  const later = accountDraft({ a: draft }, account, "default");
  assert.deepEqual(later.cardLayouts?.stack, old.layout);
});
