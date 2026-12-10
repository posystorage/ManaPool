import type { DeviceHello } from "./hid-monitor";

type Request = (path: string, body: Record<string, unknown>) => Promise<unknown>;
type Session = { path: string; deviceId: string; sessionId: string };

/** Serializes session operations, including a disconnect queued during connect. */
export class DesktopLink {
  private session: Session | undefined;
  private pending: Promise<void> = Promise.resolve();
  private readonly request: Request;

  constructor(request: Request) {
    this.request = request;
  }

  private run<T>(operation: () => Promise<T>): Promise<T> {
    const result = this.pending.then(operation);
    this.pending = result.then(() => undefined, () => undefined);
    return result;
  }

  private async release(): Promise<void> {
    const session = this.session;
    this.session = undefined;
    if (!session) return;
    try {
      await this.request(session.path, {
        op: "desktop.disconnect", device_id: session.deviceId, session_id: session.sessionId,
      });
    } catch {
      // A lost transport cannot acknowledge release; the device lease will expire.
    }
  }

  connect(path: string, hello: DeviceHello): Promise<void> {
    return this.run(async () => {
      if (hello.protocol !== 3 || !hello.capabilities?.desktop_session) throw Error("需要 0.14 管理协议及桌面会话");
      if (this.session?.path === path && this.session.deviceId === hello.device_id) return;
      await this.release();
      const bytes = new Uint8Array(16);
      crypto.getRandomValues(bytes);
      const session: Session = {
        path, deviceId: hello.device_id,
        sessionId: Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join(""),
      };
      try {
        await this.request(path, { op: "desktop.connect", device_id: session.deviceId, session_id: session.sessionId });
        this.session = session;
      } catch (error) {
        // The device may have accepted the request before its acknowledgement was lost.
        this.session = session;
        await this.release();
        throw error;
      }
    });
  }

  disconnect(): Promise<void> {
    return this.run(() => this.release());
  }

  presence(path: string, deviceId: string): Promise<void> {
    return this.run(async () => {
      const session = this.session;
      if (!session || session.path !== path || session.deviceId !== deviceId) {
        throw new Error("设备连接已变化");
      }
      const body: Record<string, unknown> = { op: "desktop.presence", device_id: deviceId };
      body.session_id = session.sessionId;
      try {
        await this.request(path, body);
      } catch (error) {
        if (!String(error).toLowerCase().includes("desktop_session_missing")) throw error;
        // A reboot or expired lease forgets the session. Only an explicit connect
        // can establish it again; do not treat an unsuccessful reconnect as healthy.
        await this.request(path, { op: "desktop.connect", device_id: deviceId, session_id: session.sessionId });
      }
    });
  }
}
