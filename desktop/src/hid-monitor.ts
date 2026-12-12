import type { Device, LanCandidate } from "./transport";

export type DeviceHello = {
  protocol: number;
  device_id: string;
  capabilities?: { records?: boolean; query_runtime?: boolean; query_proxy?: boolean; credential_backup?: boolean; credential_reclaim?: boolean; desktop_presence?: boolean; desktop_session?: boolean; dual_card_layout?: boolean; card_metric_visibility?: boolean };
};

type Target = { path: string; generation: number; deviceId?: string; presenceDeviceId?: string };
function supportsSession(hello: DeviceHello): boolean {
  return hello.protocol === 3 && !!hello.device_id && hello.capabilities?.records === true &&
    hello.capabilities.desktop_session === true;
}

type MonitorHooks = {
  target: () => Target;
  paused: () => boolean;
  wirePaused?: () => boolean;
  autoConnect?: () => boolean;
  discover: () => Promise<Device[]>;
  discoverLan?: () => Promise<LanCandidate[]>;
  preferredLanId?: () => string | null;
  hello: (path: string) => Promise<DeviceHello>;
  presence?: (path: string, deviceId: string) => Promise<void>;
  devices: (devices: Device[]) => void;
  connect: (path: string, hello: DeviceHello) => void | Promise<void>;
  disconnect: () => void;
};

export class HidMonitor {
  private readonly hooks: MonitorHooks;
  private running = false;
  private nextLanDiscovery = 0;
  private usbRetry = new Map<string, { serial: string; due: number }>();
  private health = { generation: -1, due: 0, failures: 0 };
  private missing = { generation: -1, count: 0 };

  constructor(hooks: MonitorHooks) {
    this.hooks = hooks;
  }

  async tick(now = Date.now()) {
    const h = this.hooks;
    if (this.running || h.wirePaused?.()) return;
    const target = h.target();
    const lan = target.path.startsWith("lan://");
    const deviceId = target.presenceDeviceId;
    const presence = deviceId ? h.presence : undefined;
    const current = () => !h.wirePaused?.() && h.target().generation === target.generation;
    this.running = true;
    try {
      let devices: Device[] = [];
      let enumerated = false;
      if (!h.paused()) {
        try {
          devices = await h.discover();
          if (!current()) return;
          enumerated = true;
          for (const [path, previous] of this.usbRetry) {
            if (!devices.some(d => d.path === path && d.serial === previous.serial)) this.usbRetry.delete(path);
          }
          h.devices(devices);
        } catch {
          // Enumeration failure is not evidence that a device was removed.
        }
      }
      if (!current()) return;

      if (!target.path) {
        const available = () => current() && !h.target().path && !h.paused() && (h.autoConnect?.() ?? true);
        if (!available()) return;
        for (const device of devices) {
          const { path, serial } = device;
          if (now < (this.usbRetry.get(path)?.due ?? 0)) continue;
          try {
            const hello = await h.hello(path);
            if (!available()) return;
            if (!supportsSession(hello)) {
              // Keep older boards selectable, but don't repeatedly try to claim
              // a session they cannot provide. Recheck after a firmware change.
              this.usbRetry.set(path, { serial, due: now + 10_000 });
              continue;
            }
            await h.connect(path, hello);
            this.usbRetry.delete(path);
            return;
          } catch {
            if (!available()) return;
            this.usbRetry.set(path, { serial, due: now + 2_000 });
          }
        }
        if (h.discoverLan && now >= this.nextLanDiscovery) {
          this.nextLanDiscovery = now + 5_000;
          const candidates = await h.discoverLan();
          if (!available()) return;
          const preferred = h.preferredLanId?.();
          const candidate = candidates.find(device => device.device_id === preferred)
            ?? (candidates.length === 1 ? candidates[0] : undefined);
          if (!candidate) return;
          const path = `lan://${candidate.device_id}@${candidate.host}`;
          const hello = await h.hello(path);
          if (available() && hello.device_id === candidate.device_id && supportsSession(hello)) await h.connect(path, hello);
        }
        return;
      }

      if (this.missing.generation !== target.generation) {
        this.missing = { generation: target.generation, count: 0 };
      }
      if (!lan && enumerated) {
        this.missing.count = devices.some((device) => device.path === target.path) ? 0 : this.missing.count + 1;
        if (this.missing.count >= 2) {
          h.disconnect();
          return;
        }
      }
      if (this.health.generation !== target.generation) {
        this.health = { generation: target.generation, due: presence ? now : now + 10_000, failures: 0 };
      }
      if (now < this.health.due) return;
      let healthy = false;
      try {
        if (presence && deviceId) await presence(target.path, deviceId);
        else {
          const hello = await h.hello(target.path);
          if (target.deviceId && hello.device_id !== target.deviceId) throw new Error("设备身份已变化");
        }
        healthy = true;
      } catch {
        // A transient timeout should not clear the active target.
      }
      if (!current()) return;
      const interval = presence ? 3_000 : 10_000;
      this.health.due = now + (healthy ? interval : 2_000);
      this.health.failures = healthy ? 0 : this.health.failures + 1;
      if (this.health.failures >= 2) h.disconnect();
    } catch {
      // Failed enumeration is different from a successful empty device list.
    } finally {
      this.running = false;
    }
  }
}
