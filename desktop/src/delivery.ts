import type { Account, Draft, Metric } from './accounts.ts';
import type { CredentialStatus } from './credential-ownership.ts';
import type { Delivery } from './model/providers.ts';

export type QuotaSnapshot = { queried_at: number; data: { metrics: Metric[]; subscription?: { plan: string } } };
export function quotaSnapshot(draft: Draft): QuotaSnapshot | undefined {
  if (draft.source !== 'desktop_live' || !draft.queriedAt || !Number.isFinite(draft.queriedAt) ||
      !draft.metrics?.length || draft.metrics.length > 32) return;
  const seconds = Math.floor(draft.queriedAt >= 1e12 ? draft.queriedAt / 1000 : draft.queriedAt);
  if (seconds < 1700000000 || seconds > 253402300799) return;
  const metrics: Metric[] = [], tags = new Set<string>();
  for (const source of draft.metrics) {
    if (!source || typeof source.tag !== 'string' || !/^[a-zA-Z0-9._/:\-]{1,96}$/.test(source.tag) || tags.has(source.tag)) return;
    tags.add(source.tag);
    const metric: Metric = {tag: source.tag, label: '', unit: ''};
    for (const key of ['label','unit','pool','window','status'] as const) {
      if (typeof source[key] === 'string') metric[key] = source[key];
    }
    for (const key of ['value','reset_at'] as const) {
      const value = source[key];
      if (typeof value === 'string' || typeof value === 'number' && Number.isFinite(value)) metric[key] = value;
    }
    for (const key of ['remaining_percent','period_seconds'] as const) {
      if (Number.isFinite(source[key])) metric[key] = source[key];
    }
    metrics.push(metric);
  }
  const plan = draft.subscription?.plan;
  return { queried_at: seconds, data: { metrics, ...(typeof plan === 'string' && plan ? {subscription:{plan}} : {}) } };
}

export function checkDelivery(status: CredentialStatus, mode: Delivery, deviceId: string,
  remote?: { revision?: number; has_refresh_token?: boolean; frozen?: boolean; reclaimed?: boolean }) {
  if (mode === 'snapshot') {
    if (remote && remote.revision !== 0) throw Error('设备已有凭据，请先取回续期权或确认不再需要，再移除设备副本后改用快照');
    return;
  }
  if (status.state === 'unavailable' || !status.owner && status.state !== 'missing') throw Error('无法读取系统凭据库，请重试');
  if (status.owner === 'reclaim_pending' || status.owner === 'device_removed' || remote?.frozen) throw Error('请先完成凭据取回或重新授权');
  if (status.owner && status.owner !== 'desktop' && status.device_id !== deviceId) throw Error('续期权属于其他设备，请先取回或改用快照');
  if (status.state === 'missing' || status.owner === 'device') {
    if (!remote?.revision || remote.reclaimed) throw Error('缺少可用凭据，请先授权或改用快照');
    if (mode === 'access' && (status.owner === 'device' || remote.has_refresh_token)) throw Error('请先取回设备续期权，再切换到仅访问模式');
    return;
  }
  if ((status.owner === 'desktop' && remote?.has_refresh_token) || (mode === 'access' && status.owner === 'transfer_pending'))
    throw Error('设备已有续期凭据或移交尚未完成，请先核对续期归属');
  const code = mode === 'access' ? status.access_error : status.delivery_error;
  if (code === 'DEVICE_CREDENTIAL_BOUNDS') throw Error('凭据超过设备限制，请改用仅访问或额度快照');
  if (code) throw Error('当前凭据与查询模式不匹配，请重新授权或改用额度快照');
}

export function exclusionKey(device: string, id: string) {
  return `aqm.excluded.v1:${encodeURIComponent(device)}:${encodeURIComponent(id)}`;
}
export function effectiveAccount(account: Account, device: string): Account {
  return device && localStorage.getItem(exclusionKey(device, account.id)) === '1' ? {...account, deploy_enabled: false} : account;
}
