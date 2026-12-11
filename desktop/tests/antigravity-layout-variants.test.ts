import assert from "node:assert/strict";
import test from "node:test";
import { antigravityCardVariant, antigravityStackCard, validateLayout, type Layout, type MetricSummary } from "../src/model.ts";

function quota(pool: string, value = 75): MetricSummary {
  const fiveHour = pool.endsWith("5h");
  return {
    tag: `quota.${pool.replace(/:/g, "_3a")}`,
    pool,
    window: fiveHour ? "5H" : "week",
    period_seconds: fiveHour ? 18000 : 604800,
    value,
    remaining_percent: value,
    unit: "%",
    reset_at: 1700298800,
  };
}

const gemini = [quota("gemini-weekly"), quota("gemini-5h", 0)];
const claude = [quota("3p:weekly"), quota("3p:5h")];
const argon = quota("gemini-argon-wtu-weekly");

function assertNoOverlap(layout: Layout) {
  validateLayout(layout);
  for (const item of layout.widgets) {
    const overlaps = layout.widgets.find((other) => item !== other &&
      item.x < other.x + other.width && other.x < item.x + item.width &&
      item.y < other.y + other.height && other.y < item.y + item.height);
    assert.equal(overlaps, undefined, item.id);
  }
}

test("Antigravity columns and list preserve real windows and their reset times", () => {
  const metrics = [...gemini, ...claude, argon];
  for (const variant of ["columns", "list"] as const) {
    const layout = antigravityCardVariant(metrics, variant);
    assertNoOverlap(layout);
    assert.deepEqual([layout.width, layout.height], [186, 211]);
    assert.equal(layout.widgets.length, 23);
    const header = layout.widgets.find(item => item.id === "divider")!;
    assert.deepEqual([header.x, header.y, header.width, header.height], [10, 57, 165, 1]);
    const first = layout.widgets.find((item) => item.text === "Gemini")!;
    const second = layout.widgets.find((item) => item.text === "Claude")!;
    const divider = layout.widgets.find((item) => item.id === "pool_divider");
    if (variant === "columns") {
      assert(first.x < second.x && first.y === second.y);
      assert(divider && first.x < divider.x && divider.x < second.x);
    } else {
      assert(divider && first.y < divider.y && divider.y < second.y);
      assert.equal(first.x, second.x);
    }
    for (const metric of [...gemini, ...claude]) {
      const widgets = layout.widgets.filter((item) => item.metric_tag === metric.tag);
      assert.deepEqual(widgets.map((item) => item.binding), ["", "value_unit", "remaining_percent", "reset_in"]);
      assert(widgets.every((item) => item.hide_when_unavailable));
    }
    assert.deepEqual(antigravityCardVariant([...gemini, ...claude], variant), layout);
    assert.deepEqual(antigravityCardVariant([...metrics].reverse(), variant), layout);
  }
});

test("Antigravity horizontal cards retain both groups under either title layout", () => {
  const metrics = [...gemini, ...claude, argon];
  for (const columnHeader of [true, false]) {
    const layout = antigravityStackCard(metrics, columnHeader);
    assertNoOverlap(layout);
    assert.deepEqual([layout.width, layout.height], [382, 101]);
    assert.equal(layout.widgets.length, columnHeader ? 23 : 22);
    const header = layout.widgets.find(item => item.type === "line" && item.height === 1)!;
    assert.deepEqual([header.x, header.y, header.width], columnHeader ? [154, 24, 218] : [10, 33, 362]);
    const first = layout.widgets.find((item) => item.text === "Gemini")!;
    const second = layout.widgets.find((item) => item.text === "Claude")!;
    assert(first.x < second.x && first.y === second.y);
    const expected = metrics.slice(0, 4).map((metric) => metric.tag);
    assert.deepEqual(layout.widgets.filter((item) => item.binding === "reset_in").map((item) => item.metric_tag), expected);
    assert.deepEqual(layout.widgets.filter((item) => item.type === "bar").map((item) => item.metric_tag), expected);
    assert.deepEqual(antigravityStackCard([...gemini, ...claude], columnHeader), layout);
  }
});

test("an Antigravity card saved before querying retains all conditional windows", () => {
  const layout = antigravityCardVariant([], "columns");
  const timers = layout.widgets.filter((item) => item.binding === "reset_in");
  assert(timers.every((item) => item.hide_when_unavailable));
  assert.deepEqual(timers.map((item) => item.metric_tag), [
    "aqm:antigravity:gemini-week", "aqm:antigravity:gemini-5h",
    "aqm:antigravity:claude-week", "aqm:antigravity:claude-5h",
  ]);
});

test("Antigravity keeps the selected Claude family windows together", () => {
  const actual = [quota("3p-weekly"), quota("claude-5h"), ...gemini];
  const layout = antigravityCardVariant(actual, "list");
  const timers = layout.widgets.filter((item) => item.binding === "reset_in");
  assert.deepEqual(timers.slice(2).map((item) => item.metric_tag), ["quota.3p-weekly", "quota.3p-5h"]);
});
