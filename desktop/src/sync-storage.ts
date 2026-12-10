import type { SyncStamp } from './sync-state.ts';

export type PendingPush = {
  metadata: string;
  accountRevision: number;
  bundleRevision: number;
  candidateRevision: number;
  activationSignature?: string;
};

export type DeviceBaseline = {
  accounts: Record<string, SyncStamp>;
  pendingPushes?: Record<string, PendingPush>;
  display?: string;
  displayLocal?: string;
};

const previousKey = 'aqm.sync-baselines.v1';
const key = 'aqm.sync-baselines.v2';

export function openSyncStorage(deviceId: string) {
  const current = localStorage.getItem(key);
  const prior = current === null ? localStorage.getItem(previousKey) : null;
  let history: Record<string, DeviceBaseline> = {};
  try {
    const decoded = JSON.parse(current ?? prior ?? '{}');
    if (decoded && typeof decoded === 'object' && !Array.isArray(decoded)) history = decoded;
  } catch { /* Start with an empty baseline if the stored index cannot be read. */ }
  const saved = Object.hasOwn(history, deviceId) ? history[deviceId] : { accounts: {} };
  const baseline: DeviceBaseline = saved && typeof saved === 'object' && !Array.isArray(saved) ? saved : { accounts: {} };
  if (!baseline.accounts || typeof baseline.accounts !== 'object' || Array.isArray(baseline.accounts)) baseline.accounts = {};
  baseline.accounts = Object.assign(Object.create(null), baseline.accounts);
  if (baseline.pendingPushes && typeof baseline.pendingPushes === 'object' && !Array.isArray(baseline.pendingPushes)) {
    baseline.pendingPushes = Object.assign(Object.create(null), baseline.pendingPushes);
  } else {
    baseline.pendingPushes = Object.create(null);
  }
  const persist = () => localStorage.setItem(key, JSON.stringify({ ...history, [deviceId]: baseline }));
  return { saved: baseline, persist };
}
