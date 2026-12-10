import { test } from "node:test";
import assert from "node:assert/strict";
import { defaultLayout, validateLayout, copy, builtins } from "../src/model.ts";
test("supported card sizes fit every widget", () => {
  validateLayout(defaultLayout());
  validateLayout(defaultLayout(true));
  for (const template of builtins) validateLayout(template.layout);
});
test("reject overflow, duplicate ids and unknown binding", () => {
  for (const edit of [
    (x: any) => (x.widgets[0].x = -1),
    (x: any) => (x.widgets[0].width = 999),
    (x: any) => x.widgets.push(copy(x.widgets[0])),
    (x: any) => (x.widgets[0].binding = "credentials.token"),
  ]) {
    const x = defaultLayout();
    edit(x);
    assert.throws(() => validateLayout(x));
  }
});
test("template copies do not mutate source", () => {
  const source = defaultLayout();
  const originalTitleX = source.widgets[0].x;
  const instance = copy(source);
  instance.widgets[0].x = 0;
  assert.equal(source.widgets[0].x, originalTitleX);
});
