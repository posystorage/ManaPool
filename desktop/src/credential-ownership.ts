export type CredentialOwner = 'desktop' | 'device' | 'transfer_pending' | 'reclaim_pending' | 'device_removed';
export type CredentialStatus = {
  approval_version?: string;
  device_hosts?: string[];
  delivery_error?: string;
  access_error?: string;
  owner?: CredentialOwner;
  device_id?: string;
  device_refresh_bound?: boolean;
  state?: 'missing' | 'unavailable';
  expires_at?: number | string;
  has_api_key?: boolean;
  has_access_token?: boolean;
  has_refresh_token?: boolean;
  backup_count?: number;
  backup_revision?: number;
};
export type RemoteCredentialStatus = { has_refresh_token?: boolean; frozen?: boolean; reclaimed?: boolean };
type Target = { path: string; deviceId: string; generation: number };

// Keep only the documented state fields, even if an IPC response adds others.
export function credentialStatus(value: unknown): CredentialStatus {
  if (!value || typeof value !== 'object') return { state: 'unavailable' };
  const data = value as Record<string, unknown>;
  const result: CredentialStatus = {};
  if (typeof data.approval_version === 'string' && /^(absent|[a-f0-9]{64})$/.test(data.approval_version)) result.approval_version = data.approval_version;
  if (Array.isArray(data.device_hosts) && data.device_hosts.length <= 8 &&
      data.device_hosts.every(host => typeof host === 'string' && /^[a-z0-9.-]{1,253}$/.test(host))) result.device_hosts = [...data.device_hosts];
  for (const field of ['delivery_error', 'access_error'] as const) {
    if (typeof data[field] === 'string') result[field] = /^[A-Z_]{1,64}$/.test(data[field]) ? data[field] : 'CREDENTIAL_SCHEMA';
  }
  if (data.owner === 'desktop' || data.owner === 'device' || data.owner === 'transfer_pending' ||
      data.owner === 'reclaim_pending' || data.owner === 'device_removed') result.owner = data.owner;
  if (data.state === 'missing' || data.state === 'unavailable') result.state = data.state;
  if (typeof data.device_id === 'string') result.device_id = data.device_id;
  if (typeof data.expires_at === 'number' || typeof data.expires_at === 'string') result.expires_at = data.expires_at;
  for (const key of ['device_refresh_bound', 'has_api_key', 'has_access_token', 'has_refresh_token'] as const) {
    if (typeof data[key] === 'boolean') result[key] = data[key];
  }
  for (const key of ['backup_count', 'backup_revision'] as const) {
    const count = data[key];
    if (typeof count === 'number' && Number.isSafeInteger(count) && count >= 0) result[key] = count;
  }
  return result;
}

export function canReclaim(status: CredentialStatus | undefined, deviceId: string): boolean {
  return !!deviceId && status?.device_id === deviceId && status.device_refresh_bound === true &&
    (status.owner === 'device' || status.owner === 'transfer_pending' || status.owner === 'reclaim_pending');
}

export function reclaimUnavailableReason(status: CredentialStatus | undefined, deviceId: string, supported: boolean): string | undefined {
  if (!status) return '正在读取续期凭据状态。';
  if (status.state === 'unavailable') return '系统凭据库暂时不可读。';
  if (status.state === 'missing') return '请先完成账号授权。';
  if (status.owner === 'desktop') return status.has_refresh_token ? '此账号由桌面负责续期。' : '此账号当前只有桌面访问凭据。';
  if (status.owner === 'device_removed') return '设备续期凭据已移除，请重新授权。';
  if (status.device_refresh_bound !== true) return '当前桌面没有此账号的设备移交记录。仅回读访问凭据时，请重新授权以恢复桌面续期。';
  if (!deviceId || status.device_id !== deviceId) return '请连接接收此账号续期凭据的设备。';
  if (!supported) return '连接的设备固件需要支持续期凭据备份与取回。';
}

export function mayHaveDeviceRefresh(
  oauth: boolean,
  status: CredentialStatus,
  deviceId: string,
  remote?: RemoteCredentialStatus,
): boolean {
  if (!oauth) return false;
  if (status.owner === 'reclaim_pending' && status.device_id === deviceId) return true;
  // Old firmware cannot say whether it holds a separate OAuth session. Even a
  // desktop-owned session may coexist with a previous session on the device.
  return remote?.frozen === true || remote?.has_refresh_token !== false;
}

type Choice = 'continue' | 'reclaim' | 'skip' | 'cancel';
export type ConfirmRemoval = (
  title: string, message: string, actions: readonly { choice: Choice; label: string; danger?: boolean }[],
) => Promise<Choice>;

const cancel = { choice: 'cancel', label: '取消' } as const;
const continueAction = { choice: 'continue', label: '继续' } as const;

