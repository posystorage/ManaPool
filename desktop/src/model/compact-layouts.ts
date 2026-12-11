import type { Layout } from "../card-layout.ts";
import { antigravityArgonLayout, antigravityQuotaLayout } from "./antigravity-layouts.ts";
import { shell, widget } from "./layout-widgets.ts";
import {
  antigravityFamilies, antigravityQuotas, balanceMetrics, isAntigravityArgonQuota, mainMetrics,
  ordered, preferredMetric, shortLabel, usable, windowName, type AntigravityFamily, type MetricSummary,
} from "./metrics.ts";
import { hasSubscriptionWindows, isBalanceProvider, extendedProvider, type Provider } from "./providers.ts";

export function windowsLayout(
  provider: Provider,
  metrics: MetricSummary[],
  wide: boolean,
  detail: boolean,
): Layout {
  if (provider === "antigravity") {
    const argon = ordered(metrics).find(isAntigravityArgonQuota);
    if (argon) return antigravityArgonLayout(metrics, argon, wide);
  }
  const shown = mainMetrics(metrics, provider);
  if (shown.length > 2 && provider === "codex" || provider === "antigravity" && shown.some(m => windowName(m) && !["5h", "week"].includes(windowName(m)!)))
    return multiWindowLayout(provider, shown, wide);
  return provider === "codex"
    ? codexLayout(metrics, wide, detail)
    : legacyWindowsLayout(provider, metrics, wide, detail);
}
/** Explicit periods only; compact rows also accommodate monthly and additional pools. */
export function multiWindowLayout(provider: Provider, metrics: MetricSummary[], wide: boolean, detail = false): Layout {
  const layout = shell(wide);
  if (!wide) layout.widgets = layout.widgets.filter(w => w.type !== "line");
  metrics.slice(0, 4).forEach((m, i) => {
    const x = wide ? 182 + (i % 2) * 88 : 10;
    const y = wide ? Math.floor(i / 2) * 33 : (detail ? 42 + i * 26 : 40 + i * 24);
    const width = wide ? 80 : 158;
    if (provider === "openai-usage" && m.tag === "cost.none") {
      layout.widgets.push(widget(`multi${i}value`, "value", x, y, width, 18, 12, "value_unit", "", m.tag));
      return;
    }
    layout.widgets.push(
      widget(`multi${i}label`, "text", x, y, wide ? 44 : 100, 18, 12, "", provider === "codex" ? shortLabel(provider,m) ?? m.label ?? "" : m.label ?? m.window ?? "", m.tag),
      widget(`multi${i}value`, "value", x + (wide ? 44 : 100), y, wide ? 36 : 58, 18, 12, "value_unit", "", m.tag),
    );
    if (Number.isFinite(m.remaining_percent)) layout.widgets.push(widget(`multi${i}bar`, "bar", x, y+19, width, 3, 10, "remaining_percent", "", m.tag));
  });
  return layout;
}

