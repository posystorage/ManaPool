import assert from "node:assert/strict";
import test from "node:test";
import { DesktopLink } from "../src/desktop-link.ts";

const hello = { protocol: 3, device_id: "device-a", capabilities: { desktop_session: true } };

test("connect, presence and disconnect share a unique session and serialize", async () => {
  const calls: Record<string, unknown>[] = [];
  let resolve!: () => void;
  let signalStarted!: () => void;
  const started = new Promise<void>((done) => { signalStarted = done; });
  const link = new DesktopLink(async (_path, body) => {
    calls.push(body);
    if (body.op === "desktop.connect") {
      signalStarted();
      await new Promise<void>((done) => { resolve = done; });
    }
  });
  const connecting = link.connect("usb-a", hello);
  await started;
  const presence = link.presence("usb-a", hello.device_id);
  const disconnect = link.disconnect();
  assert.equal(calls.length, 1);
  resolve();
  await Promise.all([connecting, presence, disconnect]);
  assert.deepEqual(calls.map((call) => call.op), ["desktop.connect", "desktop.presence", "desktop.disconnect"]);
  assert.match(String(calls[0].session_id), /^[0-9a-f]{32}$/);
  assert.equal(calls[1].session_id, calls[0].session_id);
  assert.equal(calls[2].session_id, calls[0].session_id);
  await link.disconnect();
  assert.equal(calls.length, 3);
});

test("failed connects release and legacy peers cannot start a session", async () => {
  const calls: Record<string, unknown>[] = [];
  const link = new DesktopLink(async (_path, body) => {
    calls.push(body);
    if (body.op === "desktop.connect") throw Error("timeout");
  });
  await assert.rejects(link.connect("usb-a", hello), /timeout/);
  assert.deepEqual(calls.map((call) => call.op), ["desktop.connect", "desktop.disconnect"]);
  assert.equal(calls[1].session_id, calls[0].session_id);
  await assert.rejects(link.connect("usb-a", { protocol: 1, device_id: "device-a" }));
  await assert.rejects(link.presence("usb-a", "device-a"));
  assert.equal(calls.length, 2);
});

test("a missing device session is explicitly reconnected, and reconnect failures are reported", async () => {
  const calls: Record<string, unknown>[] = [];
  let failReconnect = false;
  const link = new DesktopLink(async (_path, body) => {
    calls.push(body);
    if (body.op === "desktop.presence") throw Error("DESKTOP_SESSION_MISSING");
    if (body.op === "desktop.connect" && failReconnect) throw Error("offline");
  });
  await link.connect("lan://device-a@host", hello);
  await link.presence("lan://device-a@host", hello.device_id);
  assert.deepEqual(calls.map((call) => call.op), ["desktop.connect", "desktop.presence", "desktop.connect"]);
  assert.equal(calls[2].session_id, calls[0].session_id);
  failReconnect = true;
  await assert.rejects(link.presence("lan://device-a@host", hello.device_id), /offline/);
});
