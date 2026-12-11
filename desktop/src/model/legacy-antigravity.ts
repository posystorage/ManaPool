import { isWideLayout, type Layout } from "../card-layout.ts";
import { canonical } from "../sync-state.ts";
import { antigravityCardVariant, antigravityDetailCard, antigravityStackCard } from "./antigravity-layouts.ts";
import { shell, tallCardHeader, wideHeader, widget } from "./layout-widgets.ts";
import { antigravityFamilies, antigravityQuotas, bucket, isAntigravityArgonQuota, ordered, type MetricSummary } from "./metrics.ts";
import { legacyWindowsLayout } from "./compact-layouts.ts";
import { largeNarrow } from "./recommended-cards.ts";

// These private shapes are for exact comparisons only. A changed label, coordinate,
// binding, visibility flag or widget order must keep the original card intact.
const retiredTag = "quota.gemini-argon-wtu-weekly";

function previousPreset(current: Layout, tag: string): Layout {
  const old = structuredClone(current);
  const wide = isWideLayout(old);
  const column = old.widgets.some(w => w.id === "heading_divider");
  const x = !wide || column ? 10 : 272;
  const y = !wide ? 53 : column ? 82 : 35;
  const extra = [
    widget("argon_label", "text", x, y, wide ? 48 : 62, 18, 12, "", "Argon", tag),
    widget("argon_value", "value", wide ? x + 51 : 75, y, wide ? 49 : 48, 18, 12, "value_unit", "", tag),
  ];
  if (wide) {
    old.widgets = old.widgets.filter(w => w.id !== "heading_divider");
  } else {
    const list = old.widgets.some(w => w.id === "pool_divider" && w.height === 1);
    old.widgets = old.widgets.filter(w => w.id !== "divider" && (list || w.id !== "pool_divider"));
    if (!list) extra.push(widget("argon_bar", "bar", 127, 61, 49, 5, 10, "remaining_percent", "", tag));
    for (const w of old.widgets) {
      if (w.id === "pool_divider") w.y = 138;
      if (/^pool\d$/.test(w.id)) w.y = list ? 71 + Number(w.id[4]) * 71 : 80;
      if (!/^q\d\d/.test(w.id)) continue;
      w.y = list ? 91 + Number(w.id[1]) * 71 + Number(w.id[2]) * 23 : 105 + Number(w.id[2]) * 48;
      if (w.type === "bar") {
        w.y += list ? 18 : 19;
        w.height = list ? 4 : 5;
      }
      if (!list && w.binding === "reset_in") w.y += 26;
    }
  }
  old.widgets.splice(wide ? old.widgets.length : 3, 0, ...extra.map(w => ({ ...w, hide_when_unavailable: true })));
  return old;
}

function previousAutomatic(metrics: MetricSummary[], argon: MetricSummary, wide: boolean, compact: boolean) {
  const old = compact ? shell(wide) : wide ? wideHeader(false) : tallCardHeader(false);
  const shown = antigravityQuotas(metrics);
  const groups = antigravityFamilies.map(f => shown.filter(m => bucket(m)?.family === f)).filter(g => g.length);
  if (compact) {
    if (!wide) old.widgets = old.widgets.filter(w => w.type !== "line");
    const x = wide ? 182 : 10, width = wide ? 174 : 158;
    old.widgets.push(
      widget("argon_label", "text", x, wide ? 0 : 36, width - 50, 18, 12, "", "Argon", argon.tag),
      widget("argon_value", "value", x + width - 50, wide ? 0 : 36, 50, 18, 12, "value_unit", "", argon.tag),
    );
    if (Number.isFinite(argon.remaining_percent))
      old.widgets.push(widget("argon_bar", "bar", x, wide ? 18 : 55, width, 3, 10, "remaining_percent", "", argon.tag));
  } else if (!wide) {
    old.widgets.push(
      widget("argon_label", "text", 10, 62, 63, 18, 12, "", "Argon", argon.tag),
      widget("argon_value", "value", 78, 62, 44, 18, 12, "value_unit", "", argon.tag),
      widget("argon_bar", "bar", 126, 69, 48, 5, 10, "remaining_percent", "", argon.tag),
    );
  } else {
    if (!groups.length) {
      old.widgets.push(widget("w0_0label", "text", 10, 44, 292, 18, 12, "metric_label", "", argon.tag),
        widget("w0_0value", "value", 302, 40, 70, 30, 24, "value_unit", "", argon.tag));
      if (Number.isFinite(argon.remaining_percent)) old.widgets.push(widget("w0_0bar", "bar", 10, 70, 362, 5, 10, "remaining_percent", "", argon.tag));
      if (argon.reset_at) old.widgets.push(widget("w0_0reset", "text", 10, 76, 362, 18, 12, "reset_in", "", argon.tag));
      return old;
    }
    groups.push([argon]);
  }
  groups.forEach((group, i) => {
    const family = bucket(group[0]);
    const name = !family ? "Argon" : family.family === "gemini" ? "Gemini" : compact || !wide && family.base !== "3p" ? "Claude" : "3P";
    if (compact) {
      const x = wide ? 182 + i * 88 : 10 + i * 84, width = wide ? 80 : groups.length === 1 ? 158 : 74;
      old.widgets.push(widget(`pool${i}`, "text", x, wide ? 22 : 60, width, 14, 12, "", name));
      group.forEach((m, row) => {
        const week = bucket(m)?.window === "week", y = wide ? 36 + row * 15 : 76 + row * 31;
        const id = `q${i}${week ? 1 : 0}`;
        old.widgets.push(widget(id + "label", "text", x, y, 28, 14, 12, "", week ? "本周" : "5时", m.tag),
          widget(id + "value", "value", x + 30, y, width - 30, 14, 12, "value_unit", "", m.tag));
        if (Number.isFinite(m.remaining_percent))
          old.widgets.push(widget(id + "bar", "bar", x, y + 14, width, wide ? 1 : 2, 10, "remaining_percent", "", m.tag));
        if (!wide && m.reset_at !== undefined && m.reset_at !== "")
          old.widgets.push(widget(id + "reset", "text", x, y + 17, width, 14, 12, "reset_in", "", m.tag));
      });
    } else if (wide) {
      const step = Math.floor(374 / groups.length), x = 10 + i * step, width = step - 12;
      if (i) old.widgets.push(widget(`section${i}`, "line", x - 6, 40, 1, 50, 10));
      old.widgets.push(widget(`pool${i}`, "text", x, 40, width, 18, 12, "", name));
      group.forEach((m, row) => {
        const id = `w${i}_${row}`, y = 58 + row * 18;
        if (family) old.widgets.push(widget(id + "label", "text", x, y, 30, 18, 12, "", bucket(m)?.window === "week" ? "本周" : "5时", m.tag));
        old.widgets.push(widget(id + "value", "value", x + width - 44, y, 44, 18, 12, "value_unit", "", m.tag));
        if (Number.isFinite(m.remaining_percent))
          old.widgets.push(widget(id + "bar", "bar", x + 32, y + 6, width - 79, 4, 10, "remaining_percent", "", m.tag));
      });
    } else {
      const y = 82 + i * 63;
      old.widgets.push(widget(`pool${i}`, "text", 10, y, 165, 20, 14, "", name));
      for (const m of group) {
        const week = bucket(m)?.window === "week", x = week ? 100 : 10, id = `q${i}${week ? 1 : 0}`;
        old.widgets.push(widget(id + "label", "text", x, y + 20, 28, 18, 12, "", week ? "每周" : "5时", m.tag),
          widget(id + "value", "value", x + 30, y + 20, 44, 18, 12, "value_unit", "", m.tag),
          widget(id + "bar", "bar", x, y + 39, 74, 4, 10, "remaining_percent", "", m.tag));
        if (m.reset_at) old.widgets.push(widget(id + "reset", "text", x, y + 44, 74, 18, 12, "reset_in", "", m.tag));
      }
    }
  });
  return old;
}