export function codexLayout(
  metrics: MetricSummary[],
  wide: boolean,
  detail: boolean,
): Layout {
  const layout = shell(wide),
    shown = mainMetrics(metrics, "codex");
  if (!shown.length && !metrics.length) {
    layout.widgets.push(
      widget(
        "waiting",
        "text",
        wide ? 184 : 10,
        wide ? 26 : 77,
        wide ? 172 : 158,
        18,
        12,
        "",
        "等待查询",
      ),
    );
  }
  const stacked = detail && !wide && shown.length === 2;
  shown.forEach((m, i) => {
    const x = wide ? 182 + i * 88 : stacked ? 10 : 10 + i * 84;
    const width = wide
      ? shown.length === 1
        ? 174
        : 80
      : stacked || shown.length === 1
        ? 158
        : 74;
    const y = wide ? 1 : stacked ? 42 + i * 36 : 46;
    const inline = detail && !wide;
    layout.widgets.push(
      widget(
        `m${i}label`,
        "text",
        x,
        y,
        inline ? 94 : width,
        18,
        12,
        "",
        shortLabel("codex", m)!,
        m.tag,
      ),
      widget(
        `m${i}value`,
        "value",
        inline ? 108 : x,
        inline ? y : wide ? 20 : 65,
        inline ? 60 : width,
        stacked ? 18 : 24,
        stacked ? 12 : 18,
        "value_unit",
        "",
        m.tag,
      ),
    );
    if (!wide && !detail && Number.isFinite(m.remaining_percent))
      layout.widgets.push(
        widget(
          `m${i}bar`,
          "bar",
          x,
          92,
          width,
          3,
          10,
          "remaining_percent",
          "",
          m.tag,
        ),
      );
    if (m.reset_at !== undefined && m.reset_at !== "")
      layout.widgets.push(
        widget(
          `m${i}reset`,
          "text",
          x,
          stacked ? y + 18 : inline ? 76 : wide ? 46 : 98,
          width,
          18,
          12,
          "reset_in",
          "",
          m.tag,
        ),
      );
  });
  if (metrics.some((m) => m.tag === "reset_credits.available_count")) {
    const guard = "reset_credits.available_count",
      y = wide ? 48 : 120;
    layout.widgets.push(
      {
        ...widget("credits_label", "text", 10, y, 48, 18, 12, "", "重置卡："),
        visible_when_positive: guard,
      },
      {
        ...widget(
          "credits",
          "value",
          58,
          y,
          30,
          18,
          12,
          "value_unit",
          "",
          guard,
        ),
        visible_when_positive: guard,
      },
      {
        ...widget(
          "credits_expiry",
          "text",
          90,
          y,
          78,
          18,
          12,
          "date_time",
          "",
          "reset_credits.next_expires_at",
        ),
        visible_when_positive: guard,
        utc_offset_minutes: -new Date().getTimezoneOffset(),
      },
    );
  }
  return layout;
}

