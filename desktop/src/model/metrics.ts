import { hasSubscriptionWindows, isBalanceProvider, extendedProvider, type Provider } from "./providers.ts";

export type MetricSummary = {
  tag: string;
  label?: string;
  value?: number | string | null;
  unit?: string;
  remaining_percent?: number;
  reset_at?: string | number;
  pool?: string;
  window?: string;
  period_seconds?: number;
  status?: string;
};

export function usable(m: MetricSummary): boolean {
  if (m.status === "unavailable" || m.status === "error") return false;
  return typeof m.value === "number"
    ? Number.isFinite(m.value)
    : typeof m.value === "string" &&
        m.value.trim() !== "" &&
        Number.isFinite(Number(m.value));
}
function percentage(m: MetricSummary): boolean {
  return usable(m) && m.unit === "%" && typeof m.value === "number";
}
/** Verified hub bucket ID; model names and labels do not identify this quota. */
export function isAntigravityArgonQuota(m: MetricSummary): boolean {
  return m.tag.startsWith("quota.") && percentage(m) &&
    m.pool === "gemini-argon-wtu-weekly" && windowName(m) === "week";
}
/** Old device reports may lack the pool, unit, status or period. Never filter by display name. */
export function isLegacyArgonMetric(m: MetricSummary): boolean {
  return m.tag === "quota.gemini-argon-wtu-weekly" || m.pool === "gemini-argon-wtu-weekly";
}
export function windowName(m: MetricSummary): string | undefined {
  const value = m.window?.toLowerCase();
  if (value === "month" || value === "monthly") return "month";
  if (m.period_seconds && Number.isFinite(m.period_seconds) && m.period_seconds > 0) {
    const seconds = m.period_seconds;
    return seconds === 18000 ? "5h" : seconds === 604800 ? "week" : `${seconds}s`;
  }
  if (!value) return;
  return ({ weekly: "week", monthly: "month", "30d": "2592000s", daily: "day", hourly: "hour", five_hour: "5h", seven_day: "week" } as Record<string,string>)[value] ??
    (/^(?:\d+(?:s|h|d)|week|month|day|hour)$/.test(value) ? value : undefined);
}
export function balanceMetrics(metrics: MetricSummary[]): boolean {
  return metrics.some(m => /^balance\.[^.]+\.total_balance$/.test(m.tag));
}
export function ordered<T extends MetricSummary>(metrics: T[]): T[] {
  return [...metrics].sort((a, b) => a.tag.localeCompare(b.tag));
}
export const antigravityFamilies = ["gemini", "claude"] as const;
export type AntigravityFamily = (typeof antigravityFamilies)[number];

