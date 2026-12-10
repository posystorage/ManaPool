import test from "node:test";
import assert from "node:assert/strict";
import { defaultLayout, validateLayout, recommendedLayout } from "../src/model.ts";
test("reject unknown fields, NUL and incompatible bindings", () => {
  assert.throws(() =>
    validateLayout({ ...defaultLayout(), access_token: "secret" }),
  );
  const a = defaultLayout();
  a.widgets[0].text = "x\0y";
  assert.throws(() => validateLayout(a));
  const b = recommendedLayout("codex", [{tag:"general.primary_window",value:50,unit:"%",window:"5H",remaining_percent:50}]);
  b.widgets.find(w=>w.type==='bar')!.binding = "name";
  assert.throws(() => validateLayout(b));
});
