import { test } from "node:test";
import assert from "node:assert/strict";
import {
  accountDraft,
  newAccount,
  widgetContent,
  queryDataSignature,
  verifiedCandidateLayout,
  type Metric,
} from "../src/accounts.ts";
import { validateLayout } from "../src/model.ts";
test("two accounts on one provider have unique ids and isolated reusable layouts", () => {
  const a = newAccount("codex"),
    b = newAccount("codex");
  assert.match(a.id, /^acc_[a-f0-9]{32}$/);
  assert.notEqual(a.id, b.id);
  const first = accountDraft({}, a, "script-a");
  first.layout.widgets[0].x = 23;
  first.autoLayout = false;
  const drafts = { [a.id]: first };
  const second = accountDraft(drafts, b, "script-b");
  assert.notEqual(second.layout.widgets[0].x, 23);
  assert.equal(second.script, "script-b");
  const restored = accountDraft(drafts, a, "default");
  restored.layout.widgets[0].x = 1;
  assert.equal(drafts[a.id].layout.widgets[0].x, 23);
});
test("metadata is authoritative; missing metrics remain unavailable and binding selects stable tags", () => {
  const a = {
    ...newAccount("claude"),
    account_name: "first@example.com",
    remark: "工作",
  };
  const metrics: Metric[] = [
    {
      tag: "five_hour",
      label: "五小时",
      value: 82,
      unit: "%",
      remaining_percent: 82,
    },
    { tag: "seven_day", label: "七天", value: 51, unit: "%" },
  ];
  assert.equal(
    widgetContent("account_name", "five_hour", a, metrics),
    "first@example.com",
  );
  assert.equal(widgetContent("remark", undefined, a, metrics), "工作");
  assert.equal(widgetContent("value", "seven_day", a, metrics), "51");
  assert.equal(widgetContent("metric_label", "seven_day", a, metrics), "七天");
  assert.equal(
    widgetContent("remaining_percent", "seven_day", a, metrics),
    "--",
  );
  assert.equal(widgetContent("value", "missing", a, metrics), "--");
  assert.equal(widgetContent("value", undefined, a, metrics), "--");
  assert.equal(
    widgetContent("value", "missing", a, [
      { tag: "missing", label: "缺失", unit: "%", value: null },
    ]),
    "--",
  );
});
test("replay comparison ignores account revisions and preserves metric differences", () => {
  const metrics = [
    { tag: "five_hour", label: "五小时", value: 82, unit: "%" },
    { tag: "seven_day", label: "七天", value: 51, unit: "%" },
  ];
  const device = {
    account: { id: "a", revision: 8, slot: 2 },
    metrics,
    account_name: "Name",
  };
  const replay = {
    account: { id: "a" },
    metrics: [...metrics].reverse(),
    remark: "另一个备注",
  };
  assert.equal(queryDataSignature(device), queryDataSignature(replay));
  assert.notEqual(
    queryDataSignature(device),
    queryDataSignature({
      ...replay,
      metrics: [{ ...metrics[0], value: 0 }, metrics[1]],
    }),
  );
});
test("v3 layout supports metric selection and visibility without storing authentication", () => {
  const a = accountDraft({}, newAccount("codex"), "").layout;
  a.schema = "aqm.card/v3";
  a.widgets[0].binding = "account_name";
  a.widgets[2].metric_tag = "primary";
  a.widgets[2].visible = false;
  validateLayout(a);
  a.widgets[2].metric_tag = "x".repeat(97);
  assert.throws(() => validateLayout(a));
});
test("omitted device layout uses captured candidate only after identity, task, script and revision checks", () => {
  const layout = accountDraft({}, newAccount("codex"), "").layout;
  const expected = {
    accountId: "acc_one",
    accountRevision: 4,
    revision: 8,
    job: 10,
    scriptDigest: "digest",
    layout,
  };
  const report = {
    candidate: true,
    job: 10,
    bundle_revision: 8,
    script_sha256: "digest",
    account: { id: "acc_one", revision: 4 },
    layout_omitted: true,
  };
  assert.equal(verifiedCandidateLayout(report, expected), layout);
  for (const change of [
    { job: 9 },
    { candidate: false },
    { bundle_revision: 7 },
    { script_sha256: "other" },
    { account: { id: "acc_two", revision: 4 } },
    { account: { id: "acc_one", revision: 3 } },
    { running: true },
  ])
    assert.throws(() =>
      verifiedCandidateLayout({ ...report, ...change }, expected),
    );
});