export function legacyWindowsLayout(
  provider: Provider,
  metrics: MetricSummary[],
  wide: boolean,
  detail: boolean,
  familyOrder: readonly AntigravityFamily[] = antigravityFamilies,
): Layout {
  if (provider === "antigravity" && antigravityQuotas(metrics).length)
    return antigravityQuotaLayout(metrics, wide, detail, familyOrder);
  const layout = shell(wide);
  const shown = mainMetrics(metrics, provider, familyOrder);
  if (!shown.length) {
    if (metrics.length) return layout;
    layout.widgets.push(
      widget(
        "waiting",
        "text",
        wide ? 184 : 10,
        wide ? 26 : 77,
        wide ? 172 : 158,
        18,
        12,
        "",
        "等待查询",
      ),
    );
    return layout;
  }
  if (
    provider === "antigravity" &&
    shown.every((m) => m.tag.startsWith("model."))
  ) {
    shown.forEach((m, i) => {
      // Drop repeated family branding and punctuation, preserving every model/version/mode word.
      const label = (m.label?.trim() || m.tag.slice(6))
        .replace(/^claude[\s._-]+/i, "")
        .replace(/[()]/g, " ")
        .replace(/\s+/g, " ")
        .trim();
      const y = wide ? i * 33 : 42 + i * 48;
      layout.widgets.push(
        widget(
          `m${i}label`,
          "text",
          wide ? 182 : 10,
          wide ? y + 3 : y,
          wide ? 116 : 158,
          18,
          12,
          "",
          label,
          m.tag,
        ),
        widget(
          `m${i}value`,
          "value",
          wide ? 304 : 112,
          wide ? y : y + 20,
          wide ? 52 : 56,
          24,
          18,
          "value_unit",
          "",
          m.tag,
        ),
      );
      if (Number.isFinite(m.remaining_percent))
        layout.widgets.push(
          widget(
            `m${i}bar`,
            "bar",
            wide ? 182 : 10,
            wide ? y + 25 : y + 45,
            wide ? 174 : 158,
            3,
            10,
            "remaining_percent",
            "",
            m.tag,
          ),
        );
      if (!wide && m.reset_at !== undefined && m.reset_at !== "")
        layout.widgets.push(
          widget(
            `m${i}reset`,
            "text",
            10,
            y + 24,
            98,
            18,
            12,
            "reset_in",
            "",
            m.tag,
          ),
        );
    });
    return layout;
  }
  const credits =
    provider === "codex"
      ? metrics.find(
          (m) => m.tag === "reset_credits.available_count" && usable(m),
        )
      : undefined;
  shown.forEach((m, i) => {
    const label = shortLabel(provider, m);
    const stacked = detail && !wide;
    const x = wide ? 182 + i * 88 : stacked ? 10 : 10 + i * 84;
    const width = wide ? 80 : stacked ? 158 : shown.length === 1 ? 158 : 74;
    const y = wide ? 3 : stacked ? 49 + i * 44 : 48;
    layout.widgets.push(
      widget(
        `m${i}label`,
        "text",
        x,
        y,
        stacked ? 94 : width,
        18,
        12,
        label ? "" : "metric_label",
        label ?? "",
        m.tag,
      ),
    );
    layout.widgets.push(
      widget(
        `m${i}value`,
        "value",
        stacked ? 108 : x,
        stacked ? y : wide ? 23 : 67,
        stacked ? 60 : width,
        24,
        18,
        "value_unit",
        "",
        m.tag,
      ),
    );
    if (
      !wide &&
      !stacked &&
      typeof m.remaining_percent === "number" &&
      Number.isFinite(m.remaining_percent)
    )
      layout.widgets.push(
        widget(
          `m${i}bar`,
          "bar",
          x,
          98,
          width,
          3,
          10,
          "remaining_percent",
          "",
          m.tag,
        ),
      );
    if (m.reset_at !== undefined && m.reset_at !== "")
      layout.widgets.push(
        widget(
          `m${i}reset`,
          "text",
          x,
          stacked ? y + 26 : wide ? 48 : 102,
          width,
          18,
          12,
          "reset_in",
          "",
          m.tag,
        ),
      );
  });
  if (credits && (wide || !detail))
    layout.widgets.push(
      widget(
        "credits_label",
        "text",
        10,
        wide ? 48 : 120,
        wide ? 96 : 112,
        18,
        12,
        "",
        "重置卡",
      ),
      widget(
        "credits",
        "value",
        wide ? 110 : 122,
        wide ? 48 : 120,
        wide ? 52 : 46,
        18,
        12,
        "value_unit",
        "",
        credits.tag,
      ),
    );
  return layout;
}
export function balanceLayout(
  metrics: MetricSummary[],
  wide: boolean,
  detail: boolean,
): Layout {
  const layout = shell(wide);
  const main = preferredMetric(metrics, "deepseek");
  if (!main) {
    layout.widgets.push(
      widget(
        "waiting",
        "text",
        wide ? 184 : 10,
        wide ? 26 : 77,
        wide ? 172 : 158,
        18,
        12,
        "",
        metrics.length ? "暂无有效余额" : "等待查询",
      ),
    );
    return layout;
  }
  const currency = main.tag.split(".")[1];
  layout.widgets.push(
    widget(
      "balance_label",
      "text",
      wide ? 184 : 10,
      wide ? 3 : 48,
      wide ? 172 : 158,
      18,
      12,
      "",
      "可用余额",
    ),
    widget(
      "balance",
      "value",
      wide ? 184 : 10,
      wide ? 24 : 68,
      wide ? 172 : 158,
      30,
      24,
      "value_unit",
      "",
      main.tag,
    ),
  );
  if (detail) {
    for (const [i, field] of (metrics.some(m => m.tag === `balance.${currency}.limit`) ? ["limit", "used"] : ["granted_balance", "topped_up_balance"]).entries()) {
      const m = metrics.find(
        (m) => m.tag === `balance.${currency}.${field}` && usable(m),
      );
      if (!m) continue;
      layout.widgets.push(
        widget(
          `balance${i}label`,
          "text",
          10,
          102 + i * 18,
          65,
          18,
          12,
          "",
          field === "limit" ? "总额度" : field === "used" ? "已用" : m.label || (i ? "充值" : "赠送"),
        ),
        widget(
          `balance${i}value`,
          "value",
          78,
          102 + i * 18,
          90,
          18,
          12,
          "value_unit",
          "",
          m.tag,
        ),
      );
    }
  }
  return layout;
}
export function recommendedLayout(
  provider: Provider,
  metrics: MetricSummary[],
  wide = false,
): Layout {
  if (provider === "openai-usage" || extendedProvider(provider) || hasSubscriptionWindows(provider)) return multiWindowLayout(provider, mainMetrics(metrics, provider), wide);
  return isBalanceProvider(provider) || balanceMetrics(metrics)
    ? balanceLayout(metrics, wide, false)
    : windowsLayout(provider, metrics, wide, false);
}
