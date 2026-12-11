import type { Delivery } from './model/providers.ts';
import type { QuotaSnapshot } from './delivery.ts';
import type { Account } from './accounts.ts';
import type { Layout } from './model.ts';
import type { DeviceLayouts } from './device-layouts.ts';
import { maskDeviceAccountName } from './account-privacy.ts';

export type QueryBundle = { snapshot_only?: boolean; runtime_abi: number; script: string; layout: Layout; hosts: string[]; interval_seconds: number };
export type AccountSnapshot = { delivery?: Delivery; sample?: QuotaSnapshot; metadata: Account; bundle: QueryBundle; cards?: DeviceLayouts };
export type DeviceAccount = Omit<Account, 'hide_name_on_device'> & { device_display_name?: string };
export type DisplaySettings = { order: string[]; home_left: string | null; home_right: string | null };
export type SyncStamp = { snapshot?: boolean; signature: string; accountRevision: number; bundleRevision: number };
export type RemoteSnapshot = Omit<AccountSnapshot, 'metadata'> & { metadata: DeviceAccount; accountRevision: number; bundleRevision: number; cardsRevision?: number };
export type Conflict = { direction: 'push' | 'pull'; id: string; name: string; reason: string };
export type ConflictChoice = 'local' | 'device' | 'skip' | 'cancel';

export function canonical(value: unknown): string {
  const normalize = (v: unknown): unknown => Array.isArray(v) ? v.map(normalize) : v && typeof v === 'object'
    ? Object.fromEntries(Object.entries(v).filter(([, x]) => x !== undefined).sort(([a], [b]) => a.localeCompare(b)).map(([k, x]) => [k, normalize(x)])) : v;
  return JSON.stringify(normalize(value));
}
export function accountValue(a: Account | DeviceAccount): DeviceAccount {
  const displayName = 'device_display_name' in a ? a.device_display_name
    : 'hide_name_on_device' in a && a.hide_name_on_device ? maskDeviceAccountName(a.account_name) : undefined;
  return { id: a.id, provider: a.provider, account_name: a.account_name, remark: a.remark, enabled: a.enabled,
    deploy_enabled: a.deploy_enabled !== false, ...(displayName ? { device_display_name: displayName } : {}) };
}
export function deviceAccountValue(a: Account, displayPrivacySupported: boolean): DeviceAccount {
  const value = accountValue(a);
  if (value.device_display_name && !displayPrivacySupported) throw Error('请先升级设备固件，再下发账号隐私显示设置');
  return value;
}
export function runtimeValue(bundle: QueryBundle): Omit<QueryBundle, 'layout'> {
  const { layout: _desktopLayout, ...runtime } = bundle;
  return runtime;
}
function normalizedRuntime(bundle: Omit<QueryBundle, 'layout'>) {
  return { ...(bundle.snapshot_only ? {snapshot_only:true} : {}), runtime_abi: bundle.runtime_abi, script: bundle.script.replaceAll('\r\n', '\n'), hosts: [...bundle.hosts].sort(), interval_seconds: bundle.interval_seconds };
}
export function runtimeSignature(bundle: Omit<QueryBundle, 'layout'>): string {
  return canonical(normalizedRuntime(bundle));
}
function normalizedConfig(s: AccountSnapshot, includeDisplayName: boolean) {
  const { deploy_enabled: _preference, device_display_name, ...account } = accountValue(s.metadata);
  const metadata = includeDisplayName && device_display_name ? { ...account, device_display_name } : account;
  return { metadata, bundle: normalizedRuntime(s.bundle) };
}
export function configurationSignature(s: AccountSnapshot): string {
  return canonical(normalizedConfig(s, false));
}
export function snapshotSignature(s: AccountSnapshot): string {
  const config = normalizedConfig(s, true);
  if (s.cards) return canonical({ ...config, cards: s.cards });
  return canonical({ ...config, bundle: { ...config.bundle, layout: s.bundle.layout } });
}
export function syncDecision(direction: 'push' | 'pull', local: AccountSnapshot | undefined, remote: AccountSnapshot | undefined, stamp?: SyncStamp): 'transfer' | 'same' | 'conflict' | 'skip' {
  if (local?.metadata.deploy_enabled === false) return 'skip';
  if (direction === 'push' && !local || direction === 'pull' && !remote) return 'skip';
  if (!local || !remote) return 'transfer';
  const l = snapshotSignature(local), r = snapshotSignature(remote);
  if (l === r) return 'same';
  if (!stamp) return 'conflict';
  const targetChanged = direction === 'push' ? r !== stamp.signature : l !== stamp.signature;
  return targetChanged ? 'conflict' : 'transfer';
}
export function requiredCapacity(local: AccountSnapshot[], remoteIds: string[]): number {
  return new Set([...remoteIds, ...local.filter(s => s.metadata.deploy_enabled !== false).map(s => s.metadata.id)]).size;
}
export function normalizeDisplay(value: unknown): DisplaySettings {
  if (!value || typeof value !== 'object') throw Error('DISPLAY_SCHEMA');
  const v = value as DisplaySettings;
  if (!Array.isArray(v.order) || v.order.length > 256 || v.order.some(id => typeof id !== 'string' || !/^[A-Za-z0-9_-]{1,48}$/.test(id)) || new Set(v.order).size !== v.order.length) throw Error('DISPLAY_SCHEMA');
  for (const id of [v.home_left, v.home_right]) if (id !== null && (typeof id !== 'string' || !v.order.includes(id))) throw Error('DISPLAY_HOME_ACCOUNT');
  if (v.home_left && v.home_left === v.home_right) throw Error('DISPLAY_DUPLICATE_HOME');
  return { order: [...v.order], home_left: v.home_left, home_right: v.home_right };
}
