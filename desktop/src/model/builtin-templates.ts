import { isWideLayout, type Layout } from "../card-layout.ts";
import { antigravityCardVariant, antigravityStackCard } from "./antigravity-layouts.ts";
import { balanceLayout, multiWindowLayout, windowsLayout } from "./compact-layouts.ts";
import { balanceMetrics, mainMetrics, windowName, type MetricSummary } from "./metrics.ts";
import { hasSubscriptionWindows, isBalanceProvider, providers, supportsDevice, type Provider } from "./providers.ts";
import { codexQuotaCard, largeNarrow, largeWide, openaiBalanceTemplate, recommendedCard } from "./recommended-cards.ts";

export type Template = {
  id: string;
  name: string;
  provider?: Provider;
  layout: Layout;
};

const sampleMetrics: Partial<Record<Provider, MetricSummary[]>> = {
  "openai-usage": [
    { tag: "balance.available", label: "API 余额", value: 80, unit: "USD" },
    { tag: "cost.USD", label: "本月费用 USD", value: 12.5, unit: "USD" },
    { tag: "completions.input", label: "Completions 输入", value: 120000, unit: "tokens" },
    { tag: "completions.output", label: "Completions 输出", value: 24000, unit: "tokens" },
    { tag: "completions.requests", label: "Completions 请求", value: 100, unit: "次" },
  ],
  "glm-coding-plan": [
    { tag: "credits.5h", label: "5 小时额度", value: 72, remaining_percent: 72, unit: "%", period_seconds: 18000, reset_at: 1700008160 },
    { tag: "credits.week", label: "每周额度", value: 91, remaining_percent: 91, unit: "%", period_seconds: 604800, reset_at: 1700298800 },
  ],
  "kimi-code": [
    { tag: "window.18000", label: "5 小时额度", value: 68, remaining_percent: 68, unit: "%", period_seconds: 18000, reset_at: 1700008160 },
    { tag: "usage", label: "订阅额度", value: 82, remaining_percent: 82, unit: "%", reset_at: 1700298800 },
  ],
  "kimi-api": ["total_balance", "granted_balance", "topped_up_balance"].map(
    (field, index) => ({ tag: `balance.CNY.${field}`, label: ["可用余额", "代金券余额", "现金余额"][index], value: [96.4, 16.4, 80][index], unit: "CNY" }),
  ),
  newapi: ["total_balance", "granted_balance", "topped_up_balance"].map((field, index) => ({tag:`balance.USD.${field}`,value:[32.4,12.4,20][index],unit:"USD"})),
  sub2api: ["total_balance", "granted_balance", "topped_up_balance"].map((field, index) => ({tag:`balance.USD.${field}`,value:[32.4,12.4,20][index],unit:"USD"})),
  deepseek: ["total_balance", "granted_balance", "topped_up_balance"].map(
    (field, index) => ({ tag: `balance.CNY.${field}`, value: [96.4, 16.4, 80][index], unit: "CNY" }),
  ),
  codex: [
    {
      tag: "general.primary_window",
      pool: "general",
      window: "5H",
      value: 52,
      unit: "%",
      remaining_percent: 52,
      reset_at: 1700008160,
    },
    {
      tag: "general.secondary_window",
      pool: "general",
      window: "week",
      value: 82,
      unit: "%",
      remaining_percent: 82,
      reset_at: 1700298800,
    },
    { tag: "reset_credits.available_count", value: 2, unit: "次" },
    { tag: "reset_credits.next_expires_at", value: 1700298800, unit: "timestamp" },
  ],
  claude: ["five_hour", "seven_day"].map((tag, index) => ({
    tag,
    value: index ? 82 : 52,
    unit: "%",
    remaining_percent: index ? 82 : 52,
    reset_at: index ? 1700298800 : 1700008160,
  })),
  antigravity: ["3p-5h", "3p-weekly", "gemini-5h", "gemini-weekly"].map(
    (name, index) => ({
      tag: `quota.${name}`,
      label: name,
      pool: name,
      window: name.endsWith("-5h") ? "5H" : "week",
      value: [64, 91, 76, 88][index],
      unit: "%",
      remaining_percent: [64, 91, 76, 88][index],
      reset_at: name.endsWith("-5h") ? 1700008160 : 1700298800,
    }),
  ),
};
for (const p of providers) if (!sampleMetrics[p]) sampleMetrics[p] = [
  {tag:"quota.primary.remaining", label:"剩余额度", value:70, unit:"credits", remaining_percent:70},
  {tag:"quota.secondary.remaining", label:"其他额度", value:20, unit:"credits"},
];
export function templateSample(template: Template): MetricSummary[] {
  const examples = copy(sampleMetrics[template.provider!] ?? []);
  const sample = template.id === "builtin-codex-weekly"
    ? examples.filter((metric) => windowName(metric) !== "5h")
    : examples;
  for (const w of template.layout.widgets) {
    if (!w.metric_tag || w.metric_tag.startsWith("aqm:") || sample.some((m) => m.tag === w.metric_tag)) continue;
    const key = w.metric_tag;
    sample.push({
      tag: key, label: "示例额度", value: w.binding === "date_time" ? 1700298800 : 68,
      reset_at: 1700298800, remaining_percent: 68,
      unit: key.startsWith("balance.") ? key.split(".")[1] : w.binding === "date_time" ? "timestamp" : "%",
    });
  }
  return sample.slice(0, 32);
}
export const builtins: Template[] = providers.flatMap((provider) => [
  {
    id: `builtin-${provider}-narrow`,
    name:
      provider === "openai-usage" ? "OpenAI · 本月费用与用量" : isBalanceProvider(provider)
        ? `${provider} · 余额`
        : provider === "antigravity"
          ? "Antigravity · Gemini／Claude 分栏"
          : provider === "codex"
            ? "Codex · 额度纵排（自动隐藏缺失窗口）"
            : `${provider} · 双项额度`,
    provider,
    layout: provider === "codex" ? codexQuotaCard("side")
      : provider === "antigravity" ? antigravityCardVariant([], "columns")
      : recommendedCard(provider, sampleMetrics[provider]!),
  },
  {
    id: `builtin-${provider}-wide`,
    name: provider === "openai-usage" ? "OpenAI · 本月费用与用量（横卡）" : `${provider} · 横卡（并排标题）`,
    provider,
    layout: provider === "codex" ? codexQuotaCard("stack")
      : provider === "antigravity" ? antigravityStackCard([], false)
      : largeWide(provider, sampleMetrics[provider]!, false),
  },
  {
    id: `builtin-${provider}-wide-column`,
    name: `${provider} · 横卡（左侧分行）`,
    provider,
    layout: provider === "codex" ? codexQuotaCard("stack", "stack-column")
      : provider === "antigravity" ? antigravityStackCard([], true)
      : largeWide(provider, sampleMetrics[provider]!, true),
  },
  {
    id: `builtin-${provider}-detail`,
    name:
      isBalanceProvider(provider)
        ? `${provider} · 余额明细`
        : provider === "antigravity"
          ? "Antigravity · 窗口列表"
          : `${provider} · 额度详情`,
    provider,
    layout: largeNarrow(
      isBalanceProvider(provider)
        ? balanceLayout(sampleMetrics[provider]!, false, true)
        : provider === "openai-usage" || !supportsDevice(provider) || hasSubscriptionWindows(provider) ? multiWindowLayout(provider, sampleMetrics[provider]!, false, true)
        : windowsLayout(provider, sampleMetrics[provider]!, false, true),
    ),
  },
  ...(provider === "openai-usage" ? [
    { id: "builtin-openai-usage-balance", name: "OpenAI · 仅余额", provider, layout: openaiBalanceTemplate(false) },
    { id: "builtin-openai-usage-balance-usage", name: "OpenAI · 余额与用量（Completions）", provider, layout: openaiBalanceTemplate(true) },
  ] : provider === "codex"
    ? [
        {
          id: "builtin-codex-columns",
          name: "Codex · 额度并排",
          provider,
          layout: codexQuotaCard("side", "columns"),
        },
        {
          id: "builtin-codex-weekly",
          name: "Codex · 单周",
          provider,
          layout: codexQuotaCard("side", "weekly"),
        },
      ]
    : provider === "antigravity" ? [{
      id: "builtin-antigravity-rows",
      name: "Antigravity · Gemini／Claude 纵排",
      provider,
      layout: antigravityCardVariant([], "list"),
    }] : []),
]);
export function copy<T>(v: T): T {
  return structuredClone(v);
}
/** Builtin metric tags are examples, never account data. Custom tags remain stable. */
export function materializeTemplate(
  template: Template,
  metrics: MetricSummary[] | undefined,
  provider?: Provider,
  force = false,
): Layout {
  if (provider && template.provider && template.provider !== provider) {
    if (!force) throw new Error("模板与当前供应商不匹配");
    return copy(template.layout);
  }
  if (!metrics) return copy(template.layout);
  const builtin = builtins.find(
    (t) => t.id === template.id && t.provider === template.provider,
  );
  if (!builtin) return copy(template.layout);
  const source = builtin.provider!;
  if (source === "openai-usage" && (builtin.id.endsWith("-balance") || builtin.id.endsWith("-balance-usage"))) return copy(builtin.layout);
  if (source === "codex" && !builtin.id.endsWith("-detail")) return copy(builtin.layout);
  if (source === "antigravity" && (builtin.id.endsWith("-narrow") || builtin.id.endsWith("-rows"))) {
    return antigravityCardVariant(metrics, builtin.id.endsWith("-rows") ? "list" : "columns");
  }
  if (source === "antigravity" && isWideLayout(builtin.layout)) {
    return antigravityStackCard(metrics, builtin.id.endsWith("-wide-column"));
  }
  const wide = isWideLayout(builtin.layout);
  const detail = builtin.id.endsWith("-detail");
  if (wide) return largeWide(source, metrics, builtin.id.endsWith("-wide-column"));
  if (builtin.id === `builtin-${source}-narrow`) return recommendedCard(source, metrics);
  if (source === "openai-usage" || !supportsDevice(source) || hasSubscriptionWindows(source)) return largeNarrow(multiWindowLayout(source, mainMetrics(metrics, source), false, detail));
  return largeNarrow(isBalanceProvider(source) || balanceMetrics(metrics)
    ? balanceLayout(metrics, false, detail)
    : windowsLayout(source, metrics, false, detail));
}
