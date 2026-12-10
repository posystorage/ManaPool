import { test } from "node:test";
import assert from "node:assert/strict";
import {
  recommendedLayout,
  materializeTemplate,
  builtins,
  defaultLayout,
  validateLayout,
  legacyCodexTemplateMode,
  type Layout,
  type MetricSummary,
  type Widget,
} from "../src/model.ts";
import {
  migrateCodexDateLayouts,
  newAccount,
  type Draft,
} from "../src/accounts.ts";
const countTag = "reset_credits.available_count",
  expiryTag = "reset_credits.next_expires_at";
const week: MetricSummary = {
  tag: "general.primary_window",
  label: "周额度",
  pool: "general",
  window: "week",
  value: 60,
  unit: "%",
  remaining_percent: 60,
  reset_at: 1800003600,
};
const five: MetricSummary = {
  ...week,
  tag: "general.secondary_window",
  window: "5H",
};
test("Codex known credits remain displayable when quota windows are unavailable", () => {
  for (const wide of [false, true]) {
    const layout = recommendedLayout("codex", [{tag:countTag,value:2,unit:"次"}], wide);
    validateLayout(layout);
    assert.equal(layout.widgets.filter(w => w.visible_when_positive === countTag).length, 3);
    assert(!layout.widgets.some(w => w.text === "暂无有效额度"));
  }
});
function noOverlap(layout: Layout) {
  validateLayout(layout);
  for (let i = 0; i < layout.widgets.length; i++)
    for (let j = i + 1; j < layout.widgets.length; j++) {
      const a = layout.widgets[i],
        b = layout.widgets[j];
      assert(
        !(
          a.x < b.x + b.width &&
          b.x < a.x + a.width &&
          a.y < b.y + b.height &&
          b.y < a.y + a.height
        ),
        `${layout.width}: ${a.id}/${b.id}`,
      );
    }
}

