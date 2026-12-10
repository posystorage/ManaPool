import { DesktopLink } from './desktop-link.ts';
import type { DeviceHello } from './hid-monitor.ts';

/** Owns connection intent across HID discovery, manual selection and LAN. */
export class DeviceConnection {
  private intent = 0;
  private pending: Promise<void> = Promise.resolve();
  private currentPath = '';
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
    if (this.currentPath && path !== this.currentPath) this.change('');
    return this.queue(async () => {
      if (intent !== this.intent) return;
      await this.link.connect(path, hello);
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
