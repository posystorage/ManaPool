import type { Account } from './accounts.ts';
import type { MetricSummary, Provider } from './model.ts';
import { isAntigravityArgonQuota, isBalanceProvider } from './model.ts';
import { antigravityQuotas, bucket, mainMetrics, ordered } from './model/metrics.ts';
import { platformNames } from './platforms.ts';

export type OverviewMetric = {
  tag: string; label: string; text: string; unit: string; available: boolean;
  percent?: number; resetAt?: string; resetIn?: string; pool?: string; window?: string;
  raw: MetricSummary;
};
export type OverviewInput = {
  account: Account; metrics: MetricSummary[];
  context?: { subscription?: { plan?: string }; now?: number; status?: string; updated?: string;
    queriedAt?: number; source?: string; queryState?: 'idle' | 'loading' | 'success' | 'error'; error?: string; templateName?: string; templateDirty?: boolean };
  auth?: unknown; templateName?: string;
};
export type Overview = {
  brand: string; plan: string; primary?: OverviewMetric; auxiliary: OverviewMetric[];
  details: OverviewMetric[];
  resetCredits?: { count: number; text: string; expiresAt?: string; expiresIn?: string };
  state: 'empty' | 'loading' | 'ready' | 'retained' | 'error' | 'unverified'; verified: boolean;
  status?: string; note?: string; error?: string; source?: string; updated?: string; templateName?: string; templateDirty?: boolean;
};

export function brandName(provider = ''): string {
  return (platformNames as Record<string, string>)[provider] ?? provider;
}
/** Deliberately the same exact aliases as card_plan_tag in the shared renderer. */
export function planTag(provider: string, raw?: string): string {
  const plan = (raw ?? '').replace(/^[ \t\n\r\f\v]+|[ \t\n\r\f\v]+$/g, '').replace(/[A-Z]/g, c => c.toLowerCase()).replace(/[_ \t\n\r\f\v]/g, '-');
  if (new TextEncoder().encode(plan).length > 96) return '';
  const groups: Record<string, Record<string, string[]>> = {
    codex: { FREE: ['free'], PLUS: ['plus'], K12: ['k12'], TEAM: ['team'],
      PRO100: ['pro100', 'prolite', 'pro-lite', 'pro-5x', 'codex-pro-5x', 'pro-100', 'chatgptprolite'],
      PRO200: ['pro200', 'pro', 'pro-20x', 'codex-pro-20x', 'pro-200', 'chatgptpro'],
      PRO500: ['pro500', 'promax', 'pro-max', 'pro-500', 'chatgptpromax'] },
    antigravity: { FREE: ['free', 'free-tier', 'standard-tier', 'legacy'], PLUS: ['plus', 'g1-plus', 'g1-plus-tier'], PRO: ['pro', 'g1-pro', 'g1-pro-tier'], ULTRA: ['ultra', 'g1-ultra', 'g1-ultra-tier'] },
    claude: { FREE: ['free'], PRO: ['pro'], MAX: ['max'], MAX5X: ['max5x', 'max-5x'], MAX20X: ['max20x', 'max-20x'] },
  };
  const mapped = Object.entries(groups[provider] ?? {}).find(([, aliases]) => aliases.includes(plan))?.[0];
  if (mapped) return mapped;
  if (['copilot', 'kiro', 'trae', 'trae-solo', 'trae-cn', 'trae-solo-cn', 'kimi-code', 'zcode', 'glm-coding-plan'].includes(provider)
      && plan && raw && !/[\x00-\x1f\x7f]/.test(raw)) return raw;
  return '';
}

