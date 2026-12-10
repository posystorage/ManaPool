import type { Account, Draft } from './accounts.ts';
import type { Provider } from './model.ts';
import { antigravityFamilies, bucket, isAntigravityArgonQuota, type AntigravityFamily } from './model/metrics.ts';
import { buildOverview, formatLocalDate, periodLabel, type OverviewMetric } from './overview.ts';
import { queryError } from './provider-config.ts';

export type DashboardMetric = {
  tag: string;
  label: string;
  text: string;
  percent?: number;
  valueIsRemainingPercent: boolean;
  reset?: string;
  identity?: string;
  quotaGroup?: AntigravityFamily | 'argon';
  windowLabel?: string;
  resetIn?: string;
};

type DashboardSnapshot = Partial<Pick<Draft, 'metrics' | 'subscription' | 'now' | 'status' |
  'updated' | 'queriedAt' | 'source' | 'queryState' | 'error'>> & { templateDirty?: boolean };

export type DashboardCard = {
  account: Account;
  brand: string;
  plan: string;
  metrics: DashboardMetric[];
  updated: string;
  status?: string;
  verified: boolean;
};

export function antigravityQuotaGroups(metrics: DashboardMetric[]) {
  const argon = metrics.find(metric => metric.quotaGroup === 'argon');
  const groups = antigravityFamilies.map(family => ({
    name: family === 'gemini' ? 'Gemini' : 'Claude',
    metrics: metrics.filter(metric => metric.quotaGroup === family),
  })).filter(group => group.metrics.length);
  const other = metrics.filter(metric => !metric.quotaGroup);
  return { argon, groups, other };
}

function failureReason(error: string): string {
  if (error === 'AUTH_REFRESH_DEVICE_REQUIRED' || error.startsWith('此账号由设备负责刷新认证')) {
    return '设备负责续期，当前访问凭据需要更新。请核对所属设备和认证状态。';
  }
  return /^[A-Z][A-Z0-9_]*$/.test(error) ? queryError(error) : error;
}

function metricPercent(provider: Provider, metric: OverviewMetric): number | undefined {
  const value = metric.raw.value;
  const numeric = typeof value === 'number' ? value : typeof value === 'string' && value.trim() ? Number(value) : NaN;
  if (metric.tag.startsWith('balance.') || !Number.isFinite(numeric) || metric.text === '--') return;
  const knownRemaining = provider === 'codex' ? /^(general|code_review)\./.test(metric.tag) :
    provider === 'claude' ? /^(five_hour|seven_day(?:_.+)?)$/.test(metric.tag) :
    provider === 'antigravity' ? /^(quota|model)\./.test(metric.tag) :
    provider === 'kimi-code' ? /^(usage|window\.\d+)$/.test(metric.tag) :
    provider === 'glm-coding-plan' ? /^(tokens\.(5h|week|unspecified)|credits\.(5h|week)|mcp)$/.test(metric.tag) :
    provider === 'copilot' ? /^(chat|completions|premium_models|premium_interactions)$/.test(metric.tag) : false;
  const percent = metric.raw.remaining_percent ??
    (knownRemaining && metric.raw.unit === '%' ? numeric : undefined);
  if (typeof percent !== 'number' || !Number.isFinite(percent) || percent < 0 || percent > 100) return;
  return percent;
}

function statusText(draft?: DashboardSnapshot): string | undefined {
  if (draft?.queryState === 'loading') return '正在查询';
  if (draft?.queryState === 'error' || draft?.error) {
    return `查询失败：${draft.error ? failureReason(draft.error) : '未提供失败原因，请查看账号详情。'}`;
  }
  if (draft?.status === 'METRICS_TRUNCATED') return queryError('METRICS_TRUNCATED');
  const partial = /^(MODELS|SUMMARY|RESET_CREDITS)_(.+)$/.exec(draft?.status ?? '');
  if (partial) {
    const subject = { MODELS: '模型明细', SUMMARY: '额度汇总', RESET_CREDITS: '重置卡' }[partial[1]];
    return `${subject}未完整获取：${failureReason(partial[2])}`;
  }
  if (draft?.status === 'partial') return '本次结果部分缺失';
  if (draft?.status && !['ok', 'success', 'ready'].includes(draft.status.toLowerCase())) {
    return '查询结果包含未识别状态，请查看账号详情。';
  }
  if (draft?.source === 'replay') return '离线回放数据，尚未验证真实账号';
  if (draft?.metrics?.length && !draft.source) return '缓存数据，来源未知';
}

export function buildDashboardCard(account: Account, draft?: DashboardSnapshot, now = Date.now() / 1000): DashboardCard {
  const overview = buildOverview({ account, metrics: draft?.metrics ?? [], context: { ...draft, now } });
  const antigravity = account.provider === 'antigravity';
  const shown = antigravity ? (overview.primary ? [overview.primary, ...overview.auxiliary] : []) : overview.details;
  const labelCounts = new Map<string, number>();
  for (const metric of shown) {
    labelCounts.set(metric.label, (labelCounts.get(metric.label) ?? 0) + 1);
  }
  const metrics = shown.map(metric => {
    const reset = [metric.resetIn, metric.resetAt].filter(Boolean).join(' · ') || undefined;
    const identity = (labelCounts.get(metric.label) ?? 0) > 1 ?
      [metric.pool, metric.tag].filter(Boolean).join(' · ') : undefined;
    const text = metric.raw.status === 'expires' ? formatLocalDate(metric.raw.value) ?? metric.text : metric.text;
    const percent = metricPercent(account.provider, metric);
    const valueIsRemainingPercent = percent !== undefined && metric.raw.unit === '%' && Number(metric.raw.value) === percent;
    const quotaGroup = antigravity
      ? (isAntigravityArgonQuota(metric.raw) ? 'argon' as const : bucket(metric.raw)?.family)
      : undefined;
    return {
      tag: metric.tag, label: metric.label, text, percent, valueIsRemainingPercent, reset, identity, quotaGroup,
      windowLabel: quotaGroup && quotaGroup !== 'argon' ? periodLabel(metric.raw) : undefined,
      resetIn: metric.resetIn,
    };
  });
  const updatedAt = formatLocalDate(draft?.queriedAt);
  const source = draft?.source === 'desktop_live' ? '桌面' : draft?.source === 'device' ? '设备' :
    draft?.source === 'replay' ? '离线回放' : undefined;
  const dataUpdated = formatLocalDate(draft?.updated);
  const updated = updatedAt ? `${draft?.source === 'replay' ? '上次回放' : '上次成功查询'} ${updatedAt}${source ? ` · ${source}` : ''}` :
    draft?.source === 'replay' ? '尚无回放时间 · 离线回放' :
    dataUpdated ? `数据更新时间 ${dataUpdated} · 查询时间未知` : '尚无成功查询记录';
  return { account, brand: overview.brand, plan: overview.plan, metrics, updated, status: statusText(draft), verified: overview.verified };
}
