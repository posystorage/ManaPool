import { antigravityCardVariant, antigravityStackCard, codexQuotaCard, isWideLayout, type Layout, type MetricSummary } from "./model.ts";
import { upgradeRetiredCard } from "./model/legacy-antigravity.ts";
import { canonical } from "./sync-state.ts";
import {
  deviceCardLayouts,
  deviceProviderLayouts,
} from "./device-card-defaults-data.ts";

export { deviceCardGeometry } from "./device-card-defaults-data.ts";

export function deviceDefaultLayout(provider: string, stacked: boolean): Layout {
  if (provider === "codex") return codexQuotaCard(stacked ? "stack" : "side");
  if (provider === "antigravity") return stacked ? antigravityStackCard([], false) : antigravityCardVariant([], "columns");
  const key = Object.hasOwn(deviceProviderLayouts, provider)
    ? deviceProviderLayouts[provider as keyof typeof deviceProviderLayouts]
    : deviceProviderLayouts.fallback;
  return structuredClone(deviceCardLayouts[key][stacked ? "stack" : "side"]);
}

export function isSupersededDeviceDefault(provider: string, layout: Layout): boolean {
  if (provider === "deepseek") {
    const previous = deviceCardLayouts.newapi;
    return [previous.side, previous.stack].some(item => canonical(layout) === canonical(item));
  }
  if (provider === "openai-usage" || deviceProviderLayouts[provider as keyof typeof deviceProviderLayouts] === "copilot") {
    const waiting = deviceCardLayouts.fallback;
    const value = canonical(layout);
    return value === canonical(waiting.side) || value === canonical(waiting.stack);
  }
  if (provider !== "codex" && provider !== "antigravity") return false;
  const old = deviceCardLayouts[provider];
  const value = canonical(layout);
  return value === canonical(old.side) || value === canonical(old.stack);
}

/** Returns the original reference unless the entire card matches an unedited shipped design. */
export function migrateAntigravityLayout(layout: Layout, metrics: MetricSummary[] = []): Layout {
  if (isSupersededDeviceDefault("antigravity", layout))
    return deviceDefaultLayout("antigravity", isWideLayout(layout));
  return upgradeRetiredCard(layout, metrics);
}
