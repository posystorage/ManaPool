import type { Layout, Widget } from "../card-layout.ts";
import {
  antigravityFamilies, antigravityQuotas, bucket, isAntigravityArgonQuota, ordered, windowName,
  type AntigravityFamily, type MetricSummary,
} from "./metrics.ts";
import { shell, tallCardHeader, wideHeader, widget } from "./layout-widgets.ts";

function antigravityCardPools(metrics: MetricSummary[]) {
  const selected = antigravityQuotas(metrics);
  return antigravityFamilies.map((family) => {
    const available = selected.filter((metric) => bucket(metric)?.family === family);
    // Keep both windows in the same verified 3p / Claude pool when a summary is present.
    const prefix = available[0]?.pool?.replace(/(5h|weekly)$/i, "").replace(/:/g, "_3a");
    const windows = (["week", "5h"] as const).map((window) => ({
      label: window === "week" ? "本周" : "5时",
      tag: available.find((metric) => bucket(metric)?.window === window)?.tag ?? (prefix
        ? `quota.${prefix}${window === "week" ? "weekly" : "5h"}`
        : `aqm:antigravity:${family}-${window}`),
    }));
    return { name: family === "gemini" ? "Gemini" : "Claude", windows };
  });
}

function antigravityCardArgonTag(metrics: MetricSummary[]): string | undefined {
  const canonical = "quota.gemini-argon-wtu-weekly";
  const argon = ordered(metrics).find(isAntigravityArgonQuota);
  const known = metrics.find((metric) => metric.tag === canonical);
  return argon?.tag ?? (!known || known.pool === "gemini-argon-wtu-weekly" && windowName(known) === "week" ? canonical : undefined);
}

function antigravityQuotaWidget(item: Widget): Widget {
  return { ...item, hide_when_unavailable: true };
}

export function antigravityCardVariant(metrics: MetricSummary[], variant: "columns" | "list"): Layout {
  const layout = tallCardHeader(false);
  const provider = layout.widgets.find((item) => item.id === "provider")!;
  provider.width = 104;
  const plan = layout.widgets.find((item) => item.id === "plan")!;
  Object.assign(plan, { type: "badge", x: 126, width: 50, font: 10 });

  const columns = variant === "columns";
  const argonTag = antigravityCardArgonTag(metrics);
  if (argonTag) {
    layout.widgets.push(
      antigravityQuotaWidget(widget("argon_label", "text", 10, 53, 62, 18, 12, "", "Argon", argonTag)),
      antigravityQuotaWidget(widget("argon_value", "value", 75, 53, 48, 18, 12, "value_unit", "", argonTag)),
    );
    if (columns)
      layout.widgets.push(antigravityQuotaWidget(widget("argon_bar", "bar", 127, 61, 49, 5, 10, "remaining_percent", "", argonTag)));
  }

  for (const [column, pool] of antigravityCardPools(metrics).entries()) {
    const x = columns ? 10 + column * 89 : 10;
    const width = columns ? 77 : 166;
    const top = columns ? 80 : 71 + column * 71;
    layout.widgets.push(widget(`pool${column}`, "text", x, top, width, 20, 14, "", pool.name));

    for (const [row, { label, tag }] of pool.windows.entries()) {
      const id = `q${column}${row}`;
      const y = columns ? 105 + row * 48 : top + 20 + row * 23;
      layout.widgets.push(
        antigravityQuotaWidget(widget(`${id}label`, "text", x, y, 28, 18, 12, "", label, tag)),
        antigravityQuotaWidget(widget(`${id}value`, "value", x + 30, y, columns ? 47 : 48, 18, 12, "value_unit", "", tag)),
        antigravityQuotaWidget(widget(`${id}bar`, "bar", x, y + (columns ? 19 : 18), width, columns ? 5 : 4, 10, "remaining_percent", "", tag)),
        antigravityQuotaWidget(widget(`${id}reset`, "text", columns ? x : x + 84, columns ? y + 26 : y, columns ? width : 82, 18, 12, "reset_in", "", tag)),
      );
    }
  }
  if (!columns)
    layout.widgets.push(widget("pool_divider", "line", 10, 138, 166, 1, 10));
  return layout;
}

export function antigravityStackCard(metrics: MetricSummary[], columnHeader: boolean): Layout {
  const layout = wideHeader(columnHeader);
  const left = columnHeader ? 154 : 10;
  const width = columnHeader ? 106 : 174;
  const headingY = columnHeader ? 4 : 35;
  for (const [column, pool] of antigravityCardPools(metrics).entries()) {
    const x = left + column * (columnHeader ? 112 : 188);
    layout.widgets.push(widget(`pool${column}`, "text", x, headingY, 68, 20, 14, "", pool.name));
    for (const [row, { label, tag }] of pool.windows.entries()) {
      const id = `q${column}${row}`;
      const y = columnHeader ? 25 + row * 36 : 55 + row * 22;
      layout.widgets.push(
        antigravityQuotaWidget(widget(`${id}label`, "text", x, y, 28, 18, 12, "", label, tag)),
        antigravityQuotaWidget(widget(`${id}value`, "value", x + 30, y, 48, 18, 12, "value_unit", "", tag)),
        antigravityQuotaWidget(widget(`${id}bar`, "bar", x, y + (columnHeader ? 23 : 18), columnHeader ? 42 : width, 4, 10, "remaining_percent", "", tag)),
        antigravityQuotaWidget(widget(`${id}reset`, "text", x + (columnHeader ? 48 : 85), y + (columnHeader ? 18 : 0), columnHeader ? 58 : 89, 18, 12, "reset_in", "", tag)),
      );
    }
  }
  const argonTag = antigravityCardArgonTag(metrics);
  if (argonTag) {
    const x = columnHeader ? 10 : 272;
    const y = columnHeader ? 82 : headingY;
    layout.widgets.push(
      antigravityQuotaWidget(widget("argon_label", "text", x, y, 48, 18, 12, "", "Argon", argonTag)),
      antigravityQuotaWidget(widget("argon_value", "value", x + 51, y, 49, 18, 12, "value_unit", "", argonTag)),
    );
  }
  return layout;
}

