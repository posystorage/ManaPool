import { emitAppEvent, type QueryMetrics } from './app-events.ts';

type QueryReport = { data?: QueryMetrics['data']; queried_at?: number };

export function publishQueryMetrics(account: string, report: QueryReport, source: QueryMetrics['source'], fallbackTime?: number) {
  emitAppEvent('aqm-metrics', {
    account, metrics: report.data?.metrics ?? [], data: report.data, source,
    queriedAt: report.queried_at ?? fallbackTime,
  });
}
