import { sizes, type Layout } from "../card-layout.ts";
import { codexLayout, recommendedLayout } from "./compact-layouts.ts";
import { shell, tallCardHeader, wideHeader, widget } from "./layout-widgets.ts";
import {
  antigravityFamilies, antigravityQuotas, bucket, isAntigravityArgonQuota, mainMetrics,
  shortLabel, usable, windowName, type MetricSummary,
} from "./metrics.ts";
import { deviceCardLayouts } from "../device-card-defaults-data.ts";
import type { Provider } from "./providers.ts";

export function largeNarrow(layout: Layout): Layout {
  const body = layout.widgets.filter((w) => !["provider", "plan", "identity", "divider"].includes(w.id));
  return {
    ...layout,
    width: sizes[0].width,
    height: sizes[0].height,
    widgets: [
      widget("provider", "text", 25, 10, 112, 24, 18, "provider_name"),
      widget("identity", "text", 10, 37, 166, 18, 12, "display_name"),
      widget("plan", "badge", 138, 11, 38, 23, 10, "plan_name"),
      ...(layout.widgets.some((w) => w.id === "divider") ? [widget("divider", "line", 10, 58, 166, 1, 10)] : []),
      ...body.map((w) => ({
        ...w,
        y: 62 + Math.round((Math.max(40, w.y) - 40) * 1.45),
      })),
    ],
  };
}

export function openaiBalanceTemplate(withUsage: boolean): Layout {
  const layout = shell(false);
  layout.widgets.push(
    widget("credit_label", "text", 10, 35, 158, 18, 12, "", "API 余额"),
    widget("credit_value", "value", 10, 53, 158, 24, 18, "value_unit", "", "balance.available"),
  );
  if (withUsage) {
    const rows = [
      ["本月输入", "completions.input"],
      ["本月输出", "completions.output"],
      ["本月请求", "completions.requests"],
    ];
    rows.forEach(([label, tag], index) => {
      const y = 82 + index * 18;
      layout.widgets.push(widget(`usage${index}label`, "text", 10, y, 62, 18, 12, "", label));
      layout.widgets.push(widget(`usage${index}value`, "value", 72, y, 96, 18, 12, "value_unit", "", tag));
    });
  }
  return largeNarrow(layout);
}

export function codexQuotaCard(mode: "side" | "stack", style: "rows" | "columns" | "weekly" | "stack-column" = "rows"): Layout {
  const wide = mode === "stack";
  const stackedHeader = style === "stack-column";
  const columns = wide || style === "columns";
  const onlyWeek = style === "weekly";
  const layout = wide ? wideHeader(stackedHeader) : tallCardHeader();
  if (!wide) {
    const provider = layout.widgets.find((item) => item.id === "provider")!;
    provider.width = 100;
    const plan = layout.widgets.find((item) => item.id === "plan")!;
    Object.assign(plan, { type: "badge", x: 121, y: 10, width: 55, height: 21, font: 10 });
  }

  const start = stackedHeader ? 154 : 10;
  const bodyWidth = wide ? 372 - start : 166;
  const twoColumns = columns && !onlyWeek;
  const cellWidth = twoColumns ? Math.floor((bodyWidth - 10) / 2) : bodyWidth;
  const rows = onlyWeek ? ["week"] : ["5h", "week"];
  const labelY = wide ? (stackedHeader ? 11 : 37) : (twoColumns ? 75 : 63);
  rows.forEach((window, index) => {
    const tag = `aqm:codex:${window}`;
    const x = start + (twoColumns ? index * (cellWidth + 10) : 0);
    const y = labelY + (!columns ? index * 57 : 0);
    const font = twoColumns ? 12 : 14;
    const label = window === "5h" ? "5 小时额度" : "每周额度";
    const compactRow = wide || !twoColumns;
    const valueWidth = wide ? 43 : 57;
    const labelWidth = compactRow ? cellWidth - valueWidth : cellWidth;
    const metricWidgets = [
      widget(`${window}_label`, "text", x, y + (wide ? 0 : 2), labelWidth, font === 14 ? 20 : 18, font, "", label, tag),
      widget(`${window}_value`, "value", compactRow ? x + labelWidth : x, compactRow ? y : y + 23,
        compactRow ? valueWidth : cellWidth, wide ? 18 : 24, wide ? 12 : 18, "value_unit", "", tag),
      widget(`${window}_bar`, "bar", x, y + (wide ? 18 : twoColumns ? 52 : 26), cellWidth, wide ? 4 : 6, 10, "remaining_percent", "", tag),
      widget(`${window}_reset`, "text", x, y + (wide ? 22 : twoColumns ? 62 : 35), cellWidth, 18, 12, "reset_in", "", tag),
    ];
    layout.widgets.push(...metricWidgets.map((w) => ({ ...w, hide_when_unavailable: true })));
  });
  if (twoColumns) {
    const divider = widget("window_divider", "line", start + cellWidth + 4, labelY + 1, 1, wide ? 32 : 76, 10, "", "", "aqm:codex:5h");
    layout.widgets.push({ ...divider, hide_when_unavailable: true });
  }

  const credits = "reset_credits.available_count";
  const creditY = wide ? (stackedHeader ? 62 : 82) : 183;
  layout.widgets.push(...[
    widget("credits_divider", "line", start, creditY - 4, bodyWidth, 1, 10),
    widget("credits_label", "text", start, creditY, 48, 18, 12, "", "重置卡："),
    widget("credits", "value", start + 48, creditY, 35, 18, 12, "value_unit", "", credits),
    {
      ...widget("credits_expiry", "text", start + 83, creditY, bodyWidth - 83, 18, 12, "date_time", "", "reset_credits.next_expires_at"),
      utc_offset_minutes: -new Date().getTimezoneOffset(),
    },
  ].map((item) => ({ ...item, visible_when_positive: credits })));
  return layout;
}

