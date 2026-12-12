import assert from "node:assert/strict";
import test from "node:test";
import { DesktopLink } from "../src/desktop-link.ts";
import { DeviceConnection } from "../src/device-connection.ts";

const hello = (device_id: string) => ({ protocol: 3, device_id, capabilities: { records: true, desktop_session: true } });

test("reusing a USB path immediately invalidates the previous board, including on handshake failure", async () => {
  const events: string[] = [];
  const link = new DesktopLink(async (_, body) => {
    if (body.device_id === "B" && body.op === "desktop.connect") throw Error("offline");
  });
  const connection = new DeviceConnection(link, (path, result) => events.push(result?.device_id ?? path));
  await connection.connect("usb", hello("A"));
  const before = connection.generation;
  const replacement = connection.connect("usb", hello("B"));
  assert.deepEqual(events, ["A", ""]);
  assert.ok(connection.generation > before);
  await assert.rejects(replacement, /offline/);
  await assert.rejects(link.presence("usb", "A"));
  await assert.rejects(link.presence("usb", "B"));
  assert.deepEqual(events, ["A", ""]);
  assert.equal(connection.autoConnect, true);
  await connection.connect("usb", hello("C"));
  assert.deepEqual(events, ["A", "", "C"]);
});

test("session capability loss on the same path and ID clears the view and releases the previous lease", async () => {
  const operations: unknown[] = [];
  const link = new DesktopLink(async (_, body) => { operations.push(body.op); });
  const events: string[] = [];
  const connection = new DeviceConnection(link, path => events.push(path));
  await connection.connect("usb", hello("A"));
  await assert.rejects(connection.connect("usb", { ...hello("A"), capabilities: { records: true } }));
  assert.deepEqual(events, ["usb", ""]);
  assert.deepEqual(operations, ["desktop.connect", "desktop.disconnect"]);
  await assert.rejects(link.presence("usb", "A"));
});

test("manual disconnect stays authoritative when a replacement connection fails late", async () => {
  let signalStarted!: () => void;
  let rejectHandshake!: (error: Error) => void;
  const started = new Promise<void>(resolve => { signalStarted = resolve; });
  const handshake = new Promise<void>((_, reject) => { rejectHandshake = reject; });
  const events: string[] = [];
  const link = new DesktopLink(async (_, body) => {
    if (body.op === "desktop.connect" && body.device_id === "B") {
      signalStarted();
      await handshake;
    }
  });
  const connection = new DeviceConnection(link, (path, result) => events.push(result?.device_id ?? path));
  await connection.connect("usb", hello("A"));
  const switching = connection.connect("usb", hello("B"));
  await started;
  const stopped = connection.disconnect(true);
  const generation = connection.generation;
  rejectHandshake(Error("offline"));
  await assert.rejects(switching, /offline/);
  await stopped;
  assert.equal(connection.autoConnect, false);
  assert.equal(connection.generation, generation);
  assert.equal(events.at(-1), "");
  assert(!events.includes("B"));
});