export function antigravityModelFamily(m: MetricSummary): AntigravityFamily | undefined {
  if (!m.tag.startsWith("model.")) return;
  const name = `${m.tag} ${m.label ?? ""}`.toLowerCase();
  return name.includes("claude")
    ? "claude"
    : name.includes("gemini")
      ? "gemini"
      : undefined;
}
/** Keep distinct concrete models; neither names nor similar values prove a shared pool. */
function antigravityModels<T extends MetricSummary>(metrics: T[], familyOrder: readonly AntigravityFamily[]): T[] {
  const models = ordered(metrics.filter(percentage));
  return familyOrder.flatMap((family) => {
    const candidates = models.filter((m) => antigravityModelFamily(m) === family);
    candidates.sort((a, b) => {
      const rank = (m: T) =>
        /sonnet|gemini.*pro|pro.*gemini/i.test(`${m.tag} ${m.label ?? ""}`)
          ? 0
          : 1;
      return rank(a) - rank(b) || a.tag.localeCompare(b.tag);
    });
    return candidates.length ? [candidates[0]] : [];
  });
}
export function mainMetrics<T extends MetricSummary>(
  metrics: T[],
  provider: Provider,
  familyOrder: readonly AntigravityFamily[] = antigravityFamilies,
): T[] {
  if (provider === "openai-usage") {
    const costs = ordered(metrics.filter(m => m.tag.startsWith("cost.") && (usable(m) || (m.tag === "cost.none" && m.value === "无已报告费用"))));
    const usage = ordered(metrics.filter(m => m.tag.startsWith("completions.") && usable(m)));
    return [...costs, ...usage].slice(0, 4);
  }
  const available = ordered(metrics.filter(m => usable(m) && (provider !== "antigravity" || !isLegacyArgonMetric(m))));
  if (isBalanceProvider(provider) || balanceMetrics(metrics)) {
    const balances = available.filter((m) =>
      /^balance\.[^.]+\.total_balance$/.test(m.tag),
    );
    return balances.length
      ? [
          balances.find((m) => m.tag === "balance.CNY.total_balance") ??
            balances[0],
        ]
      : [];
  }
  if (provider === "codex") {
    const general = available.filter(
      (m) =>
        percentage(m) &&
        (m.pool === "general" || (!m.pool && m.tag.startsWith("general."))),
    );
    const duration = (m: T) => m.period_seconds ?? ({"5h":18000,week:604800,month:2592000,day:86400,hour:3600} as Record<string,number>)[windowName(m) ?? ""] ?? Number(windowName(m)?.replace(/s$/, ""));
    return general.filter(m => !!windowName(m)).sort((a,b) => duration(a)-duration(b) || a.tag.localeCompare(b.tag));
  }
  if (provider === "claude")
    return ["five_hour", "seven_day"].flatMap((tag) => {
      const m = available.find((m) => m.tag === tag && percentage(m));
      return m ? [m] : [];
    });
  if (hasSubscriptionWindows(provider))
    return available.filter(percentage).sort((a, b) => (a.period_seconds ?? Infinity) - (b.period_seconds ?? Infinity) || a.tag.localeCompare(b.tag));
  if (extendedProvider(provider)) return available.filter(m => m.unit !== "timestamp").slice(0, 4);
  const knownBuckets = antigravityQuotas(available, familyOrder);
  const explicitBuckets = available.filter(m => percentage(m) && m.tag.startsWith("quota.") && !!windowName(m) && /^(3p|claude|gemini)[-:]/i.test(m.pool ?? ""));
  if (explicitBuckets.some(m => !["5h", "week"].includes(windowName(m)!))) return explicitBuckets;
  if (knownBuckets.length) return knownBuckets;
  const windows = available.filter(
    (m) =>
      percentage(m) &&
      !!m.pool &&
      m.pool !== "credits" &&
      !!windowName(m) &&
      !m.tag.startsWith("credit."),
  );
  // A pair requires the same explicit pool. Never strip bucket suffixes or infer a pool from plan/model names.
  for (const pool of [...new Set(windows.map((m) => m.pool!))].sort()) {
    const five = windows.find((m) => m.pool === pool && windowName(m) === "5h");
    const week = windows.find(
      (m) => m.pool === pool && windowName(m) === "week",
    );
    if (five && week) return [five, week];
  }
  if (windows.length === 1) return windows;
  const models = antigravityModels(available, familyOrder);
  return models.length ? models : windows.slice(0, 1);
}
export function bucket(
  m: MetricSummary,
):
  | { base: string; family: "claude" | "gemini"; window: "5h" | "week" }
  | undefined {
  if (isLegacyArgonMetric(m) || !m.tag.startsWith("quota.") || !percentage(m)) return;
  const match = /^(3p|claude|gemini)[-:](5h|weekly)$/i.exec(m.pool ?? "");
  if (!match) return;
  const window = match[2].toLowerCase() === "5h" ? "5h" : "week";
  if (windowName(m) !== window) return;
  return {
    base: match[1].toLowerCase(),
    family: match[1].toLowerCase() === "gemini" ? "gemini" : "claude",
    window,
  };
}
export function antigravityQuotas<T extends MetricSummary>(metrics: T[], familyOrder: readonly AntigravityFamily[] = antigravityFamilies): T[] {
  const windows = ["5h", "week"] as const;
  const buckets = new Map<AntigravityFamily, Map<string, Map<(typeof windows)[number], T>>>();
  for (const metric of ordered(metrics)) {
    const info = bucket(metric);
    if (!info) continue;
    const family = buckets.get(info.family) ?? new Map<string, Map<(typeof windows)[number], T>>();
    const pool = family.get(info.base) ?? new Map<(typeof windows)[number], T>();
    const suffix = info.window === "5h" ? "5h" : "weekly";
    // LVGL's default aliases prefer the plain tag over its colon-encoded form.
    if (!pool.has(info.window) || metric.tag === `quota.${info.base}-${suffix}`)
      pool.set(info.window, metric);
    family.set(info.base, pool);
    buckets.set(info.family, family);
  }
  return familyOrder.flatMap((family) => {
    const pools = [...(buckets.get(family) ?? [])];
    // Select one pool with the broadest real window coverage for each display family.
    const selected = pools.sort(([a, left], [b, right]) => right.size - left.size || a.localeCompare(b))[0]?.[1];
    return windows.flatMap(window => {
      const metric = selected?.get(window);
      return metric ? [metric] : [];
    });
  });
}

export function preferredMetric<T extends MetricSummary>(
  metrics: T[],
  provider: Provider,
): T | undefined {
  return mainMetrics(metrics, provider)[0];
}

export function shortLabel(
  provider: Provider,
  metric: MetricSummary,
): string | undefined {
  if (provider === "codex") {
    const window = windowName(metric);
    if (!window) return metric.label;
    const known = ({ "5h": "5小时", week: "本周", month: "本月", day: "每日", hour: "每小时" } as Record<string,string>)[window];
    if (known) return known;
    const seconds = metric.period_seconds ?? (/^\d+s$/.test(window) ? Number(window.slice(0,-1)) : undefined);
    return seconds ? seconds % 86400 === 0 ? `${seconds/86400}天` : seconds % 3600 === 0 ? `${seconds/3600}小时` : `${seconds}秒` : window;
  }
  if (provider === "claude")
    return metric.tag === "five_hour" ? "会话" : "本周";
  return undefined;
}