test("0.9.1 built-in credit footer upgrades after the old migration marker while custom cards remain", () => {
  const a = newAccount("codex"), b = newAccount("codex");
  const metrics = [{...week,label:"周额度",unit:"%"}, {tag:countTag,value:3,unit:"次",label:"重置卡"}];
  const previous = recommendedLayout("codex", metrics);
  previous.widgets = previous.widgets.filter(w => w.id !== "credits_label");
  Object.assign(previous.widgets.find(w => w.id === "credits")!, {x:10});
  Object.assign(previous.widgets.find(w => w.id === "credits_expiry")!, {x:44,width:124,text:"到期 "});
  const custom = structuredClone(previous);
  custom.widgets.find(w => w.id === "credits_expiry")!.text = "截止 ";
  const drafts: Record<string,Draft> = {
    [a.id]:{layout:previous,metrics,script:"unchanged",autoLayout:false},
    [b.id]:{layout:custom,metrics,script:"custom",autoLayout:false},
  };
  const store = new Map<string,string>([["aqm.codex-date-time-migrated.v1", JSON.stringify({[a.id]:true,[b.id]:true})]]);
  const storage = {getItem:(k:string)=>store.get(k)??null,setItem:(k:string,v:string)=>{store.set(k,v);}} as Storage;
  assert(migrateCodexDateLayouts([a,b],drafts,storage));
  assert.equal(drafts[a.id].layout.widgets.find(w => w.id === "credits_label")?.text,"重置卡：");
  assert.equal(drafts[a.id].layout.widgets.find(w => w.id === "credits_expiry")?.text,"");
  assert.deepEqual(drafts[b.id].layout,custom);
});
test("Codex weekly and dual windows fit compact, wide and detail cards with conditional expiry footer", () => {
  for (const windows of [[week], [five, week]])
    for (const count of [0, 1, 10])
      for (const wide of [false, true]) {
        const metrics = [
          ...windows,
          { tag: countTag, value: count, unit: "次" },
        ];
        const layout = recommendedLayout("codex", metrics, wide);
        noOverlap(layout);
        const values = layout.widgets.filter(
          (w) => w.binding === "value_unit" && w.metric_tag !== countTag,
        );
        assert.deepEqual(
          values.map((w) => w.metric_tag),
          windows.map((m) => m.tag),
        );
        if (windows.length === 1) {
          assert(!layout.widgets.some((w) => w.text === "5小时"));
          assert(values[0].width >= 158);
        }
        const footer = layout.widgets.filter(
          (w) => w.visible_when_positive === countTag,
        );
        assert.equal(footer.length, 3);
        assert.equal(
          footer.find((w) => w.binding === "date_time")?.metric_tag,
          expiryTag,
        );
        assert.equal(
          footer.find((w) => w.binding === "date_time")?.text,
          "",
        );
        assert(
          Number.isInteger(
            footer.find((w) => w.binding === "date_time")?.utc_offset_minutes,
          ),
        );
        assert.equal(footer.find(w => w.id === "credits_label")?.text, "重置卡：");
        noOverlap(
          materializeTemplate(
            builtins.find((t) => t.id === "builtin-codex-detail")!,
            metrics,
            "codex",
          ),
        );
      }
  const withoutCount = recommendedLayout("codex", [week]);
  assert(!withoutCount.widgets.some((w) => w.binding === "date_time"));
  const weekly = materializeTemplate(
    builtins.find((t) => t.id === "builtin-codex-weekly")!,
    [five, week, { tag: countTag, value: 2, unit: "次" }],
    "codex",
  );
  assert(!weekly.widgets.some((w) => w.metric_tag === five.tag));
  noOverlap(weekly);
});
test("date fields use strict v3 integers and nonempty ASCII conditions compatible with native C", () => {
  const layout = recommendedLayout("codex", [
    week,
    { tag: countTag, value: 1, unit: "次" },
  ]);
  const date = layout.widgets.find((w) => w.binding === "date_time")!;
  for (const offset of [-840, -480, 0, 345, 480, 840]) {
    date.utc_offset_minutes = offset;
    validateLayout(layout);
  }
  for (const offset of [-841, 841, 0.1, NaN, Infinity, "480"]) {
    date.utc_offset_minutes = offset as number;
    assert.throws(() => validateLayout(layout));
  }
  date.utc_offset_minutes = 480;
  for (const guard of ["", "has space", "中文", "a".repeat(97), false]) {
    date.visible_when_positive = guard as string;
    assert.throws(() => validateLayout(layout));
  }
  date.visible_when_positive = countTag;
  validateLayout(layout);
  date.font = 10;
  assert.throws(() => validateLayout(layout));
  date.font = 12;
  for (const schema of ["aqm.card/v1", "aqm.card/v2"] as const) {
    const old = structuredClone(layout);
    old.schema = schema;
    assert.throws(() => validateLayout(old));
  }
  for (const edit of [
    (w: Widget) => {
      w.binding = "value";
      w.utc_offset_minutes = 480;
    },
    (w: Widget) => {
      w.binding = "value";
      w.visible_when_positive = countTag;
    },
  ]) {
    const modern = structuredClone(layout);
    edit(modern.widgets.find((w) => w.binding === "date_time")!);
    validateLayout(modern);
  }
});
function legacyWeekly(): Layout {
  const layout = defaultLayout();
  layout.widgets = layout.widgets.filter((w) => w.id !== "waiting");
  const add = (
    id: string,
    type: Widget["type"],
    x: number,
    y: number,
    width: number,
    height: number,
    font: Widget["font"],
    binding: string,
    text: string,
    metric_tag?: string,
  ) =>
    layout.widgets.push({
      id,
      type,
      x,
      y,
      width,
      height,
      font,
      binding,
      text,
      ...(metric_tag ? { metric_tag } : {}),
    });
  add("m0label", "text", 10, 48, 158, 18, 12, "", "本周", week.tag);
  add("m0value", "value", 10, 67, 158, 24, 18, "value_unit", "", week.tag);
  add("m0bar", "bar", 10, 98, 158, 3, 10, "remaining_percent", "", week.tag);
  add("m0reset", "text", 10, 102, 158, 18, 12, "reset_in", "", week.tag);
  add("credits_label", "text", 10, 120, 112, 18, 12, "", "重置卡");
  add("credits", "value", 122, 120, 46, 18, 12, "value_unit", "", countTag);
  return layout;
}
test("0.9.0 migration updates only exact builtins once without deleting new templates or custom cards", () => {
  const a = newAccount("codex"),
    b = newAccount("codex"),
    c = newAccount("claude");
  const metrics = [
    week,
    { tag: countTag, value: 0, unit: "次", label: "重置卡" },
  ];
  const legacy = legacyWeekly();
  assert.equal(legacyCodexTemplateMode(legacy, metrics), "narrow");
  const custom = structuredClone(legacy);
  custom.widgets[0].x = 11;
  custom.widgets[0].width--;
  const drafts: Record<string, Draft> = {
    [a.id]: {
      layout: legacy,
      metrics: metrics as Draft["metrics"],
      script: "CUSTOM",
      hosts: "restricted.example.test",
      interval: "600",
      autoLayout: false,
    },
    [b.id]: {
      layout: custom,
      metrics: metrics as Draft["metrics"],
      script: "CUSTOM2",
      autoLayout: false,
    },
    [c.id]: { layout: defaultLayout(), script: "CLAUDE" },
  };
  const values = new Map<string, string>([
    ["aqm.templates", "KEEP_NEW_TEMPLATES"],
  ]);
  const storage = {
    getItem: (key: string) => values.get(key) ?? null,
    setItem: (key: string, value: string) => {
      values.set(key, value);
    },
  } as Storage;
  assert(migrateCodexDateLayouts([a, b, c], drafts, storage));
  assert(drafts[a.id].layout.widgets.some((w) => w.binding === "date_time"));
  assert.equal(drafts[a.id].autoLayout, false);
  assert.equal(drafts[a.id].script, "CUSTOM");
  assert.equal(drafts[a.id].hosts, "restricted.example.test");
  assert.equal(drafts[a.id].interval, "600");
  assert.deepEqual(drafts[b.id].layout, custom);
  assert.equal(storage.getItem("aqm.templates"), "KEEP_NEW_TEMPLATES");
  const snapshot = structuredClone(drafts);
  assert.equal(migrateCodexDateLayouts([a, b, c], drafts, storage), false);
  assert.deepEqual(drafts, snapshot);
});
