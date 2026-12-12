import type { Account, Draft } from './accounts.ts';
import type { Provider } from './model.ts';
import { antigravityFamilies, bucket, isLegacyArgonMetric, type AntigravityFamily } from './model/metrics.ts';
import { buildOverview, formatLocalDate, periodLabel, timestampSeconds, type OverviewMetric } from './overview.ts';
import { queryError } from './provider-config.ts';

export type DashboardMetric = {
  tag: string;
  label: string;
  text: string;
  percent?: number;
  valueIsRemainingPercent: boolean;
  reset?: string;
  identity?: string;
  quotaGroup?: AntigravityFamily;
  windowLabel?: string;
  resetIn?: string;
  resetSeconds?: number;
};

type DashboardSnapshot = Partial<Pick<Draft, 'metrics' | 'subscription' | 'now' | 'status' |
  'updated' | 'queriedAt' | 'source' | 'queryState' | 'error'>> & { templateDirty?: boolean };

export type DashboardCard = {
  account: Account;
  brand: string;
  plan: string;
  metrics: DashboardMetric[];
  details: DashboardMetric[];
  note?: string;
  updated: string;
  queriedAt?: string;
  sourceLabel?: string;
  balanceBreakdown?: { grantedPercent?: number };
  status?: string;
  verified: boolean;
};

export function antigravityQuotaGroups(metrics: DashboardMetric[]) {
  const groups = antigravityFamilies.map(family => ({
    name: family === 'gemini' ? 'Gemini' : 'Claude',
    metrics: metrics.filter(metric => metric.quotaGroup === family),
  })).filter(group => group.metrics.length);
  const other = metrics.filter(metric => !metric.quotaGroup);
  return { groups, other };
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
    return '查询状态未知，请在设置与诊断中查看查询日志。';
  }
  if (draft?.source === 'replay') return '离线回放数据，尚未验证真实账号';
  if (draft?.metrics?.length && !draft.source) return '缓存数据，来源未知';
}

/** Omit the model-limit notice on the dashboard only. Preserve errors and source warnings. */
export function buildDashboardSummaryCard(account: Account, draft?: DashboardSnapshot): DashboardCard {
  return buildDashboardCard(account, draft?.status === 'METRICS_TRUNCATED' ? { ...draft, status: undefined } : draft);
}

/** Keep the complete result for the account page, including model-level quotas. */
export function dashboardSummary(card: DashboardCard) {
  const candidates = card.metrics;
  const barsOnly = candidates.every(metric => metric.percent !== undefined);
  const limit = barsOnly ? 6 : 4;
  const visible = candidates.slice(0, limit);
  if (visible.length < candidates.length) {
    // Keep the first (primary) metric and the earliest reset even when it arrived last.
    const earliest = candidates.filter(m => m.resetSeconds !== undefined)
      .sort((a, b) => a.resetSeconds! - b.resetSeconds!)[0];
    if (earliest && !visible.includes(earliest)) visible[limit - 1] = earliest;
  }
  // A pair of leading quotas can share a row above full-width balances or dates.
  const columns = visible.length > 2 && visible.slice(0, 2).every(metric => metric.percent !== undefined);
  return { visible, columns, hidden: card.details.length - visible.length };
}

// Only the primary currency's two matching components can share the wallet row.
// A zero or inconsistent total is still useful text but cannot support a chart.
function deepSeekBreakdown(metrics: OverviewMetric[]): DashboardCard['balanceBreakdown'] {
  const [total, granted, toppedUp] = metrics;
  if (!total?.unit || total.tag !== `balance.${total.unit}.total_balance` ||
      granted?.unit !== total.unit || granted.tag !== `balance.${total.unit}.granted_balance` ||
      toppedUp?.unit !== total.unit || toppedUp.tag !== `balance.${total.unit}.topped_up_balance`) return;
  const amount = Number(total.raw.value), gift = Number(granted.raw.value), cash = Number(toppedUp.raw.value);
  if (amount <= 0 || gift < 0 || cash < 0 || Math.abs(amount - (gift + cash)) > amount * Number.EPSILON * 4) return {};
  return { grantedPercent: Math.min(100, gift / amount * 100) };
}

