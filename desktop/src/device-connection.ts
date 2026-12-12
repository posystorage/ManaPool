import { DesktopLink } from './desktop-link.ts';
import type { DeviceHello } from './hid-monitor.ts';

/** Owns connection intent across HID discovery, manual selection and LAN. */
export class DeviceConnection {
  private intent = 0;
  private pending: Promise<void> = Promise.resolve();
  private currentPath = '';
  private currentDeviceId = '';
  private manuallyDisconnected = false;
  generation = 0;
  readonly link: DesktopLink;
  private readonly publish: (path: string, hello?: DeviceHello) => void;

  constructor(link: DesktopLink, publish: (path: string, hello?: DeviceHello) => void) {
    this.link = link;
    this.publish = publish;
  }

  get autoConnect() { return !this.manuallyDisconnected; }

  private change(path: string, hello?: DeviceHello) {
    this.currentPath = path;
    this.currentDeviceId = hello?.device_id ?? '';
    ++this.generation;
    this.publish(path, hello);
  }

  private queue(operation: () => Promise<void>) {
    const result = this.pending.then(operation);
    this.pending = result.catch(() => undefined);
    return result;
  }

  connect(path: string, hello: DeviceHello) {
    const intent = ++this.intent;
    // USB may reuse a path for another board. Invalidate reads before releasing
    // the previous session, even if the new handshake ultimately fails.
    if (this.currentPath && (path !== this.currentPath || hello.device_id !== this.currentDeviceId)) this.change('');
    return this.queue(async () => {
      if (intent !== this.intent) return;
      try {
        await this.link.connect(path, hello);
      } catch (error) {
        if (intent === this.intent && this.currentPath) this.change('');
        // DesktopLink can reject an incompatible hello before releasing its
        // existing session. This queue still owns the link until cleanup ends.
        await this.link.disconnect();
        throw error;
      }
      if (intent !== this.intent) {
        await this.link.disconnect();
        return;
      }
      this.manuallyDisconnected = false;
      this.change(path, hello);
    });
  }

  disconnect(manual: boolean) {
    ++this.intent;
    this.manuallyDisconnected = manual;
    this.change('');
    return this.queue(() => this.link.disconnect());
  }
}
