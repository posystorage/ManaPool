import type { Layout } from "../card-layout.ts";
import { codexLayout, legacyWindowsLayout } from "./compact-layouts.ts";
import type { MetricSummary } from "./metrics.ts";

const canonical = (value: unknown): unknown =>
  Array.isArray(value)
    ? value.map(canonical)
    : value && typeof value === "object"
      ? Object.fromEntries(
          Object.entries(value)
            .sort(([a], [b]) => a.localeCompare(b))
            .map(([key, item]) => [key, canonical(item)]),
        )
      : value;
const signature = (value: Layout) => JSON.stringify(canonical(value));

/** Match complete shipped shapes so a user edit never becomes an automatic layout. */
export function legacyAntigravityTemplateMode(
  layout: Layout,
  metrics: MetricSummary[],
): "narrow" | "wide" | "detail" | undefined {
  if (layout.schema !== "aqm.card/v3") return;
  const previousFamilyOrder = ["claude", "gemini"] as const;
  const value = signature(layout);
  for (const order of [previousFamilyOrder, ["gemini", "claude"] as const]) {
    for (const detail of [false, true]) {
      const previous = legacyWindowsLayout("antigravity", metrics, layout.width === 366, detail, order);
      if (value === signature(previous)) return layout.width === 366 ? "wide" : detail ? "detail" : "narrow";
      if (layout.width !== 178 || !previous.widgets.some(w => w.id === "pool0" || w.id === "q0label")) continue;
      // Before the header divider returned, the compact columns began four pixels higher.
      previous.widgets = previous.widgets.filter(w => w.id !== "divider");
      if (!detail) for (const w of previous.widgets) if (/^(pool|q)\d/.test(w.id)) w.y -= 4;
      if (value === signature(previous)) return detail ? "detail" : "narrow";
    }
  }
}

/** Exact previous built-in designs only: changed widget properties remain custom. */
export function legacyCodexTemplateMode(
  layout: Layout,
  metrics: MetricSummary[],
): "narrow" | "wide" | "detail" | undefined {
  if (layout.schema !== "aqm.card/v3") return;
  for (const detail of [false, true]) {
    const previous = codexLayout(metrics, layout.width === 366, detail);
    previous.widgets = previous.widgets.filter(w => w.id !== "credits_label");
    for (const w of previous.widgets) {
      if (w.id === "credits") w.x = 10;
      if (w.id === "credits_expiry") Object.assign(w, { x: 44, width: 124, text: "到期 " });
    }
    if (
      signature(layout) === signature(previous) || signature(layout) ===
      signature(
        legacyWindowsLayout("codex", metrics, layout.width === 366, detail),
      )
    )
      return layout.width === 366 ? "wide" : detail ? "detail" : "narrow";
  }
}