export function buildDashboardCard(account: Account, draft?: DashboardSnapshot, now = Date.now() / 1000): DashboardCard {
  const overview = buildOverview({ account, metrics: draft?.metrics ?? [], context: { ...draft, now } });
  const antigravity = account.provider === 'antigravity';
  const selected = [overview.primary, ...overview.auxiliary].filter((m): m is OverviewMetric => !!m);
  const shown = account.provider === 'deepseek' && selected.length
    ? [...selected, ...overview.details.filter(m => !selected.some(s => s.tag === m.tag))]
    : overview.details;
  const labelCounts = new Map<string, number>();
  const currencies = new Set(shown.filter(m => m.tag.startsWith('balance.')).map(m => m.unit).filter(Boolean));
  for (const metric of shown) {
    labelCounts.set(metric.label, (labelCounts.get(metric.label) ?? 0) + 1);
  }
  const details = shown.map(metric => {
    const reset = [metric.resetIn, metric.resetAt].filter(Boolean).join(' · ') || undefined;
    const identity = (labelCounts.get(metric.label) ?? 0) > 1 ?
      [metric.pool, metric.tag].filter(Boolean).join(' · ') : undefined;
    const text = metric.raw.status === 'expires' ? formatLocalDate(metric.raw.value) ?? metric.text : metric.text;
    const percent = metricPercent(account.provider, metric);
    const valueIsRemainingPercent = percent !== undefined && metric.raw.unit === '%' && Number(metric.raw.value) === percent;
    const quotaGroup = antigravity ? bucket(metric.raw)?.family : undefined;
    const label = account.provider === 'deepseek' && currencies.size > 1 && metric.tag.startsWith('balance.') && metric.unit
      ? `${metric.label} · ${metric.unit}` : metric.label;
    return {
      tag: metric.tag, label, text, percent, valueIsRemainingPercent, reset, identity, quotaGroup,
      windowLabel: quotaGroup ? periodLabel(metric.raw) : undefined,
      resetIn: metric.resetIn, resetSeconds: timestampSeconds(metric.raw.reset_at),
    };
  });
  const metrics = !antigravity ? details : selected.length
    ? selected.flatMap(m => details.find(d => d.tag === m.tag) ?? [])
    : details.filter((_, index) => !isLegacyArgonMetric(shown[index].raw));
  const seconds = timestampSeconds(draft?.queriedAt);
  const updatedAt = formatLocalDate(seconds);
  const queriedAt = seconds === undefined ? undefined :
    `${updatedAt}:${String(new Date(seconds * 1000).getSeconds()).padStart(2, '0')}`;
  const source = draft?.source === 'desktop_live' ? '桌面' : draft?.source === 'device' ? '设备' :
    draft?.source === 'desktop_snapshot' ? '设备保存的电脑快照' : draft?.source === 'replay' ? '离线回放' : undefined;
  const dataUpdated = formatLocalDate(draft?.updated);
  const updated = updatedAt ? `${draft?.source === 'replay' ? '上次回放' : '上次成功查询'} ${updatedAt}${source ? ` · ${source}` : ''}` :
    draft?.source === 'replay' ? '尚无回放时间 · 离线回放' :
    dataUpdated ? `数据更新时间 ${dataUpdated} · 查询时间未知` : '尚无成功查询记录';
  return { account, brand: overview.brand, plan: overview.plan, metrics, details, updated, queriedAt, sourceLabel: source,
    balanceBreakdown: account.provider === 'deepseek' ? deepSeekBreakdown(selected) : undefined,
    status: statusText({ ...draft, status: overview.status }), note: overview.note, verified: overview.verified };
}