export function timestampSeconds(value: unknown): number | undefined {
  if (typeof value === 'string') {
    const text = value.trim();
    if (/^\d+(?:\.\d+)?$/.test(text)) value = Number(text);
    else {
      const iso = /^(\d{4})-(\d{2})-(\d{2})T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})$/i.exec(text);
      if (!iso) return;
      const year = Number(iso[1]), month = Number(iso[2]), day = Number(iso[3]);
      if (year < 1970 || month < 1 || month > 12 || day < 1 || day > new Date(Date.UTC(year, month, 0)).getUTCDate()) return;
      const seconds = Date.parse(text) / 1000;
      return Number.isFinite(seconds) && seconds >= 0 && seconds <= 253402300799 ? seconds : undefined;
    }
  }
  if (typeof value !== 'number' || !Number.isFinite(value) || value < 0) return;
  const seconds = value > 1e12 ? value / 1000 : value;
  return seconds <= 253402300799 ? seconds : undefined;
}
export function formatLocalDate(value: unknown): string | undefined {
  const seconds = timestampSeconds(value);
  if (seconds === undefined) return;
  const date = new Date(seconds * 1000), pad = (n: number) => String(n).padStart(2, '0');
  return `${String(date.getFullYear()).padStart(4, '0')}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}`;
}
export function formatResetIn(value: unknown, now = Date.now() / 1000): string | undefined {
  const seconds = timestampSeconds(value);
  if (seconds === undefined || !Number.isFinite(now)) return;
  const left = Math.ceil(seconds - now);
  if (left <= 0) return '待刷新';
  if (left >= 86400) return `${Math.floor(left / 86400)}天${Math.floor(left % 86400 / 3600)}时后重置`;
  if (left >= 3600) return `${Math.floor(left / 3600)}时${Math.floor(left % 3600 / 60)}分后重置`;
  return `${Math.ceil(left / 60)}分钟后重置`;
}
function number(m: MetricSummary): number | undefined {
  if (m.status === 'unavailable' || m.status === 'error' || m.value === null || m.value === undefined || typeof m.value === 'string' && !m.value.trim()) return;
  const n = typeof m.value === 'number' ? m.value : Number(m.value);
  return Number.isFinite(n) ? n : undefined;
}
function percent(m: MetricSummary): boolean {
  const n = number(m); return m.unit === '%' && n !== undefined && n >= 0 && n <= 100;
}
function timestampMetric(m: MetricSummary): boolean {
  return m.unit === 'timestamp' || m.tag === 'reset_credits.next_expires_at';
}
export function periodSeconds(m: MetricSummary): number | undefined {
  if (Number.isFinite(m.period_seconds) && m.period_seconds! > 0) return m.period_seconds;
  const window = m.window?.toLowerCase();
  const known: Record<string, number> = { five_hour: 18000, '5h': 18000, seven_day: 604800, week: 604800, weekly: 604800, month: 2592000, monthly: 2592000, day: 86400, daily: 86400, hour: 3600, hourly: 3600 };
  if (window && known[window]) return known[window];
  const match = /^(\d+)(s|h|d)$/.exec(window ?? '');
  if (match) {
    const seconds = Number(match[1]) * ({ s: 1, h: 3600, d: 86400 } as Record<string, number>)[match[2]];
    if (Number.isFinite(seconds) && seconds > 0) return seconds;
  }
  // Claude names explicitly identify their periods; primary/secondary never do.
  if (m.tag === 'five_hour') return 18000;
  if (m.tag === 'seven_day' || m.tag.startsWith('seven_day_')) return 604800;
}
export function periodLabel(m: MetricSummary): string | undefined {
  const seconds = periodSeconds(m);
  if (seconds === undefined) return;
  if (m.window?.toLowerCase() === 'month' || m.window?.toLowerCase() === 'monthly') return '本月';
  if (seconds === 604800) return '本周';
  if (seconds % 86400 === 0) return `${seconds / 86400}天`;
  if (seconds % 3600 === 0) return `${seconds / 3600}小时`;
  if (seconds % 60 === 0) return `${seconds / 60}分钟`;
  return `${seconds}秒`;
}
export function metricLabel(provider: string, m: MetricSummary): string {
  if (provider === 'openai-usage') {
    if (m.tag.startsWith('cost.')) return '本月费用';
    if (m.tag === 'completions.input') return '输入';
    if (m.tag === 'completions.output') return '输出';
    if (m.tag === 'completions.requests') return '请求次数';
  }
  if (m.tag === 'reset_credits.available_count') return '重置卡';
  if (m.tag === 'reset_credits.next_expires_at') return '最近到期';
  const balance = /^balance\.([^.]+)\.(total_balance|granted_balance|topped_up_balance|limit|used|quota_remaining)$/.exec(m.tag);
  if (provider === 'deepseek' && balance?.[2] === 'total_balance') return '总可用余额';
  if (provider === 'kimi-api' && balance && m.label?.trim()) return m.label.trim();
  if (balance) return ({ total_balance: '可用余额', granted_balance: '赠送余额', topped_up_balance: '充值余额', limit: '总额度', used: '已用金额', quota_remaining: '密钥剩余额度' } as Record<string,string>)[balance[2]];
  const period = periodLabel(m);
  if (provider === 'antigravity' && isAntigravityArgonQuota(m)) return `Argon · ${period}`;
  if (provider === 'codex' && (m.pool === 'general' || m.tag.startsWith('general.')) && period) return `通用 · ${period}`;
  if (provider === 'claude') {
    if (m.tag === 'five_hour') return '会话 · 5小时';
    if (m.tag === 'seven_day') return '本周';
    if (m.tag === 'seven_day_sonnet') return 'Sonnet · 本周';
    if (m.tag === 'seven_day_opus') return 'Opus · 本周';
  }
  if (provider === 'antigravity' && m.tag.startsWith('quota.') && period) {
    const known = /^(3p|claude|gemini)[-:](?:5h|weekly|monthly|daily|\d+[shd])$/i.exec(m.pool ?? '');
    if (known) return `${known[1].toLowerCase() === 'gemini' ? 'Gemini' : 'Claude'} · ${period}`;
  }
  return m.label?.trim() || m.tag;
}
export function formatMetricValue(m: MetricSummary): string {
  if (m.status === 'unavailable' || m.status === 'error') return '--';
  if (timestampMetric(m)) return formatLocalDate(m.value) ?? '--';
  const value = number(m);
  if (value === undefined) return typeof m.value === 'string' && m.value.trim() && !/^(?:nan|[+-]?infinity|[+-]?inf|--)$/i.test(m.value.trim()) ? m.value.trim() : '--';
  const formatted = new Intl.NumberFormat('zh-CN', { maximumFractionDigits: m.unit === '%' ? 1 : 4 }).format(value);
  const unit = m.unit ?? '';
  const currency = ({ CNY: '¥', RMB: '¥', USD: '$', EUR: '€', '¥': '¥', '$': '$', '€': '€' } as Record<string,string>)[unit];
  return currency ? `${currency}${formatted}` : unit === '%' ? `${formatted}%` : `${formatted}${unit ? ` ${unit}` : ''}`;
}
function present(provider: Provider, m: MetricSummary, now: number, balance: boolean): OverviewMetric {
  const value = number(m), resetAt = formatLocalDate(m.reset_at);
  const available = timestampMetric(m) ? m.status !== 'unavailable' && m.status !== 'error' && timestampSeconds(m.value) !== undefined : value !== undefined;
  const p = m.remaining_percent ?? (percent(m) ? value : undefined);
  return { tag: m.tag, label: metricLabel(provider, m), text: formatMetricValue(m), unit: m.unit ?? '', available,
    ...(!balance && percent(m) && p !== undefined && Number.isFinite(p) && p >= 0 && p <= 100 ? { percent: p } : {}),
    ...(resetAt ? { resetAt, resetIn: formatResetIn(m.reset_at, now) } : {}), pool: m.pool, window: m.window, raw: { ...m } };
}
function select(provider: Provider, metrics: MetricSummary[], balance: boolean): MetricSummary[] {
  const available = metrics.filter(m => number(m) !== undefined && !timestampMetric(m));
  const sorted = (items: MetricSummary[]) => [...items].sort((a,b) => (periodSeconds(a) ?? Infinity) - (periodSeconds(b) ?? Infinity) || a.tag.localeCompare(b.tag));
  if (balance) {
    const totals = available.filter(m => /^balance\.[^.]+\.total_balance$/.test(m.tag)).sort((a,b) => a.tag.localeCompare(b.tag));
    const main = totals.find(m => m.tag === 'balance.CNY.total_balance') ?? totals[0];
    if (!main) return [];
    const prefix = main.tag.slice(0, main.tag.lastIndexOf('.') + 1);
    const companions = ['granted_balance', 'topped_up_balance', 'limit', 'used', 'quota_remaining'].flatMap(field => available.filter(m => m.tag === prefix + field));
    return [main, ...companions, ...totals.filter(m => m !== main)];
  }
  if (provider === 'codex') return sorted(available.filter(m => percent(m) && (m.pool === 'general' || m.tag.startsWith('general.')) && periodSeconds(m) !== undefined));
  if (provider === 'claude') return sorted(available.filter(m => percent(m) && (m.tag === 'five_hour' || m.tag === 'seven_day' || m.tag.startsWith('seven_day_'))));
  if (provider === 'antigravity') {
    const percentages = available.filter(percent);
    const fallback = mainMetrics(percentages, 'antigravity');
    const argon = ordered(percentages).find(isAntigravityArgonQuota);
    const pools = antigravityQuotas(percentages);
    if (!argon && !pools.length) return fallback;
    // The older card also recognizes explicit extra windows such as a monthly pool.
    const extra = fallback.filter(m => m.tag.startsWith('quota.') && !bucket(m) && !isAntigravityArgonQuota(m));
    return [...(argon ? [argon] : []), ...pools, ...extra];
  }
  return sorted(available);
}
export function buildOverview(input: OverviewInput): Overview {
  const { account, metrics, context } = input, now = context?.now ?? Date.now() / 1000;
  const balance = isBalanceProvider(account.provider) || metrics.some(m => /^balance\.[^.]+\.total_balance$/.test(m.tag));
  const selected = select(account.provider, metrics, balance);
  const countMetric = metrics.find(m => m.tag === 'reset_credits.available_count'), count = countMetric ? number(countMetric) : undefined;
  let resetCredits: Overview['resetCredits'];
  if (account.provider === 'codex' && count !== undefined && count > 0 && Number.isInteger(count)) {
    const expiry = metrics.find(m => m.tag === 'reset_credits.next_expires_at');
    const expiresAt = expiry && expiry.status !== 'unavailable' && expiry.status !== 'error' ? formatLocalDate(expiry.value) : undefined;
    const relative = expiresAt && expiry ? formatResetIn(expiry.value, now) : undefined;
    resetCredits = { count, text: `重置卡 ${count}次`, ...(expiresAt ? { expiresAt, expiresIn: relative?.replace('后重置', '后到期').replace('待刷新', '已到期') } : {}) };
  }
  const primary = selected[0] ? present(account.provider, selected[0], now, balance) : undefined;
  const hasData = !!primary || !!resetCredits;
  // The original organization script used the reporting period as its success status.
  const organizationUsage = account.provider === 'openai-usage' && metrics.some(m => m.tag.startsWith('cost.') || m.tag.startsWith('completions.'));
  const status = organizationUsage && context?.status === 'UTC 本月，含今日未完成数据' ? 'ok' : context?.status;
  const note = organizationUsage ? '按 UTC 统计本月费用和用量，今日数据尚未结算。' : undefined;
  const failed = context?.queryState === 'error' || !!context?.error || !!status && !['ok', 'success', 'ready', 'metrics_truncated'].includes(status.toLowerCase());
  const verified = context?.queryState === 'success' && ['desktop_live', 'device'].includes(context.source ?? '') && !context.templateDirty && !failed;
  const state: Overview['state'] = context?.queryState === 'loading' ? 'loading' : failed ? hasData ? 'retained' : 'error' : !hasData ? 'empty' : verified ? 'ready' : 'unverified';
  const updated = formatLocalDate(context?.queriedAt ?? context?.updated) ?? context?.updated;
  return { brand: brandName(account.provider), plan: planTag(account.provider, context?.subscription?.plan), primary,
    auxiliary: (account.provider === 'antigravity' ? selected.slice(1) : selected.slice(1, resetCredits ? 3 : 4)).map(m => present(account.provider, m, now, balance)),
    details: metrics.map(m => present(account.provider, m, now, balance)), resetCredits,
    state, verified, status, note, error: context?.error, source: context?.source, updated,
    templateName: input.templateName ?? context?.templateName, templateDirty: context?.templateDirty };
}