export function largeWide(provider: Provider, metrics: MetricSummary[], column: boolean): Layout {
  if (provider === "openai-usage" && !column) return structuredClone(deviceCardLayouts.openai_usage.stack);
  const layout = wideHeader(column);
  const left = column ? 154 : 10;
  const top = column ? 9 : 40;
  const bodyWidth = 372 - left;
  const shown = mainMetrics(metrics, provider);
  const credits = metrics.find((m) => provider === "codex" && m.tag === "reset_credits.available_count" && usable(m));
  const displayBalance = shown.length === 1 && /^balance\./.test(shown[0].tag);
  const families = provider === "antigravity" ? antigravityFamilies.flatMap((family) => {
    const items = shown.filter((m) => bucket(m)?.family === family);
    return items.length ? [{ label: family === "claude" ? "3P" : "Gemini", items }] : [];
  }) : [];
  const argon = shown.find(isAntigravityArgonQuota);
  if (argon && families.length) families.push({ label: "Argon", items: [argon] });
  if (!shown.length) {
    layout.widgets.push(widget("waiting", "text", left, top + 12, bodyWidth, 18, 12, "", "等待查询"));
    return layout;
  }
  const dense = families.length > 0 || shown.length > 2;
  const groups = families.length ? families : dense
    ? [{ label: "", items: shown.slice(0, 2) }, { label: "", items: shown.slice(2, 4) }]
    : shown.map((m) => ({ label: "", items: [m] }));
  const step = Math.floor((bodyWidth + 12) / groups.length);
  for (const [i, group] of groups.entries()) {
    const x = left + i * step, width = step - 12;
    if (i) layout.widgets.push(widget(`section${i}`, "line", x - 6, top, 1, 50, 10));
    if (group.label) layout.widgets.push(widget(`pool${i}`, "text", x, top, width, 18, 12, "", group.label));
    for (const [row, m] of group.items.entries()) {
      const id = `w${i}_${row}`;
      const y = top + (group.label ? 18 : 0) + row * 18;
      const caption = displayBalance ? "可用余额" : shortLabel(provider, m);
      if (dense) {
        const labelWidth = group.label ? Math.min(30, width - 44) : width - 52;
        const window = bucket(m)?.window;
        const text = window === "5h" ? "5时" : window === "week" ? (labelWidth < 24 ? "周" : "本周") : group.label === "Argon" ? "" : caption;
        if (text || !group.label)
          layout.widgets.push(widget(id + "label", "text", x, y, labelWidth, 18, 12, text ? "" : "metric_label", text ?? "", m.tag));
        layout.widgets.push(widget(id + "value", "value", x + width - 44, y, 44, 18, 12, "value_unit", "", m.tag));
        if (group.label && Number.isFinite(m.remaining_percent) && width >= 89)
          layout.widgets.push(widget(id + "bar", "bar", x + labelWidth + 2, y + 6, width - labelWidth - 49, 4, 10, "remaining_percent", "", m.tag));
        continue;
      }
      const valueWidth = displayBalance ? Math.min(136, width - 58) : column ? 52 : 70;
      layout.widgets.push(
        widget(id + "label", "text", x, y + 4, width - valueWidth, 18, 12, caption ? "" : "metric_label", caption ?? "", m.tag),
        widget(id + "value", "value", x + width - valueWidth, y, valueWidth, 30, column && !displayBalance ? 18 : 24, "value_unit", "", m.tag),
      );
      if (Number.isFinite(m.remaining_percent))
        layout.widgets.push(widget(id + "bar", "bar", x, y + 30, width, 5, 10, "remaining_percent", "", m.tag));
      if (m.reset_at !== undefined && m.reset_at !== "")
        layout.widgets.push(widget(id + "reset", "text", x, y + 36, !column && credits ? Math.min(width, 304 - x) : width, 18, 12, "reset_in", "", m.tag));
    }
  }
  if (credits) {
    const x = column ? 154 : 314, y = column ? 71 : 80;
    const badge = widget("credits", "value", x + 42, y, 16, 18, 12, "value_unit", "", credits.tag);
    layout.widgets.push(
      { ...widget("credits_label", "text", x, y, 42, 18, 12, "", "重置卡"), visible_when_positive: credits.tag },
      { ...badge, visible_when_positive: credits.tag },
    );
    if (column) layout.widgets.push({
      ...widget("credits_expiry", "text", x + 75, y, 142, 18, 12, "date_time", "", "reset_credits.next_expires_at"),
      visible_when_positive: credits.tag, utc_offset_minutes: -new Date().getTimezoneOffset(),
    });
  }
  return layout;
}

