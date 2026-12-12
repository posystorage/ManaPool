import assert from "node:assert/strict";
import test from "node:test";
import { HidMonitor, type DeviceHello } from "../src/hid-monitor.ts";

const a = { path: "usb-a", serial: "AQM-A", name: "ManaPool" };
const b = { path: "usb-b", serial: "AQM-B", name: "ManaPool" };
const hello = (path: string): DeviceHello => ({ protocol: 3, device_id: path, capabilities: { records: true, desktop_session: true } });

function fixture() {
  let generation = 0;
  const f = {
    path: "",
    list: [a],
    shown: [] as typeof a[],
    calls: [] as string[],
    presenceCalls: [] as [string, string][],
    presenceDeviceId: undefined as string | undefined,
    deviceId: undefined as string | undefined,
    paused: false,
    wirePaused: false,
    discoveryFails: false,
    failed: new Set<string>(),
    update(path: string) { f.path = path; generation++; },
    async reply(path: string) { return hello(path); },
  };
  const monitor = new HidMonitor({
    target: () => ({ path: f.path, generation, deviceId: f.deviceId, presenceDeviceId: f.presenceDeviceId }),
    paused: () => f.paused,
    wirePaused: () => f.wirePaused,
    discover: async () => {
      if (f.discoveryFails) throw Error("HID_INIT");
      return f.list;
    },
    hello: async (path) => {
      f.calls.push(path);
      if (f.failed.has(path)) throw Error("HID_TIMEOUT");
      return f.reply(path);
    },
    presence: async (path, id) => { f.presenceCalls.push([path, id]); },
    devices: (list) => { f.shown = list; },
    connect: f.update,
    disconnect: () => f.update(""),
  });
  return { f, monitor };
}

test("LAN discovery retries after offline startup, prefers a remembered identity and publishes its authenticated hello", async () => {
  const candidates = [{ device_id: "A", host: "192.0.2.1" }, { device_id: "B", host: "192.0.2.2" }];
  let scans = 0;
  let preferred: string | null = null;
  let enabled = true;
  let replyId = "A";
  const connections: string[] = [];
  const monitor = new HidMonitor({
    target: () => ({ path: "", generation: 0 }), paused: () => false, discover: async () => [],
    autoConnect: () => enabled, preferredLanId: () => preferred,
    discoverLan: async () => ++scans === 1 ? [] : candidates,
    devices: () => {}, disconnect: () => {},
    hello: async () => ({ ...hello(replyId), capabilities: { ...hello(replyId).capabilities, query_proxy: true } }),
    connect: (path, result) => { assert.equal(result.capabilities?.query_proxy, true); connections.push(path); },
  });
  await monitor.tick(0);
  await monitor.tick(500);
  assert.equal(scans, 1);
  await monitor.tick(5000); // Two candidates and no previous choice.
  preferred = "B";
  await monitor.tick(10000); // Authenticated identity differs from discovery.
  assert.deepEqual(connections, []);
  enabled = false;
  replyId = "B";
  await monitor.tick(15000);
  assert.equal(scans, 3);
  enabled = true;
  await monitor.tick(16000);
  assert.deepEqual(connections, ["lan://B@192.0.2.2"]);
});

test("an old HID device stays listed without blocking a compatible HID or claiming the LAN", async () => {
  const { f, monitor } = fixture();
  f.reply = async path => path === a.path ? { ...hello(path), capabilities: { records: true } } : hello(path);
  await monitor.tick(0);
  assert.equal(f.path, "");
  assert.deepEqual(f.shown, [a]);
  await monitor.tick(500);
  await monitor.tick(1500);
  assert.deepEqual(f.calls, [a.path]);
  f.list = [a, b];
  await monitor.tick(2000);
  assert.deepEqual(f.shown, [a, b]);
  assert.deepEqual(f.calls, [a.path, b.path]);
  assert.equal(f.path, b.path);
  f.reply = async path => hello(path);
  await monitor.tick(12_000);
  assert.equal(f.path, b.path, "A newly compatible board cannot preempt B");
});

test("a negative HID capability check expires and resets on unplug or a changed serial", async () => {
  for (const scenario of ["updated", "unplugged", "replaced"]) {
    const { f, monitor } = fixture();
    f.reply = async path => ({ ...hello(path), capabilities: { records: true, desktop_session: false } });
    await monitor.tick(0);
    if (scenario === "unplugged") {
      f.list = [];
      await monitor.tick(500);
      f.list = [a];
    } else if (scenario === "replaced") f.list = [{ ...a, serial: b.serial }];
    f.reply = async path => hello(path);
    await monitor.tick(scenario === "updated" ? 10_000 : 1000);
    assert.equal(f.path, a.path, scenario);
  }
});

test("failed HID session creation falls through in order, but a manual disconnect stops discovery", async () => {
  for (const manual of [true, false]) {
    const attempts: string[] = [];
    let enabled = true;
    const monitor = new HidMonitor({
      target: () => ({ path: "", generation: 0 }), paused: () => false, autoConnect: () => enabled,
      discover: async () => [a, b], devices: () => {}, disconnect: () => {},
      hello: async path => hello(path),
      connect: async path => {
        attempts.push(path);
        if (path === a.path) {
          if (manual) enabled = false;
          throw Error("disconnected");
        }
      },
      discoverLan: async () => { attempts.push("lan"); return []; },
    });
    await monitor.tick(0);
    assert.deepEqual(attempts, manual ? [a.path] : [a.path, b.path]);
  }
});

