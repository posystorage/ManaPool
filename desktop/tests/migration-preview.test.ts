import { test } from "node:test";
import assert from "node:assert/strict";
import {
  migrateLayoutV3,
  accountDraft,
  newAccount,
  layoutMigrationKey,
  type Draft,
} from "../src/accounts.ts";
import { recommendedLayout } from "../src/model.ts";
import {
  EditorPreview,
  framePixels,
  type PixelFrame,
} from "../src/editor-preview.ts";
function storage() {
  const values = new Map<string, string>();
  return {
    get length() {
      return values.size;
    },
    getItem: (key: string) => values.get(key) ?? null,
    setItem: (key: string, value: string) => {
      values.set(key, value);
    },
    removeItem: (key: string) => {
      values.delete(key);
    },
    clear: () => values.clear(),
    key: (index: number) => [...values.keys()][index] ?? null,
  } as Storage;
}
test("v3 migration discards old card designs but retains script, query settings and metrics", () => {
  const account = newAccount("codex"),
    other = newAccount("claude"),
    s = storage();
  const metrics = [
    { tag: "week", label: "周", value: 50, unit: "%", window: "weekly" },
  ];
  const old = {
    ...recommendedLayout("codex", metrics, true),
    schema: "aqm.card/v2",
  } as Draft["layout"];
  const drafts = {
    [account.id]: {
      layout: old,
      script: "CUSTOM_SCRIPT",
      hosts: "example.test",
      interval: "600",
      metrics,
      autoLayout: false,
      scriptBackups: ["BACKUP"],
    },
    [other.id]: {
      layout: recommendedLayout("claude", []),
      script: "OTHER",
      autoLayout: false,
    },
  };
  const current = structuredClone(drafts[other.id]);
  s.setItem(
    "aqm.templates",
    JSON.stringify([
      { id: "old", name: "旧", layout: old },
      { id: "new", name: "新", provider: "claude", layout: current.layout },
    ]),
  );
  s.setItem("aqm.layout", "old");
  s.setItem("credential-options", "KEEP");
  assert(migrateLayoutV3([account, other], drafts, s));
  assert.equal(drafts[account.id].layout.schema, "aqm.card/v3");
  assert.equal(drafts[account.id].layout.width, 382);
  assert.equal(drafts[account.id].autoLayout, true);
  assert.equal(drafts[account.id].script, "CUSTOM_SCRIPT");
  assert.equal(drafts[account.id].hosts, "example.test");
  assert.deepEqual(drafts[account.id].metrics, metrics);
  assert.deepEqual(drafts[account.id].scriptBackups, ["BACKUP"]);
  assert.deepEqual(drafts[other.id], current);
  assert.equal(s.getItem("credential-options"), "KEEP");
  assert.equal(s.getItem("aqm.layout"), null);
  assert.deepEqual(
    JSON.parse(s.getItem("aqm.templates")!).map((template: any) => template.id),
    ["new"],
  );
  // Losing the migration marker must never erase designs created after migration.
  s.removeItem(layoutMigrationKey);
  const migrated = structuredClone(drafts);
  assert.equal(migrateLayoutV3([account, other], drafts, s), false);
  assert.deepEqual(drafts, migrated);
  assert.equal(JSON.parse(s.getItem("aqm.templates")!).length, 1);
  drafts[account.id].autoLayout = false;
  drafts[account.id].layout.widgets[0].x = 7;
  const replaced = accountDraft(drafts, account, "DEFAULT");
  assert.deepEqual(replaced.cardLayouts, {});
  assert.notEqual(replaced.layout.widgets[0].x, 7);
});
test("pixel decoder verifies renderer protocol and exact frame shape", () => {
  const image = framePixels(
    { width: 2, height: 1, encoding: "mono1-msb-black-hex", pixels: "80" },
    2,
    1,
  );
  assert.deepEqual([...image], [0, 0, 0, 255, 255, 255, 255, 255]);
  assert.deepEqual(
    framePixels(
      { width: 2, height: 1, encoding: "mono1-msb-black", pixels: "gA==" },
      2,
      1,
    ),
    image,
  );
  for (const change of [
    { width: 3 },
    { pixels: "" },
    { pixels: "zz" },
    { encoding: "rgba" },
  ])
    assert.throws(() =>
      framePixels(
        {
          width: 2,
          height: 1,
          encoding: "mono1-msb-black-hex",
          pixels: "80",
          ...change,
        },
        2,
        1,
      ),
    );
});
test("preview rejects delayed frames and failures after account or edit generation changes", async () => {
  const pending: {
    resolve: (frame: PixelFrame) => void;
    reject: (error: Error) => void;
  }[] = [];
  const paints: Uint8ClampedArray[] = [],
    states: string[] = [];
  let clears = 0;
  const preview = new EditorPreview(
    true,
    () => new Promise((resolve, reject) => pending.push({ resolve, reject })),
    () => {
      clears++;
    },
    (state) => states.push(state),
    (pixels) => paints.push(pixels),
    1,
  );
  const delay = () => new Promise((resolve) => setTimeout(resolve, 10));
  const frame = {
    width: 2,
    height: 1,
    encoding: "mono1-msb-black-hex",
    pixels: "80",
  };
  preview.schedule({ width: 2, height: 1 }, { account: "a" });
  await delay();
  preview.schedule({ width: 2, height: 1 }, { account: "b" });
  await delay();
  pending[0].resolve(frame);
  await delay();
  assert.equal(paints.length, 0);
  pending[1].resolve(frame);
  await delay();
  assert.equal(paints.length, 1);
  preview.schedule({ width: 2, height: 1 }, { account: "a" });
  await delay();
  preview.invalidate();
  pending[2].reject(Error("OLD_FAILURE"));
  await delay();
  assert(!states.at(-1)?.includes("失败"));
  preview.schedule({ width: 2, height: 1 }, { value: 1 });
  preview.schedule({ width: 2, height: 1 }, { value: 2 });
  await delay();
  assert.equal(pending.length, 4);
  pending[3].reject(Error("FAILURE"));
  await delay();
  assert.match(states.at(-1)!, /未验证/);
  assert(clears >= 6);
  assert.equal(paints.length, 1);
});
test("browser preview stays explicitly unverified without native rendering", () => {
  let state = "";
  let renders = 0;
  const preview = new EditorPreview(
    false,
    async () => {
      renders++;
      throw Error();
    },
    () => {},
    (value) => {
      state = value;
    },
    () => {
      throw Error("unexpected paint");
    },
  );
  preview.schedule({ width: 178, height: 138 }, {});
  assert.match(state, /未验证.*没有共享 LVGL/);
  assert.equal(renders, 0);
});
