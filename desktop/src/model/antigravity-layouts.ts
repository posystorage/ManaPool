import type { Layout, Widget } from "../card-layout.ts";
import {
  antigravityFamilies, antigravityQuotas, bucket,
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

function antigravityQuotaWidget(item: Widget): Widget {
  return { ...item, hide_when_unavailable: true };
}

function antigravityHeader(): Layout {
  const layout = tallCardHeader();
  const provider = layout.widgets.find((item) => item.id === "provider")!;
  provider.width = 104;
  const plan = layout.widgets.find((item) => item.id === "plan")!;
  Object.assign(plan, { type: "badge", x: 126, width: 50, font: 10 });
  return layout;
}

export function antigravityDetailCard(metrics: MetricSummary[]): Layout {
  const layout = antigravityHeader();
  for (const [group, pool] of antigravityCardPools(metrics).entries()) {
    for (const [row, { label, tag }] of pool.windows.entries()) {
      const id = `q${group}${row}`;
      const y = 61 + group * 75 + row * 36;
      layout.widgets.push(
        antigravityQuotaWidget(widget(id + "label", "text", 10, y, 88, 18, 12, "", pool.name + " " + label, tag)),
        antigravityQuotaWidget(widget(id + "value", "value", 101, y, 74, 18, 12, "value_unit", "", tag)),
        antigravityQuotaWidget(widget(id + "bar", "bar", 10, y + 24, 83, 5, 10, "remaining_percent", "", tag)),
        antigravityQuotaWidget(widget(id + "reset", "text", 101, y + 18, 74, 18, 12, "reset_in", "", tag)),
      );
    }
  }
  layout.widgets.push(widget("pool_divider", "line", 10, 134, 165, 1, 10));
  return layout;
}

export function antigravityCardVariant(metrics: MetricSummary[], variant: "columns" | "list"): Layout {
  const layout = antigravityHeader();
  const columns = variant === "columns";
  for (const [column, pool] of antigravityCardPools(metrics).entries()) {
    const x = columns ? 10 + column * 89 : 10;
    const width = columns ? 77 : 166;
    const top = columns ? 65 : 63 + column * 74;
    layout.widgets.push(widget(`pool${column}`, "text", x, top, width, 20, 14, "", pool.name));

    for (const [row, { label, tag }] of pool.windows.entries()) {
      const id = `q${column}${row}`;
      const y = columns ? 91 + row * 58 : top + 20 + row * 25;
      layout.widgets.push(
        antigravityQuotaWidget(widget(`${id}label`, "text", x, y, 28, 18, 12, "", label, tag)),
        antigravityQuotaWidget(widget(`${id}value`, "value", x + 30, y, columns ? 47 : 48, 18, 12, "value_unit", "", tag)),
        antigravityQuotaWidget(widget(`${id}bar`, "bar", x, y + (columns ? 21 : 18), width, columns ? 6 : 4, 10, "remaining_percent", "", tag)),
        antigravityQuotaWidget(widget(`${id}reset`, "text", columns ? x : x + 84, columns ? y + 30 : y, columns ? width : 82, 18, 12, "reset_in", "", tag)),
      );
    }
  }
  layout.widgets.push(columns
    ? widget("pool_divider", "line", 92, 65, 1, 132, 10)
    : widget("pool_divider", "line", 10, 133, 166, 1, 10));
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
  if (columnHeader)
    layout.widgets.push(widget("heading_divider", "line", left, 24, 218, 1, 10));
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
        wide ? 0 : 40,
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
        const y = wide ? 21 + row * 22 : 58 + row * 40;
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
