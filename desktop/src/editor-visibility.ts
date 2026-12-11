import type { Metric } from "./accounts.ts";
import type { Widget } from "./card-layout.ts";
import { planTag, timestampSeconds } from "./overview.ts";
import defaults from "../../shared/render/device-card-defaults.json" with { type: "json" };

type Hint = { reason: string; label: string };
type Alias = { preferred: string[]; period?: number; prefix?: string; suffix?: string };

function percentage(value: unknown): boolean {
  return typeof value === "number" && value >= 0 && value <= 100;
}

// card_layout.c parses availability separately from the text that can be displayed.
function available(m: Metric | undefined): m is Metric {
  return !!m && m.status !== "unavailable" && m.status !== "error" &&
    (typeof m.value === "string" || Number.isFinite(m.value) || percentage(m.remaining_percent));
}

function devicePeriod(m: Metric): number | undefined {
  const seconds = m.period_seconds;
  if (seconds && Number.isInteger(seconds) && seconds > 0 && seconds <= 0xffffffff) return seconds;
  if (m.window === "5h" || m.window === "5H") return 18000;
  if (m.window === "week" || m.window === "weekly") return 604800;
}

/** Match card_layout_metric, including its preference order and bytewise group selection. */
export function resolveEditorMetric(tag: string | undefined, metrics: Metric[]): Metric | undefined {
  if (!tag) return;
  const exact = metrics.find(m => m.tag === tag);
  if (exact) return exact;
  const ordinal = /^aqm:metric:([1-6])$/.exec(tag);
  if (ordinal) return metrics[Number(ordinal[1]) - 1];
  const aliases = defaults.aliases;
  if (!Object.hasOwn(aliases, tag)) return;
  const alias: Alias = aliases[tag as keyof typeof aliases];
  for (const preferred of alias.preferred) {
    const metric = metrics.find(m => m.tag === preferred);
    if (metric && (!alias.period || (available(metric) && devicePeriod(metric) === alias.period))) {
      return metric;
    }
  }
  const { prefix, suffix } = alias;
  if (prefix === undefined || suffix === undefined) return;
  let first: Metric | undefined;
  for (const metric of metrics) {
    const key = metric.tag;
    if (!key.startsWith(prefix) || !key.endsWith(suffix)) continue;
    const middle = key.slice(prefix.length, key.length - suffix.length);
    if (middle && !middle.includes(".") && (!first || key < first.tag)) first = metric;
  }
  return first;
}

function text(value: unknown): string {
  return typeof value === "string" || Number.isFinite(value) ? String(value) : "";
}

function amount(value: unknown): boolean {
  const raw = text(value);
  return !!raw.trim() && raw !== "--";
}

// Unlike the desktop overview, device date widgets do not convert milliseconds.
function deviceTimestamp(value: unknown): boolean {
  const raw = text(value);
  if (/^\s*\+?\d+$/.test(raw)) return Number(raw) <= 253402300799;
  return /^\d{4}-\d\d-\d\dT(?:[01]\d|2[0-3]):[0-5]\d:[0-5]\d(?:\.\d+)?(?:Z|[+-]\d\d:\d\d)$/.test(raw)
    && timestampSeconds(raw) !== undefined;
}

function positive(value: unknown): boolean {
  if (typeof value === "number") return Number.isFinite(value) && value > 0;
  return typeof value === "string" && /^\s*[+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[Ee][+-]?\d+)?$/.test(value)
    && Number.isFinite(Number(value)) && Number(value) > 0;
}

/** Explain empty or conditionally hidden v3 widgets without altering the pixel preview. */
export function widgetHint(w: Widget, data: Record<string, unknown>): Hint | undefined {
  if (w.visible === false) return;
  const metrics: Metric[] = Array.isArray(data.metrics) ? data.metrics : [];
  const metric = resolveEditorMetric(w.metric_tag, metrics);
  const valid = data.valid !== false;
  const readable = valid && available(metric);
  if (w.hide_when_unavailable && !readable) {
    return { label: "指标不可用", reason: `指标 ${w.metric_tag} 暂不可用，设备会隐藏此控件。` };
  }
  if (w.visible_when_positive) {
    // The guard is an exact metric tag, independent of the widget's own binding.
    const guard = metrics.find(m => m.tag === w.visible_when_positive);
    if (!valid || !available(guard) || !positive(guard.value)) {
      return { label: "条件隐藏", reason: `仅当指标 ${w.visible_when_positive} 的数值大于 0 时显示。` };
    }
  }
  if (w.type === "line") return;

  const account = data.account && typeof data.account === "object"
    ? data.account as Record<string, unknown> : data;
  const reading = w.metric_tag ? (readable ? metric : undefined) : (valid ? data : undefined);
  const hasPercent = percentage(reading?.remaining_percent);
  const missing = (label: string): Hint => ({
    label,
    reason: w.metric_tag
      ? `指标 ${w.metric_tag} 当前没有可显示的${label}。`
      : `当前预览没有可显示的${label}。`,
  });
  if (w.type === "bar") return hasPercent ? undefined : missing("剩余比例");
  switch (w.binding) {
    case "":
      return w.text.trim() && !(w.type === "badge" && w.text === "--") ? undefined : missing("静态文字");
    case "plan_name": {
      const subscription = data.subscription as { plan?: unknown } | undefined;
      const plan = text(subscription?.plan);
      if (!amount(plan)) return missing("套餐");
      if (!planTag(text(account.provider), plan)) {
        return { label: "套餐", reason: "设备无法识别当前套餐名称，预览中不显示套餐标记。" };
      }
      return;
    }
    case "name": return amount(data.name) ? undefined : missing("名称");
    case "provider_name": return amount(account.provider) ? undefined : missing("平台");
    case "account_name": return amount(account.account_name) ? undefined : missing("账号名称");
    case "remark": return amount(account.remark) ? undefined : missing("备注");
    case "display_name": {
      const display = text(account.remark).trim() ? account.remark : account.account_name;
      return amount(display) ? undefined : missing("显示名");
    }
    case "metric_label": return amount(metric?.label) ? undefined : missing("指标名称");
    case "value": return amount(reading?.value) ? undefined : missing("数值");
    case "value_unit": return amount(reading?.value) || hasPercent ? undefined : missing("数值与单位");
    case "unit": return amount(reading?.unit) ? undefined : missing("单位");
    case "remaining_percent": return hasPercent ? undefined : missing("剩余比例");
    case "reset_at": return amount(metric?.reset_at) ? undefined : missing("重置时间");
    case "reset_in":
      if (!deviceTimestamp(metric?.reset_at)) return missing("重置倒计时");
      if (typeof data.now !== "number" || !Number.isFinite(data.now) || data.now < 1 || data.now > 253402300799) {
        return { label: "重置倒计时", reason: "缺少有效的当前时间，无法计算倒计时。" };
      }
      return;
    case "date_time": return deviceTimestamp(reading?.value) ? undefined : missing("日期时间");
    case "status":
      if (!w.metric_tag && !valid) return; // The renderer supplies a waiting message.
      return amount(w.metric_tag ? metric?.status : data.status) ? undefined : missing("状态");
    case "updated": return; // The renderer supplies 尚未同步 when the timestamp is absent.
  }
}