export function recommendedCard(provider: Provider, metrics: MetricSummary[], wide = false): Layout {
  if (wide) return largeWide(provider, metrics, false);
  if (provider === "openai-usage") return structuredClone(deviceCardLayouts.openai_usage.side);
  if (provider === "codex") {
    const windows = mainMetrics(metrics, provider);
    if (windows.length > 0 && windows.length <= 2) {
      const layout = tallCardHeader();
      const credits = codexLayout(metrics, false, false).widgets.filter(w => w.id.startsWith("credits"));
      windows.forEach((metric, row) => {
        const y = 66 + row * (credits.length ? 69 : 72);
        const label = windowName(metric) === "5h" ? "5 小时额度"
          : windowName(metric) === "week" ? "每周额度"
          : shortLabel(provider, metric) ?? metric.label ?? metric.tag;
        layout.widgets.push(
          widget(`m${row}label`, "text", 10, y + 6, 104, 20, 14, "", label, metric.tag),
          widget(`m${row}value`, "value", 119, y, 56, 30, 24, "value_unit", "", metric.tag),
          widget(`m${row}bar`, "bar", 10, y + 30, 165, 6, 10, "remaining_percent", "", metric.tag),
        );
        if (metric.reset_at)
          layout.widgets.push(widget(`m${row}reset`, "text", 10, y + 39, 165, 18, 12, "reset_in", "", metric.tag));
        if (row === 0 && windows.length === 2)
          layout.widgets.push(widget("window_divider", "line", 10, y + 62, 165, 1, 10));
      });
      const creditsY = windows.length === 2 ? 193 : 127;
      layout.widgets.push(...credits.map(w => ({ ...w, y: creditsY })));
      return layout;
    }
  }
  if (provider === "antigravity") {
    const buckets = antigravityQuotas(metrics);
    const shown = mainMetrics(metrics, provider);
    const argon = shown.find(isAntigravityArgonQuota);
    if (buckets.length && shown.every(m => bucket(m) || isAntigravityArgonQuota(m))) {
      const layout = tallCardHeader(!argon);
      if (argon) {
        layout.widgets.push(
          widget("argon_label", "text", 10, 62, 63, 18, 12, "", "Argon", argon.tag),
          widget("argon_value", "value", 78, 62, 44, 18, 12, "value_unit", "", argon.tag),
          widget("argon_bar", "bar", 126, 69, 48, 5, 10, "remaining_percent", "", argon.tag),
        );
      }
      const families = antigravityFamilies.filter(family => buckets.some(m => bucket(m)?.family === family));
      families.forEach((family, row) => {
        const y = argon ? 82 + row * 63 : 66 + row * 72;
        const familyMetrics = buckets.filter(m => bucket(m)?.family === family);
        const name = family === "gemini" ? "Gemini" : bucket(familyMetrics[0])?.base === "3p" ? "3P" : "Claude";
        layout.widgets.push(widget(`pool${row}`, "text", 10, y, 165, 20, 14, "", name));
        familyMetrics.forEach((metric) => {
          const week = bucket(metric)?.window === "week";
          const x = week ? 100 : 10;
          const id = `q${row}${week ? 1 : 0}`;
          layout.widgets.push(
            widget(id + "label", "text", x, y + 20, argon ? 28 : 74, 18, 12, "", week ? "每周" : argon ? "5时" : "5 小时", metric.tag),
            widget(id + "value", "value", x + (argon ? 30 : 25), y + (argon ? 20 : 38),
              argon ? 44 : 49, argon ? 18 : 24, argon ? 12 : 18, "value_unit", "", metric.tag),
            widget(id + "bar", "bar", x, y + (argon ? 39 : 62), 74, argon ? 4 : 6, 10, "remaining_percent", "", metric.tag),
          );
          if (argon && metric.reset_at)
            layout.widgets.push(widget(id + "reset", "text", x, y + 44, 74, 18, 12, "reset_in", "", metric.tag));
        });
        if (!argon && row === 0 && families.length === 2)
          layout.widgets.push(widget("pool_divider", "line", 10, y + 70, 165, 1, 10));
      });
      return layout;
    }
  }
  return largeNarrow(recommendedLayout(provider, metrics));
}
