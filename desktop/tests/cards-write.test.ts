import assert from "node:assert/strict";
import test from "node:test";
import { saveDeviceCards } from "../src/cards-write.ts";
import { resolveDraftLayouts } from "../src/device-layouts.ts";

const value = resolveDraftLayouts("deepseek", {});

test("uses the current revision for an explicit save to a device without a local revision", async () => {
  const other = structuredClone(value);
  other.side.widgets.pop();
  const calls: string[] = [];
  const revision = await saveDeviceCards(async (_path, body) => {
    calls.push(String(body.op));
    if (body.op === "cards.put") {
      assert.equal(body.revision, 4);
      return { revision: 5 };
    }
    return { revision: 4, value: other };
  }, "usb", "account", value, undefined, () => true);
  assert.equal(revision, 5);
  assert.deepEqual(calls, ["cards.get", "cards.put"]);
});

test("checks the stored pair after an uncertain acknowledgement", async () => {
  const calls: Record<string, unknown>[] = [];
  const revision = await saveDeviceCards(async (_path, body) => {
    calls.push(body);
    if (body.op === "cards.put") throw Error("HID_TIMEOUT");
    return { revision: 4, value };
  }, "usb", "account", value, 3, () => true);
  assert.equal(revision, 4);
  assert.equal(calls[0].revision, 3);
  assert.deepEqual(calls.map((call) => call.op), ["cards.put", "cards.get"]);
  await assert.rejects(saveDeviceCards(async () => { throw Error("REVISION_CONFLICT"); },
    "usb", "account", value, 3, () => true), /REVISION_CONFLICT/);
});

test("does not associate a delayed response with another connection", async () => {
  let isCurrent = true;
  const calls: string[] = [];
  await assert.rejects(saveDeviceCards(async (_path, body) => {
    calls.push(String(body.op));
    isCurrent = false;
    return { revision: 4 };
  }, "usb", "account", value, 3, () => isCurrent), /已变化/);
  assert.deepEqual(calls, ["cards.put"]);
});