export async function confirmLocalRemoval(confirm: ConfirmRemoval, name: string): Promise<boolean> {
  if (await confirm('删除本地账号？', `将删除「${name}」的桌面账号、草稿和保存在桌面的认证资料。设备上的副本需单独移除。`, [cancel, continueAction]) !== 'continue') return false;
  return await confirm('确认删除本地账号？', `删除「${name}」的本地资料后无法恢复。本地保存的历史续期备份也会删除。`, [
    cancel, { choice: 'continue', label: '确认删除本地账号', danger: true },
  ]) === 'continue';
}

export async function confirmDeviceRemoval(
  confirm: ConfirmRemoval, name: string, mayHoldRefresh: boolean, reclaimAvailable: boolean,
  reclaimUnavailable = '当前桌面未验证此设备上的续期归属，无法安全取回。',
): Promise<{ reclaim: boolean } | null> {
  let reclaim = false;
  if (mayHoldRefresh) {
    const choices: { choice: Choice; label: string }[] = [cancel, { choice: 'skip', label: '不取回，继续删除' }];
    if (reclaimAvailable) choices.push({ choice: 'reclaim', label: '先取回再删除' });
    const note = reclaimAvailable ? '可先把当前续期凭据取回桌面。' : reclaimUnavailable;
    const decision = await confirm('从设备移除账号？', `「${name}」在设备上可能保存续期凭据。${note} 跳过取回会删除设备凭据，之后可能需要重新授权。`, choices);
    if (decision !== 'skip' && (decision !== 'reclaim' || !reclaimAvailable)) return null;
    reclaim = decision === 'reclaim';
  } else if (await confirm('从设备移除账号？', `将移除「${name}」的设备账号、凭据和卡片配置。桌面账号会保留。`, [cancel, continueAction]) !== 'continue') return null;
  const reason = reclaim ? '设备确认取回成功后才会删除设备账号，之后由桌面负责续期。' :
    mayHoldRefresh ? '设备上的续期凭据将被删除。历史备份可能已经失效，之后可能需要重新授权。' :
    '设备账号、凭据和配置将被删除，桌面账号会保留。';
  const label = reclaim ? '确认取回并移除' : mayHoldRefresh ? '确认不取回并移除' : '确认从设备移除';
  if (await confirm('确认从设备移除？', reason + ' 此设备将取消勾选该账号，以后需要手动重新勾选才能再次下发。', [cancel, { choice: 'continue', label, danger: true }]) !== 'continue') return null;
  return { reclaim };
}

export function credentialOwnershipError(error: unknown): string {
  const details = String(error);
  if (details.includes('TRANSFER_NOT_CONFIRMED')) return '设备尚未确认收到本次移交。可回到下发入口继续原移交，再取回续期凭据。';
  if (details.includes('CREDENTIAL_HANDOFF_UNBOUND')) return '当前桌面没有此账号的设备移交记录。请重新授权以恢复桌面续期。';
  if (details.includes('FIRMWARE_CREDENTIAL_BACKUP_REQUIRED')) return '设备固件不支持续期凭据备份和取回，请先升级固件。';
  if (details.includes('QUERY_BUSY')) return '设备正在查询，请稍后重试。';
  if (details.includes('VAULT') || details.includes('AUTH_BUSY')) return '系统凭据库暂时不可用。';
  if (details.includes('CONFLICT') || details.includes('MISMATCH')) return '续期归属或账号修订已变化，请核对后重试。';
  if (details.includes('UNSUPPORTED') || details.includes('FEATURE_REQUIRED')) return '设备固件不支持此操作。';
  if (details.includes('ACCOUNT_NOT_FOUND')) return '设备上已找不到此账号。';
  return '请核对设备连接和续期归属后重试。';
}

type PollHooks = {
  target: () => Target | null;
  paused: () => boolean;
  accounts: () => string[];
  status: (id: string) => Promise<CredentialStatus>;
  sync: (id: string, path: string) => Promise<void>;
};

export class CredentialBackupPoll {
  private active?: Promise<void>;
  private readonly hooks: PollHooks;

  constructor(hooks: PollHooks) {
    this.hooks = hooks;
  }

  idle(): Promise<void> {
    return this.active ?? Promise.resolve();
  }

  tick(): Promise<void> {
    if (this.active) return this.active;
    const target = this.hooks.target();
    if (!target || this.hooks.paused()) return Promise.resolve();
    this.active = this.run(target).finally(() => { this.active = undefined; });
    return this.active;
  }

  private async run(target: Target) {
    const h = this.hooks;
    const current = () => {
      const connected = h.target();
      return !h.paused() && connected?.generation === target.generation &&
        connected.deviceId === target.deviceId && connected.path === target.path;
    };
    for (const id of h.accounts()) {
      if (!current()) return;
      try {
        const status = await h.status(id);
        if (!current()) return;
        if ((status.owner === 'device' || status.owner === 'transfer_pending') && canReclaim(status, target.deviceId))
          await h.sync(id, target.path);
      } catch {
        // Keep the owner and durable backup metadata from the credential store.
      }
    }
  }
}