test("unsupported HID and LAN targets cannot acquire a session; a compatible preferred LAN still connects", async () => {
  const attempts: string[] = [];
  let supported = false;
  const monitor = new HidMonitor({
    target: () => ({ path: "", generation: 0 }), paused: () => false, discover: async () => [a],
    discoverLan: async () => [{ device_id: "A", host: "192.0.2.1" }, { device_id: "B", host: "192.0.2.2" }],
    preferredLanId: () => "B", devices: () => {}, disconnect: () => {},
    hello: async path => path === a.path ? { ...hello("A"), protocol: 2 } :
      { ...hello("B"), capabilities: { records: true, desktop_session: supported } },
    connect: path => { attempts.push(path); },
  });
  await monitor.tick(0);
  assert.deepEqual(attempts, []);
  supported = true;
  await monitor.tick(5000);
  assert.deepEqual(attempts, ["lan://B@192.0.2.2"]);
});

test("auto-connects after discovery, retains a manual selection, and reconnects after unplug", async () => {
  const { f, monitor } = fixture();
  await monitor.tick(0);
  assert.equal(f.path, a.path);
  f.list = [a, b];
  f.update(b.path);
  await monitor.tick(2000);
  assert.deepEqual(f.shown, [a, b]);
  assert.equal(f.path, b.path);
  assert.deepEqual(f.calls, [a.path]);
  f.list = [a];
  await monitor.tick(4000);
  assert.equal(f.path, b.path);
  await monitor.tick(5000);
  assert.equal(f.path, "");
  await monitor.tick(6000);
  assert.equal(f.path, a.path);
});

test("failed enumeration and one failed heartbeat retain the active connection", async () => {
  const { f, monitor } = fixture();
  f.update(a.path);
  await monitor.tick(0);
  f.discoveryFails = true;
  await monitor.tick(2000);
  assert.equal(f.path, a.path);
  f.discoveryFails = false;
  f.failed.add(a.path);
  await monitor.tick(10_000);
  assert.equal(f.path, a.path);
  await monitor.tick(12_000);
  assert.equal(f.path, "");
  f.list = [a, b];
  await monitor.tick(14_000);
  assert.equal(f.path, b.path);
});

test("pauses discovery while busy but verifies an active LAN connection", async () => {
  const { f, monitor } = fixture();
  f.paused = true;
  await monitor.tick(0);
  assert.deepEqual(f.shown, []);
  f.paused = false;
  f.update("lan://AQM-A@192.168.1.3");
  await monitor.tick(2000);
  assert.equal(f.path, "lan://AQM-A@192.168.1.3");
  assert.deepEqual(f.shown, [a]);
  assert.deepEqual(f.calls, []);
  f.paused = true;
  await monitor.tick(12000);
  assert.deepEqual(f.calls, ["lan://AQM-A@192.168.1.3"]);
});

test("disconnects LAN after repeated failed health checks", async () => {
  const { f, monitor } = fixture();
  const path = "lan://AQM-A@192.168.1.3";
  f.update(path);
  f.failed.add(path);
  await monitor.tick(0);
  await monitor.tick(10_000);
  assert.equal(f.path, path);
  await monitor.tick(12_000);
  assert.equal(f.path, "");
});

test("verifies LAN device identity and suppresses wire traffic during an exclusive operation", async () => {
  const { f, monitor } = fixture();
  const path = "lan://AQM-A@192.168.1.3";
  f.deviceId = "AQM-A";
  f.update(path);
  f.wirePaused = true;
  await monitor.tick(0);
  assert.deepEqual(f.calls, []);
  f.wirePaused = false;
  await monitor.tick(1);
  await monitor.tick(10_001);
  assert.equal(f.path, path);
  await monitor.tick(12_001);
  assert.equal(f.path, "");
});

test("resets the USB removal debounce when the device returns", async () => {
  const { f, monitor } = fixture();
  f.update(a.path);
  f.list = [];
  await monitor.tick(0);
  f.list = [a];
  await monitor.tick(1);
  f.list = [];
  await monitor.tick(2);
  assert.equal(f.path, a.path);
  await monitor.tick(3);
  assert.equal(f.path, "");
});

test("does not overlap ticks or apply a handshake after the user switches targets", async () => {
  const { f, monitor } = fixture();
  let resolve!: (value: DeviceHello) => void;
  f.reply = () => new Promise((done) => { resolve = done; });
  const inFlight = monitor.tick(0);
  await monitor.tick(2000);
  assert.deepEqual(f.calls, [a.path]);
  f.update(b.path);
  resolve(hello(a.path));
  await inFlight;
  assert.equal(f.path, b.path);
});

test("sends presence only for the selected supported device and through its selected transport", async () => {
  const { f, monitor } = fixture();
  f.update(a.path);
  await monitor.tick(0);
  assert.deepEqual(f.presenceCalls, []);
  f.presenceDeviceId = a.serial;
  f.update(a.path);
  await monitor.tick(500);
  await monitor.tick(3499);
  assert.deepEqual(f.presenceCalls, [[a.path, a.serial]]);
  await monitor.tick(3500);
  const lan = `lan://${a.serial}@192.168.1.3`;
  f.update(lan);
  f.discoveryFails = true;
  await monitor.tick(4000);
  assert.deepEqual(f.presenceCalls, [[a.path, a.serial], [a.path, a.serial], [lan, a.serial]]);
  f.update("");
  f.presenceDeviceId = undefined;
  await monitor.tick(7000);
  assert.equal(f.presenceCalls.length, 3);
});
