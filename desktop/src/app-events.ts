import type { Draft, Metric } from './accounts.ts';

type QueryData = Pick<Draft, 'subscription' | 'now' | 'status' | 'updated'> & { metrics?: Metric[] };

export type QueryMetrics = {
  account: string;
  metrics: Metric[];
  data?: QueryData;
  source: NonNullable<Draft['source']>;
  queriedAt?: number;
};

export type SyncReportItem = {
  id: string;
  name: string;
  provider?: string;
  stage?: string;
  code?: string;
  owner?: string;
  status: 'success' | 'failed' | 'skipped' | 'conflict' | 'same';
  detail: string;
  configuration?: string;
  authentication?: string;
  quota?: string;
};

export type SyncReport = {
  device_id: string;
  direction: 'push' | 'pull';
  time: number;
  items: SyncReportItem[];
  status?: 'failed';
  message?: string;
  stage?: string;
  code?: string;
};

type DocumentSignal =
  | 'aqm-account'
  | 'aqm-library'
  | 'aqm-account-changing'
  | 'aqm-config'
  | 'aqm-context'
  | 'aqm-pull-all'
  | 'aqm-push-accounts'
  | 'aqm-push-all'
  | 'aqm-sync-preview-retry'
  | 'aqm-sync-inputs'
  | 'aqm-templates';

type DocumentDetails = {
  'aqm-auth-changed': { account: string };
  'aqm-auth-status': { account: string };
  'aqm-device-accounts': { records: DeviceAccountEntry[] };
  'aqm-identity': { account: string; identity: string };
  'aqm-metrics': QueryMetrics;
  'aqm-navigate': { page: string; tab?: string };
  'aqm-route-changed': { page: string; tab?: string };
  'aqm-query-state': { account: string } & (
    { state: 'loading' | 'success'; error?: undefined } | { state: 'error'; error: string }
  );
  'aqm-sync-preview': { direction: 'push' | 'pull'; summary: string; ready: boolean; details?: string[]; notice?: string };
  'aqm-deployment-preview': DeploymentPreview;
  'aqm-sync-report': SyncReport;
  'aqm-task': { account: string; level: 'info' | 'error'; message: string };
};

export type DeviceAccountEntry = {
  id: string; provider?: string; account_name?: string; remark?: string; snapshot_only?: boolean; enabled?: boolean;
};

export type DeploymentPreview = {
  ready: boolean;
  summary: string;
  eligible: string[];
  errors: Record<string, string>;
};

type DocumentDetailEvents = {
  [Name in keyof DocumentDetails]: CustomEvent<DocumentDetails[Name]>;
};

declare global {
  interface DocumentEventMap extends Record<DocumentSignal, Event>, Omit<DocumentDetailEvents, 'aqm-auth-changed'> {
    'aqm-auth-changed': Event & { readonly detail?: DocumentDetails['aqm-auth-changed'] };
  }

  interface WindowEventMap {
    'aqm-ota-active': CustomEvent<boolean | { active: boolean }>;
  }
}

export function emitAppEvent(name: DocumentSignal | 'aqm-auth-changed'): void;
export function emitAppEvent<Name extends keyof DocumentDetails>(name: Name, detail: DocumentDetails[Name]): void;
export function emitAppEvent(name: DocumentSignal | keyof DocumentDetails, detail?: DocumentDetails[keyof DocumentDetails]): void {
  document.dispatchEvent(detail === undefined ? new Event(name) : new CustomEvent(name, { detail }));
}

export function publishOtaActive(active: boolean): void {
  window.dispatchEvent(new CustomEvent('aqm-ota-active', { detail: active }));
}
