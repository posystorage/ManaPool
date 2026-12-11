import { providers } from './model.ts';

const key = 'aqm.sync-history.v1';
const historyLimit = 10;
const rowLimit = 257;
const directions = ['push', 'pull'] as const;
const statuses = ['success', 'same', 'failed', 'conflict', 'skipped'] as const;
const owners = ['desktop', 'device', 'transfer_pending', 'reclaim_pending', 'device_removed'] as const;
const stages = [
  '写入额度快照', '核对设备配置', '写入账号资料', '传输候选配置', '同步认证', '离线启用配置',
  '启用正式配置', '设备端查询验证', '校验设备显示', '读取设备结果', '设备显示安排', '保存两套卡片布局',
] as const;
const errorCodes = [
  'SNAPSHOT_INCOMPLETE', 'SNAPSHOT_STALE', 'SNAPSHOT_ONLY', 'AUTH_CREDENTIALS_CHANGED', 'AUTH_REFRESH_RATE_LIMITED',
  'ACCOUNT_NOT_FOUND', 'ACCOUNT_LIMIT', 'AUTH_REQUIRED', 'AUTH_REFRESH_DEVICE_REQUIRED',
  'CANDIDATE_NOT_VERIFIED', 'CONFIG_NOT_ACTIVE', 'CREDENTIAL_FROZEN', 'CREDENTIAL_HANDOFF_UNBOUND',
  'DEVICE_REFRESH_TOKEN_PROTECTED', 'DEVICE_ID_MISMATCH', 'DEVICE_TIMEOUT', 'HID_OPEN',
  'HID_WRITE', 'HID_READ', 'HID_ACK_TIMEOUT', 'HTTP_TIMEOUT', 'HTTP_TRANSPORT', 'HTTP_UNAUTHORIZED', 'HTTP_FORBIDDEN',
  'HTTP_RATE_LIMITED', 'HTTP_CLIENT_ERROR', 'HTTP_SERVER_ERROR', 'INVALID_RECORD', 'INVALID_VALUE',
  'LAN_OFFLINE', 'LAN_REQUEST_BODY_TIMEOUT', 'LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY',
  'LAN_REJECTED_RECONNECT_REQUIRED', 'LAN_DEVICE_ID', 'LAN_RESPONSE', 'LAN_TASK', 'LAN_BUSY',
  'LAN_AUTHENTICATION', 'LAN_PAIRING', 'OFFLINE_ACTIVATION_UNAVAILABLE', 'OTA_BUSY', 'QUERY_BUSY',
  'RECLAIM_PENDING', 'RECORD_CORRUPT', 'RESPONSE_TOO_LARGE', 'REVISION_CONFLICT',
  'STORAGE_UNAVAILABLE', 'STORAGE_READ_FAILED', 'STORAGE_WRITE_FAILED', 'STORAGE_DELETE_FAILED',
  'STORAGE_FULL', 'TRANSFER_NOT_CONFIRMED', 'TRANSFER_DEVICE_ID_MISMATCH',
  'CREDENTIAL_BINDING_MISMATCH', 'FIRMWARE_SYNC_PROTOCOL_REQUIRED', 'INVALID_SYNC_ACK',
] as const;

type SyncStatus = (typeof statuses)[number];
type SyncHistoryItem = {
  provider?: (typeof providers)[number];
  status: SyncStatus;
  stage?: (typeof stages)[number];
  code?: (typeof errorCodes)[number];
  owner?: (typeof owners)[number];
};

export type SyncHistoryReport = {
  time: number;
  direction: (typeof directions)[number];
  items: SyncHistoryItem[];
  status?: SyncStatus;
  stage?: (typeof stages)[number];
  code?: (typeof errorCodes)[number];
};

function member<T extends string>(values: readonly T[], value: unknown): T | undefined {
  return values.find(candidate => candidate === value);
}

function projectItem(value: unknown): SyncHistoryItem | undefined {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return;
  const row = value as Record<string, unknown>;
  const status = member(statuses, row.status);
  if (!status) return;
  return {
    status,
    provider: member(providers, row.provider),
    stage: member(stages, row.stage),
    code: member(errorCodes, row.code),
    owner: member(owners, row.owner),
  };
}

function projectReport(value: unknown): SyncHistoryReport | undefined {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return;
  const report = value as Record<string, unknown>;
  const time = report.time;
  const direction = member(directions, report.direction);
  if (!direction || typeof time !== 'number' || !Number.isSafeInteger(time) || time <= 0 || time > 8.64e15) return;
  if (!Array.isArray(report.items)) return;
  const items = report.items.slice(0, rowLimit).map(projectItem).filter(item => item !== undefined);
  return {
    time,
    direction,
    items,
    status: member(statuses, report.status),
    stage: member(stages, report.stage),
    code: member(errorCodes, report.code),
  };
}

export function readSyncHistory(): SyncHistoryReport[] {
  try {
    const stored: unknown = JSON.parse(localStorage.getItem(key) ?? '[]');
    if (!Array.isArray(stored)) return [];
    return stored.slice(0, historyLimit).map(projectReport).filter(report => report !== undefined);
  } catch {
    return [];
  }
}

export function appendSyncHistory(report: unknown): void {
  const entry = projectReport(report);
  if (!entry) return;
  try {
    const history = readSyncHistory();
    localStorage.setItem(key, JSON.stringify([entry, ...history].slice(0, historyLimit)));
  } catch {
    // Keep the live sync result available when local storage is unavailable.
  }
}