export function antigravityQuotaLayout(
  metrics: MetricSummary[],
  wide: boolean,
  detail: boolean,
  familyOrder: readonly AntigravityFamily[],
): Layout {
  const layout = shell(wide);
  const shown = antigravityQuotas(metrics, familyOrder);
  if (!wide) layout.widgets = layout.widgets.filter((w) => w.type !== "line");
  if (detail && !wide) {
    shown.forEach((m, i) => {
      const info = bucket(m)!;
      const y = 40 + i * 24;
      layout.widgets.push(
        widget(
          `q${i}label`,
          "text",
          10,
          y,
          104,
          18,
          12,
          "",
          `${info.family === "claude" ? "Claude" : "Gemini"} ${info.window === "5h" ? "5时" : "本周"}`,
          m.tag,
        ),
        widget(
          `q${i}value`,
          "value",
          118,
          y,
          50,
          18,
          12,
          "value_unit",
          "",
          m.tag,
        ),
      );
      if (Number.isFinite(m.remaining_percent))
        layout.widgets.push(
          widget(
            `q${i}bar`,
            "bar",
            10,
            y + 19,
            158,
            3,
            10,
            "remaining_percent",
            "",
            m.tag,
          ),
        );
    });
    return layout;
  }
  const families = familyOrder.filter((family) =>
    shown.some((m) => bucket(m)?.family === family),
  );
  families.forEach((family, col) => {
    const x = wide ? 182 + col * 88 : 10 + col * 84;
    const width = wide ? 80 : families.length === 1 ? 158 : 74;
    layout.widgets.push(
      widget(
        `pool${col}`,
        "text",
        x,
        wide ? 0 : 36,
        width,
        18,
        12,
        "",
        family === "claude" ? "Claude" : "Gemini",
      ),
    );
    shown
      .filter((m) => bucket(m)?.family === family)
      .forEach((m, row) => {
        const info = bucket(m)!;
        const y = wide ? 21 + row * 22 : 54 + row * 40;
        const id = `q${col}${info.window === "5h" ? 0 : 1}`;
        layout.widgets.push(
          widget(
            id + "label",
            "text",
            x,
            y,
            28,
            18,
            12,
            "",
            info.window === "week" ? "本周" : "5时",
            m.tag,
          ),
          widget(
            id + "value",
            "value",
            x + 30,
            y,
            width - 30,
            18,
            12,
            "value_unit",
            "",
            m.tag,
          ),
        );
        if (Number.isFinite(m.remaining_percent))
          layout.widgets.push(
            widget(
              id + "bar",
              "bar",
              x,
              y + 19,
              width,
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
              id + "reset",
              "text",
              x,
              y + 22,
              width,
              18,
              12,
              "reset_in",
              "",
              m.tag,
            ),
          );
      });
  });
  return layout;
}
/** Five quota entries fit the existing 24-widget protocol; Argon has no reset row. */
export function antigravityArgonLayout(
  metrics: MetricSummary[],
  argon: MetricSummary,
  wide: boolean,
): Layout {
  const layout = shell(wide);
  if (!wide) layout.widgets = layout.widgets.filter((w) => w.type !== "line");
  const x = wide ? 182 : 10, width = wide ? 174 : 158;
  layout.widgets.push(
    widget("argon_label", "text", x, wide ? 0 : 36, width - 50, 18, 12, "", "Argon", argon.tag),
    widget("argon_value", "value", x + width - 50, wide ? 0 : 36, 50, 18, 12, "value_unit", "", argon.tag),
  );
  if (Number.isFinite(argon.remaining_percent))
    layout.widgets.push(widget("argon_bar", "bar", x, wide ? 18 : 55, width, 3, 10, "remaining_percent", "", argon.tag));
  const shown = antigravityQuotas(metrics);
  const families = antigravityFamilies.filter((family) => shown.some((m) => bucket(m)?.family === family));
  families.forEach((family, col) => {
    const columnX = wide ? 182 + col * 88 : 10 + col * 84;
    const columnWidth = wide ? 80 : families.length === 1 ? 158 : 74;
    layout.widgets.push(widget(`pool${col}`, "text", columnX, wide ? 22 : 60, columnWidth, 14, 12, "", family === "claude" ? "Claude" : "Gemini"));
    shown.filter((m) => bucket(m)?.family === family).forEach((m, row) => {
      const info = bucket(m)!, y = wide ? 36 + row * 15 : 76 + row * 31;
      const id = `q${col}${info.window === "5h" ? 0 : 1}`;
      layout.widgets.push(
        widget(id + "label", "text", columnX, y, 28, 14, 12, "", info.window === "week" ? "本周" : "5时", m.tag),
        widget(id + "value", "value", columnX + 30, y, columnWidth - 30, 14, 12, "value_unit", "", m.tag),
      );
      if (Number.isFinite(m.remaining_percent))
        layout.widgets.push(widget(id + "bar", "bar", columnX, y + 14, columnWidth, wide ? 1 : 2, 10, "remaining_percent", "", m.tag));
      if (!wide && m.reset_at !== undefined && m.reset_at !== "")
        layout.widgets.push(widget(id + "reset", "text", columnX, y + 17, columnWidth, 14, 12, "reset_in", "", m.tag));
    });
  });
  return layout;
}
