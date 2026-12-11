import { request } from './transport.ts';
import { validateDeviceLayouts, type DeviceLayouts } from './device-layouts.ts';
import { accountValue, canonical, normalizeDisplay, type DeviceAccount, type DisplaySettings } from './sync-state.ts';

export type DeviceRecord<T> = { revision: number; value: T | null };
export type CardRecord = DeviceRecord<DeviceLayouts>;
export type SyncProgress = (stage: string) => void;
type Operation = Record<string, unknown>;

const busyDelays = [500, 1000, 2000];
const delay = (ms: number) => new Promise(resolve => setTimeout(resolve, ms));

export function transportFailed(error: unknown): boolean {
  if (error instanceof Error && error.cause !== undefined) return transportFailed(error.cause);
  const code = error instanceof Error ? error.message : String(error);
  return /^(?:LAN_(?:OFFLINE|REQUEST_BODY_TIMEOUT|UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY|REJECTED_RECONNECT_REQUIRED|DEVICE_ID|RESPONSE|TASK)|HID_[A-Z_]+|DEVICE_TIMEOUT|DEVICE_ID_MISMATCH|RESPONSE_TOO_LARGE|设备已断开|设备响应不是有效 JSON|无法打开设备，请关闭其他管理程序)$/.test(code);
}

export function cardRecord(value: any): CardRecord {
  if (!value || !Number.isSafeInteger(value.revision) || value.revision < 0 || (value.revision === 0) !== (value.value === null)) {
    throw Error('REMOTE_CARD_LAYOUTS_SCHEMA');
  }
  if (value.value !== null) validateDeviceLayouts(value.value);
  return { revision: value.revision, value: value.value };
}

export class SyncDevice {
  constructor(readonly path: string, private readonly currentPath: () => string | null, readonly maxMessage: number, readonly deviceId?: string) {}

  async verifyIdentity() {
    if (this.currentPath() !== this.path) throw Error('DEVICE_ID_MISMATCH');
    if (this.deviceId) {
      const hello = await request(this.path, { op: 'hello' });
      if (this.currentPath() !== this.path || hello.device_id !== this.deviceId) throw Error('DEVICE_ID_MISMATCH');
    }
  }

  async read(operation: Operation) {
    if (this.currentPath() !== this.path) throw Error('DEVICE_ID_MISMATCH');
    const response = await request(this.path, operation, this.deviceId);
    if (this.currentPath() !== this.path) throw Error('DEVICE_ID_MISMATCH');
    return response;
  }

  private async retry(operation: Operation, progress: SyncProgress, retryRead = false) {
    for (let attempt = 0; ; attempt++) {
      try {
        return await this.read(operation);
      } catch (error) {
        if (!(error instanceof Error)) throw error;
        const busy = error.message === 'QUERY_BUSY';
        if (!busy && !(retryRead && ['STORAGE_READ_FAILED', 'STORAGE_UNAVAILABLE'].includes(error.message))) throw error;
        const wait = busyDelays[attempt];
        if (wait === undefined) throw Error(`${busy ? '设备查询持续忙碌' : '设备记录暂时无法读取'}，已自动重试 ${attempt} 次`, { cause: error });
        progress(`${busy ? '设备查询忙碌' : '设备记录暂时无法读取'}，等待重试（${attempt + 1}/${busyDelays.length}）`);
        await delay(wait);
      }
    }
  }

  private async committed(operation: Operation, revision: number, progress: SyncProgress,
                          readBack: () => Promise<boolean>, retryRead = false) {
    if (new TextEncoder().encode(JSON.stringify(operation)).length > this.maxMessage) {
      throw Error('单账号配置超过设备消息容量，尚未下发');
    }
    try {
      const ack = await this.retry(operation, progress, retryRead);
      if (ack?.revision === revision) return revision;
      throw Error('INVALID_SYNC_ACK');
    } catch (error) {
      if (transportFailed(error) || (error instanceof Error && error.message === 'INVALID_SYNC_ACK')) {
        if (await readBack().catch(() => false)) return revision;
      }
      throw error;
    }
  }

  async account(id: string, base: number, value: DeviceAccount, progress: SyncProgress) {
    return this.committed({ op: 'account.put', id, revision: base, value }, base + 1, progress, async () => {
      const list = await this.read({ op: 'account.list' });
      const actual = list.accounts?.find((item: { id: string }) => item.id === id);
      return actual?.revision === base + 1 && canonical(accountValue(actual)) === canonical(value);
    });
  }

  async cards(id: string, old: CardRecord, value: DeviceLayouts, progress: SyncProgress) {
    const description = canonical(value);
    if (old.value && canonical(old.value) === description) return old.revision;
    return this.committed({ op: 'cards.put', id, revision: old.revision, value }, old.revision + 1, progress, async () => {
      const actual = cardRecord(await this.read({ op: 'cards.get', id }));
      return actual.revision === old.revision + 1 && canonical(actual.value) === description;
    });
  }

  async stage(id: string, old: DeviceRecord<unknown>, value: unknown, progress: SyncProgress) {
    const description = canonical(value);
    if (old.revision && canonical(old.value) === description) return old.revision;
    return this.committed({ op: 'record.put', id, kind: 'candidate', revision: old.revision, value }, old.revision + 1, progress, async () => {
      const actual = await this.read({ op: 'record.get', id, kind: 'candidate' });
      return actual.revision === old.revision + 1 && canonical(actual.value) === description;
    });
  }

  async activate(id: string, base: number, candidate: number, account: number, auth: number,
                 matchesRuntime: (stored: any) => boolean, progress: SyncProgress) {
    return this.committed({ op: 'candidate.activate', id, device_id: this.deviceId, revision: base, candidate_revision: candidate,
      deferred: true, account_revision: account, auth_revision: auth }, base + 1, progress, async () => {
      const stored = await this.read({ op: 'record.get', id, kind: 'bundle' });
      return stored.revision === base + 1 && matchesRuntime(stored.value);
    }, true);
  }

  async putSnapshot(id: string, account: number, bundle: number, value: import('./delivery.ts').QuotaSnapshot, progress: SyncProgress) {
    const op = {op:'snapshot.put', id, device_id:this.deviceId, account_revision:account, bundle_revision:bundle, value};
    if (!this.deviceId || new TextEncoder().encode(JSON.stringify(op)).length > this.maxMessage) throw Error('设备标识缺失或快照过大');
    const reply = await this.retry(op, progress);
    if (reply?.source !== 'desktop_snapshot' || reply.queried_at !== value.queried_at) throw Error('未确认设备保存了本次快照');
  }

  async display(base: number, value: DisplaySettings, progress: SyncProgress) {
    return this.committed({ op: 'display.put', revision: base, value }, base + 1, progress, async () => {
      const stored = await this.read({ op: 'display.get' });
      return stored.revision === base + 1 && canonical(normalizeDisplay(stored.value)) === canonical(value);
    });
  }
}
