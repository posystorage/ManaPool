import type { RefreshSettings } from './refresh.ts';

export const refreshPresets = [30, 60, 300, 900, 1800];
export function intervalLabel(seconds: number): string {
  return seconds % 60 === 0 ? `${seconds / 60} 分钟（${seconds} 秒）` : `${seconds} 秒`;
}
export function validDesktopInterval(value: unknown): value is number {
  return typeof value === 'number' && Number.isInteger(value) && value >= 30 && value <= 1800;
}
export function accountRefreshSummary(settings: RefreshSettings, id: string, enabled: boolean): string {
  const own = settings.accounts[id];
  const source = own?.mode === 'custom' ? `此账号：${intervalLabel(own.seconds)}` : `继承桌面默认：${intervalLabel(settings.seconds)}`;
  if (!settings.enabled) return `暂停：桌面总开关已关闭；${source}`;
  if (!enabled) return `暂停：账号已停用；${source}`;
  if (own?.mode === 'off') return '此账号已关闭桌面自动查询';
  return `目标间隔 · ${source}`;
}
export function updateAccountRefresh(settings: RefreshSettings, id: string, mode: 'follow' | 'custom' | 'off', value: number): RefreshSettings {
  if (mode === 'custom' && !validDesktopInterval(value)) throw Error('桌面刷新间隔须为 30–1800 的整数秒');
  return { ...settings, accounts: { ...settings.accounts, [id]: { mode, seconds: mode === 'custom' ? value : settings.accounts[id]?.seconds ?? 300 } } };
}
// Export an explicit preference allowlist, never localStorage or account drafts.
export function exportRefreshPreferences(settings: RefreshSettings) {
  return { version: 1, desktop: { enabled: settings.enabled, seconds: settings.seconds }, accountOverrides: Object.fromEntries(Object.entries(settings.accounts).map(([id, v]) => [id, { mode: v.mode, seconds: v.seconds }])) };
}