// Device imports may not include a report. Recover only previously emitted tag
// spellings for shape comparison. These placeholders never enter a query or cache.
function bindings(layout: Layout): MetricSummary[] {
  return layout.widgets.flatMap(w => {
    const tag = w.metric_tag;
    if (w.binding !== "value_unit" || !tag || (tag !== retiredTag &&
        !/^quota\.(3p|claude|gemini)(-|_3a)(5h|weekly)$/.test(tag))) return [];
    const fields = layout.widgets.filter(item => item.metric_tag === tag);
    return [{
      tag, pool: tag.slice(6).replace("_3a", ":"), window: tag.endsWith("5h") ? "5h" : "week",
      value: 0, unit: "%",
      remaining_percent: fields.some(item => item.type === "bar") ? 0 : undefined,
      reset_at: fields.some(item => item.binding === "reset_in") ? 1 : undefined,
    }];
  });
}

export function upgradeRetiredCard(layout: Layout, metrics: MetricSummary[]): Layout {
  if (layout.schema !== "aqm.card/v3" || !Array.isArray(layout.widgets)) return layout;
  const retired = layout.widgets.some(w => w.text === "Argon" || w.metric_tag === retiredTag);
  const previousDetail = layout.width === 186 && !layout.widgets.some(w => w.id === "divider") &&
    layout.widgets.some(w => w.id === "q0label");
  if (!retired && !previousDetail) return layout;
  const value = canonical(layout);
  const wide = isWideLayout(layout);
  // If the matching report is available, respect it even for optional controls.
  // A removed bar or timer must not look like a report that lacked that value.
  const sources = metrics.some(isAntigravityArgonQuota) ? [metrics] : [metrics, bindings(layout)];
  if (previousDetail) {
    for (const source of sources) {
      if (!antigravityQuotas(source).length) continue;
      const old = largeNarrow(legacyWindowsLayout("antigravity", source, false, true));
      old.widgets = old.widgets.filter(w => w.id !== "divider");
      if (canonical(old) === value) return antigravityDetailCard(source);
    }
    return layout;
  }
  if (layout.widgets.some(w => w.id === "argon_value" && w.hide_when_unavailable)) {
    for (const source of [[], ...sources]) {
      const current = wide
        ? antigravityStackCard(source, layout.widgets.some(w => w.id === "divider" && w.width === 1))
        : antigravityCardVariant(source, layout.widgets.some(w => w.id === "pool_divider") ? "list" : "columns");
      const tag = ordered(source).find(isAntigravityArgonQuota)?.tag ?? retiredTag;
      if (canonical(previousPreset(current, tag)) === value) return current;
    }
    return layout;
  }
  const compact = layout.width === 366 || layout.width === 178;
  for (const source of sources) {
    const argon = ordered(source).find(isAntigravityArgonQuota);
    if (!argon) continue;
    if (canonical(previousAutomatic(source, argon, wide, compact)) === value)
      return wide ? antigravityStackCard(source, false) : antigravityCardVariant(source, "columns");
    if (!wide && !compact && canonical(largeNarrow(previousAutomatic(source, argon, false, true))) === value)
      return antigravityDetailCard(source);
  }
  return layout;
}
