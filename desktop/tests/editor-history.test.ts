import assert from "node:assert/strict";
import test from "node:test";
import { EditorHistory } from "../src/editor-history.ts";
import { moveWidget } from "../src/editor-interactions.ts";
import type { Layout } from "../src/card-layout.ts";

function card(x = 0): Layout {
  return { schema: "aqm.card/v3", width: 186, height: 211, widgets: [
    { id: "w", type: "text", text: "余额", binding: "", font: 12, x, y: 10, width: 90, height: 24 },
  ] };
}

test("history tracks the selection, snapshots in-place edits, and preserves redo on no-ops", () => {
  const history = new EditorHistory();
  const layout = card();
  history.open("a", "side", layout);
  history.select("w");
  layout.widgets.length = 0;
  assert.equal(history.commit(layout, ""), true);
  const restored = history.step("undo")!;
  assert.deepEqual(restored, { layout: card(), selected: "w" });
  assert.equal(history.commit(restored.layout, ""), false);
  restored.layout.widgets[0].text = "mutated";
  assert.equal(history.step("redo")!.layout.widgets.length, 0);
  assert.deepEqual(history.step("undo")!.layout, card());
  assert.equal(history.commit(card(1), "w"), true);
  assert.equal(history.canRedo, false);
});

test("accounts and directions never share history, replacement and deletion expire obsolete snapshots", () => {
  const history = new EditorHistory();
  history.open("a", "side", card());
  history.commit(card(1), "w");
  for (const [id, mode] of [["b", "side"], ["a", "stack"]] as const) {
    history.open(id, mode, card(1));
    assert.equal(history.canUndo, false);
    history.commit(card(2), "w");
  }
  assert.equal(history.open("a", "side", card(1)), "w");
  assert.deepEqual(history.step("undo")!.layout, card());
  history.open("a", "stack", card(3));
  assert.equal(history.canUndo, false);
  history.forget("a");
  history.open("a", "side", card());
  assert.equal(history.canRedo, false);
  history.open("b", "side", card(2));
  assert.deepEqual(history.step("undo")!.layout, card(1));
});

test("held arrows merge into one edit, respect all edges and keep the last sixty changes", () => {
  const history = new EditorHistory();
  const layout = card();
  const widget = layout.widgets[0];
  history.open("a", "side", layout);
  assert.equal(moveWidget(layout, widget, 1, 11), true);
  history.commit(layout, "w");
  moveWidget(layout, widget, 200, 300);
  assert.deepEqual([widget.x, widget.y], [96, 187]);
  assert.equal(moveWidget(layout, widget, 110, 999), false);
  history.commit(layout, "w", true);
  assert.deepEqual(history.step("undo")!.layout, card());
  moveWidget(layout, widget, -10, -10);
  assert.deepEqual([widget.x, widget.y], [0, 0]);
  for (let i = 1; i <= 70; i++) history.commit(card(i), "w");
  for (let i = 69; i >= 10; i--) assert.deepEqual(history.step("undo")!.layout, card(i));
  assert.equal(history.canUndo, false);
});
