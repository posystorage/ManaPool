import { deliveryFor, extendedProvider } from './model/providers';
import { quotaSnapshot } from './delivery';
import { accountDraft, type Account, type Draft } from "./accounts";
import { resolveDraftLayouts, validateDeviceLayouts } from "./device-layouts";
import { copy } from "./model";
import { defaultHosts, scripts } from "./provider-runtime";
import type { AccountSnapshot } from "./sync-state";

export function snapshotForDevice(metadata: Account, drafts: Record<string, Draft>, deviceHosts?: string[]): AccountSnapshot {
  const draft = accountDraft(drafts, metadata, scripts[metadata.provider]);
  const delivery = deliveryFor(metadata.provider, draft.delivery);
  const fixed = metadata.provider === "openai-usage" || extendedProvider(metadata.provider);
  const snapshot = delivery === "snapshot";
  return {
    metadata, delivery, sample: snapshot ? quotaSnapshot(draft) : undefined,
    bundle: {
      runtime_abi: 2,
      layout: draft.layout,
      ...(snapshot ? {snapshot_only:true} : {}),
      script: snapshot ? "return function(ctx) ctx.fail('SNAPSHOT_ONLY') end" : fixed ? scripts[metadata.provider] : draft.script,
      hosts: snapshot ? ['snapshot.invalid'] : fixed ? deviceHosts ?? defaultHosts(metadata.provider) : (draft.hosts || defaultHosts(metadata.provider).join(",")).split(",").map(host => host.trim()).filter(Boolean),
      interval_seconds: snapshot || !draft.interval?.trim() ? 300 : Number(draft.interval),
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
    delivery: bundle.snapshot_only ? "snapshot" : deliveryFor(metadata.provider, draft.delivery === "access" ? "access" : "direct"),
    ...(!bundle.snapshot_only ? {script: bundle.script, hosts: bundle.hosts.join(","), interval: String(bundle.interval_seconds)} : {}),
    autoLayout: false,
  };
}
