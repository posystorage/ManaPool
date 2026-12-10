import { accountDraft, type Account, type Draft } from "./accounts";
import { resolveDraftLayouts, validateDeviceLayouts } from "./device-layouts";
import { copy } from "./model";
import { defaultHosts, scripts } from "./provider-runtime";
import type { AccountSnapshot } from "./sync-state";

export function snapshotForDevice(metadata: Account, drafts: Record<string, Draft>): AccountSnapshot {
  const draft = accountDraft(drafts, metadata, scripts[metadata.provider]);
  const organizationUsage = metadata.provider === "openai-usage";
  return {
    metadata,
    bundle: {
      runtime_abi: 2,
      layout: draft.layout,
      script: organizationUsage ? scripts[metadata.provider] : draft.script,
      hosts: organizationUsage ? defaultHosts(metadata.provider) : (draft.hosts || defaultHosts(metadata.provider).join(",")).split(",").map(host => host.trim()).filter(Boolean),
      interval_seconds: Number(draft.interval) || 300,
    },
    cards: resolveDraftLayouts(metadata.provider, draft),
  };
}

export function draftFromDevice(snapshot: AccountSnapshot, drafts: Record<string, Draft>): Draft {
  const { metadata, cards, bundle } = snapshot;
  const draft = accountDraft(drafts, metadata, scripts[metadata.provider]);
  if (cards) validateDeviceLayouts(cards);
  return {
    ...draft,
    cardLayouts: cards ? { side: copy(cards.side), stack: copy(cards.stack) } : draft.cardLayouts,
    script: bundle.script,
    hosts: bundle.hosts.join(","),
    interval: String(bundle.interval_seconds),
    autoLayout: false,
  };
}
