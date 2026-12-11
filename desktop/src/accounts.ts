import {
  copy,
  recommendedCard,
  sizes,
  isLargeLayout,
  isWideLayout,
  materializeTemplate,
  legacyCodexTemplateMode,
  legacyAntigravityTemplateMode,
  builtins,
  providers,
  validateLayout,
  type Layout,
  type Provider,
  type Template,
} from "./model.ts";
import { defaultDeployment, type Delivery } from "./model/providers.ts";
import { deviceDefaultLayout, isSupersededDeviceDefault, migrateAntigravityLayout } from "./device-card-defaults.ts";
import { canonical } from "./sync-state.ts";
import type { LayoutMode } from "./device-layouts.ts";
export type Account = {
  id: string;
  provider: Provider;
  account_name: string;
  remark: string;
  enabled: boolean;
  deploy_enabled?: boolean;
  hide_name_on_device?: boolean;
};
export type Metric = {
  tag: string;
  label: string;
  value?: number | string | null;
  unit: string;
  remaining_percent?: number;
  reset_at?: string | number;
  pool?: string;
  window?: string;
  period_seconds?: number;
  status?: string;
};
export type Draft = {
  delivery?: Delivery;
  layout: Layout;
  cardLayouts?: Partial<Record<LayoutMode, Layout>>;
  script: string;
  hosts?: string;
  baseUrl?: string;
  interval?: string;
  metrics?: Metric[];
  subscription?: { plan?: string };
  now?: number;
  status?: string;
  updated?: string;
  queriedAt?: number;
  lastRealQueriedAt?: number;
  source?: "desktop_live" | "replay" | "device" | "desktop_snapshot";
  queryState?: "idle" | "loading" | "success" | "error";
  error?: string;
  autoLayout?: boolean;
  autoLayoutTemplate?: string;
  placeholderName?: string;
  scriptBackups?: string[];
};
export function querySuccessDraft(draft: Draft, detail: { metrics?: Metric[]; data?: any; queriedAt?: number; source?: Draft['source'] }): Draft {
  const previous = latestRealQuotaTime(draft);
  const current = detail.source === 'desktop_live' || detail.source === 'device' || detail.source === 'desktop_snapshot' ? quotaTimeMillis(detail.queriedAt) : undefined;
  // The values, source and timestamp form one sample. Never advance them independently.
  if (detail.source === "replay" || (previous !== undefined && (current === undefined || current < previous))) {
    return draft;
  }
  const lastRealQueriedAt = current === undefined ? previous : previous === undefined ? current : Math.max(previous, current);
  return { ...draft, metrics: detail.metrics ?? [], subscription: detail.data?.subscription,
    now: detail.data?.now, status: detail.data?.status, updated: detail.data?.updated,
    queriedAt: detail.queriedAt, lastRealQueriedAt, source: detail.source, queryState: 'success', error: undefined };
}
function quotaTimeMillis(value: number | undefined): number | undefined {
  if (typeof value !== 'number' || !Number.isFinite(value) || value <= 0) return undefined;
  return value < 1e12 ? value * 1000 : value;
}
export function latestRealQuotaTime(draft: Draft | undefined): number | undefined {
  if (!draft) return undefined;
  const saved = typeof draft.lastRealQueriedAt === 'number' && Number.isFinite(draft.lastRealQueriedAt) && draft.lastRealQueriedAt > 0 ? draft.lastRealQueriedAt : undefined;
  const current = draft.source === 'desktop_live' || draft.source === 'device' || draft.source === 'desktop_snapshot' ? quotaTimeMillis(draft.queriedAt) : undefined;
  return saved === undefined ? current : current === undefined ? saved : Math.max(saved, current);
}
const shippedScriptHashes: Partial<Record<Provider, string[]>> = {
  codebuddy: ["86d7bbca9dc677279a139c16cd69d2adfaa7ed362f8052818c49d5f2253ef200", "3e24fcde98c98f8dc0a02952075712a098376550cf7c51616f23773751dc7c06"],
  "codebuddy-cn": ["86d7bbca9dc677279a139c16cd69d2adfaa7ed362f8052818c49d5f2253ef200", "3e24fcde98c98f8dc0a02952075712a098376550cf7c51616f23773751dc7c06"],
  workbuddy: ["86d7bbca9dc677279a139c16cd69d2adfaa7ed362f8052818c49d5f2253ef200", "3e24fcde98c98f8dc0a02952075712a098376550cf7c51616f23773751dc7c06"],
  kiro: ["51eb05207028de4b2378ac711d9c2334d002c2834478cac112d198d4a01e0b76"],
  copilot: ["9ded7b45d493b77e0981805aefa5e6151b789a2f96c4e4c02306bb02035c834c"],
  grok: ["76a8fc9ff5b30cfa4300ce8b94edd4d11783bcb0cd0e558a410320167788c21b"],
  "trae": ["9e85e4c19c7d8a64010c19ebc896e86fdd6f9a3342291d2155d5585c226f51c7"],
  "trae-cn": ["9e85e4c19c7d8a64010c19ebc896e86fdd6f9a3342291d2155d5585c226f51c7"],
  "trae-solo": ["9e85e4c19c7d8a64010c19ebc896e86fdd6f9a3342291d2155d5585c226f51c7"],
  "trae-solo-cn": ["9e85e4c19c7d8a64010c19ebc896e86fdd6f9a3342291d2155d5585c226f51c7"],
  zcode: ["46406c16c2008b5b41d090efd48a5bcfc4e4e2c57c887530a6263ddb4fd35e33", "a68fdf58b32a34fd469d0b247993c8b0b9b961b9741c9090eb64362d1eb61f12"],
  deepseek: [
    "a13b5ed99333ad68354d45a4640ea4459024ec1c0df7d5592251c6526b600727",
    "e1ac81d60e2e3e1e3aa9d9065b342f253b89ff5d60d6e76fb65435bc758bf04e",
  ],
  codex: [
    "b0d6e163f391918828e9de758698ce31b91ad11b36f0aac01cd8400497db1e26",
    "1d1871c6c2b424f120d36a1e07a737679636316f4cc27a88f5fd9c102195d792",
    "2416ffce6058f89541089ad3a59b9430574f5d4e44b9d8856808d2d9e206c6b8",
    "8dbc3688ec7994ee07c66f228aa0fc257be7d3d74c411f64557067d1c5e56b07",
  ],
  claude: ["e6456a3ff6f2f56c9339e4af582801139c7484327576f380e19bd94706fb0722"],
  antigravity: [
    "79edf735874485217bb3cdd8f8763e9c2a65389d75329e45c86dd12c9c1ed279",
    "a37c42dc12aeac16ece1ebb378d9f0bdde9fa92b91035bbdb8da58961c2bdee2",
    "a5ab822304a5c9de6b55c5c9b540b600305d7cf159f808b4a874e7861f105afe",
    "cf48c71a13ec5fe25a5f658012caa8c74f7af80a3b2cc4a46f63206e03d73e34",
    "74d558c69668c923f3e102096a65eb82b826a0cd6c41ca112f86191d579d13b6",
    "9ee3e8f679af6ca9361a037d1933b490fb52e04e7f2d254632ca582c5bbe6d78",
    "cb191eade9f531a1a6f2a8415061de65dfff9cfc4cfc60aed98f220af298edf2",
    "8f9284eb355173057705730d99621fc95d29bb51c7ff9a22507275586076bdbf",
  ],
};
export async function isPreviousBuiltin(script: string, provider: Provider) {
  const hash = Array.from(
    new Uint8Array(
      await crypto.subtle.digest(
        "SHA-256",
        new TextEncoder().encode(script.replaceAll("\r\n", "\n")),
      ),
    ),
  )
    .map((b) => b.toString(16).padStart(2, "0"))
    .join("");
  return shippedScriptHashes[provider]?.includes(hash) ?? false;
}
/** Only shipped, unmodified scripts are eligible for an automatic upgrade. */
export async function upgradeBuiltinScript(
  draft: Draft,
  provider: Provider,
  script: string,
): Promise<boolean> {
  if (draft.script === script || !(await isPreviousBuiltin(draft.script, provider)))
    return false;
  draft.scriptBackups = [
    ...(draft.scriptBackups ?? []).filter((backup) => backup !== draft.script),
    draft.script,
  ].slice(-5);
  draft.script = script;
  draft.queryState = "idle";
  return true;
}
export const newAccount = (provider: Provider): Account => ({
  id: "acc_" + crypto.randomUUID().replaceAll("-", ""),
  provider,
  account_name: "",
  remark: "",
  enabled: true,
  deploy_enabled: defaultDeployment(provider),
});
export function loadLocal<T>(key: string, fallback: T): T {
  try {
    return JSON.parse(localStorage.getItem(key) ?? "null") ?? fallback;
  } catch {
    return fallback;
  }
}
const accountDraftsKey = "aqm.account-drafts";
export function loadAccountDrafts(): Record<string, Draft> {
  const drafts = loadLocal<Record<string, Draft>>(accountDraftsKey, {});
  // A query from the previous desktop session cannot still be running.
  for (const draft of Object.values(drafts)) {
    if (draft?.queryState === "loading") draft.queryState = "idle";
  }
  return drafts;
}
export function saveAccountDrafts(drafts: Record<string, Draft>, storage = localStorage) {
  storage.setItem(accountDraftsKey, JSON.stringify(drafts));
}
export function accountDraft(
  drafts: Record<string, Draft>,
  account: Account,
  script: string,
): Draft {
  const draft = copy(
    drafts[account.id] ?? {
      layout: recommendedCard(account.provider, []),
      script,
      autoLayout: true,
    },
  );
  if (typeof draft.script !== "string") draft.script = script;
  if (account.provider === "antigravity" && drafts[account.id]) upgradeAntigravityDraft(draft, true);
  if (!draft.cardLayouts) {
    draft.cardLayouts = {};
    draft.layout = deviceDefaultLayout(account.provider, false);
    draft.autoLayout = false;
    delete draft.autoLayoutTemplate;
  }
  for (const [mode, size] of [["side", sizes[0]], ["stack", sizes[1]]] as const) {
    const layout = draft.cardLayouts[mode];
    if (layout && (layout.schema !== "aqm.card/v3" || layout.width !== size.width || layout.height !== size.height ||
        isSupersededDeviceDefault(account.provider, layout))) {
      delete draft.cardLayouts[mode];
    }
  }
  if (isSupersededDeviceDefault(account.provider, draft.layout)) {
    const wide = isWideLayout(draft.layout);
    draft.layout = copy(draft.cardLayouts[wide ? "stack" : "side"] ?? deviceDefaultLayout(account.provider, wide));
  }
  return draft;
}
/** Retain the chosen built-in mode when automatic layouts follow new query data. */
export function autoDraftLayout(
  provider: Provider,
  draft: Pick<Draft, "layout" | "autoLayoutTemplate">,
  metrics: Metric[],
): Layout {
  const id = draft.autoLayoutTemplate === "detail" ? `builtin-${provider}-detail` : draft.autoLayoutTemplate;
  const preset = builtins.find((template) => template.id === id && template.provider === provider);
  return preset ? materializeTemplate(preset, metrics, provider) : recommendedCard(provider, metrics, isWideLayout(draft.layout));
}
function upgradeAntigravityDraft(draft: Draft, initializePair = false): boolean {
  const metrics = draft.metrics ?? [];
  const original = draft.layout;
  const mode = original?.width === 178 || original?.width === 366
    ? legacyAntigravityTemplateMode(original, metrics) : undefined;
  if (mode) {
    draft.autoLayout = true;
    if (mode === "detail") draft.autoLayoutTemplate = "detail";
    else delete draft.autoLayoutTemplate;
    draft.layout = autoDraftLayout("antigravity", draft, metrics);
  } else if (original) {
    draft.layout = migrateAntigravityLayout(original, metrics);
  }
  let changed = draft.layout !== original;
  // Carry a custom single-card draft into its own orientation before the generic
  // legacy fallback can replace it. Keep the other orientation independent.
  if ((changed || initializePair) && !draft.cardLayouts && draft.layout?.schema === "aqm.card/v3") {
    draft.cardLayouts = {};
    const wide = isWideLayout(draft.layout);
    if (isLargeLayout(draft.layout) && canonical(draft.layout) !== canonical(deviceDefaultLayout("antigravity", wide)))
      draft.cardLayouts[wide ? "stack" : "side"] = copy(draft.layout);
    changed = true;
  }
  for (const key of ["side", "stack"] as const) {
    const saved = draft.cardLayouts?.[key];
    if (!saved || !draft.cardLayouts) continue;
    const next = migrateAntigravityLayout(saved, metrics);
    if (next === saved) continue;
    if (canonical(next) === canonical(deviceDefaultLayout("antigravity", key === "stack"))) delete draft.cardLayouts[key];
    else draft.cardLayouts[key] = next;
    changed = true;
  }
  return changed;
}

export const antigravityLayoutMigrationKey = "aqm.antigravity-four-window-layout-migrated.v2";
export function migrateAntigravityLayouts(
  accounts: Account[],
  drafts: Record<string, Draft>,
  storage: Storage,
): boolean {
  let checked: Record<string, boolean> = {};
  try {
    const value = JSON.parse(storage.getItem(antigravityLayoutMigrationKey) ?? "{}");
    if (value && typeof value === "object" && !Array.isArray(value)) checked = value;
  } catch {
    /* Exact shape matching still protects edited cards if the marker is damaged. */
  }
  let changed = false;
  for (const account of accounts) {
    const draft = drafts[account.id];
    if (account.provider !== "antigravity" || !draft || checked[account.id]) continue;
    if (upgradeAntigravityDraft(draft)) changed = true;
    checked[account.id] = true;
  }
  if (changed) saveAccountDrafts(drafts, storage);
  storage.setItem(antigravityLayoutMigrationKey, JSON.stringify(checked));
  return changed;
}
export const layoutMigrationKey = "aqm.layout-v3-migrated.local";
export const codexDateMigrationKey = "aqm.codex-date-time-migrated.v2";
export function migrateCodexDateLayouts(
  accounts: Account[],
  drafts: Record<string, Draft>,
  storage: Storage,
): boolean {
  let checked: Record<string, boolean> = {};
  try {
    const value = JSON.parse(storage.getItem(codexDateMigrationKey) ?? "{}");
    if (value && typeof value === "object" && !Array.isArray(value))
      checked = value;
  } catch {
    /* Exact shape matching protects custom cards even without the marker. */
  }
  let changed = false;
  for (const account of accounts) {
    const draft = drafts[account.id];
    if (account.provider !== "codex" || !draft || checked[account.id]) continue;
    const mode = legacyCodexTemplateMode(draft.layout, draft.metrics ?? []);
    if (mode) {
      draft.layout = materializeTemplate(
        builtins.find((template) => template.id === `builtin-codex-${mode}`)!,
        draft.metrics ?? [],
        "codex",
      );
      changed = true;
    }
    checked[account.id] = true;
  }
  storage.setItem(codexDateMigrationKey, JSON.stringify(checked));
  if (changed) saveAccountDrafts(drafts, storage);
  return changed;
}
export function migrateLayoutV3(
  accounts: Account[],
  drafts: Record<string, Draft>,
  storage: Storage,
): boolean {
  let changed = false;
  for (const account of accounts) {
    const draft = drafts[account.id];
    if (!draft || draft.layout?.schema === "aqm.card/v3") continue;
    draft.layout = recommendedCard(
      account.provider,
      draft.metrics ?? [],
      isWideLayout(draft.layout),
    );
    draft.autoLayout = true;
    changed = true;
  }
  let templates: Template[] = [];
  try {
    const saved = JSON.parse(storage.getItem("aqm.templates") ?? "[]");
    if (Array.isArray(saved)) templates = saved;
  } catch {
    /* Invalid old template store is discarded. */
  }
  const retained = templates.filter((template) => {
    if (
      template?.layout?.schema !== "aqm.card/v3" ||
      !providers.includes(template.provider as Provider)
    )
      return false;
    try {
      validateLayout(template.layout);
      return true;
    } catch {
      return false;
    }
  });
  if (retained.length !== templates.length) changed = true;
  storage.setItem("aqm.templates", JSON.stringify(retained));
  // Historical card-only stores; account drafts and query options remain intact.
  if (storage.getItem(layoutMigrationKey) !== "done")
    for (const key of [
      "aqm.layout",
      "aqm.layouts",
      "aqm.card-layout",
      "aqm.card-layouts",
      "aqm.custom-layouts",
      "aqm.card-templates",
    ])
      storage.removeItem(key);
  saveAccountDrafts(drafts, storage);
  storage.setItem(layoutMigrationKey, "done");
  return changed;
}
export function widgetContent(
  binding: string,
  metricTag: string | undefined,
  account: Account,
  metrics: Metric[],
  context: { subscription?: { plan?: string }; now?: number } = {},
): string {
  if (["name", "account_name"].includes(binding))
    return account.account_name || "未命名账号";
  if (binding === "remark") return account.remark;
  if (binding === "provider_name") return account.provider;
  if (binding === "plan_name") return context.subscription?.plan || "--";
  const metric = metricTag
    ? metrics.find((m) => m.tag === metricTag)
    : undefined;
  if (binding === "reset_in") {
    const raw = metric?.reset_at;
    const reset =
      typeof raw === "number"
        ? raw
        : /^\d+$/.test(String(raw ?? ""))
          ? Number(raw)
          : Date.parse(String(raw ?? "")) / 1000;
    if (
      !Number.isFinite(reset) ||
      reset < 0 ||
      !Number.isFinite(context.now) ||
      context.now! <= 0
    )
      return "--";
    const seconds = Math.max(0, Math.floor(reset - context.now!));
    if (!seconds) return "已到重置时间";
    const minutes = Math.ceil(seconds / 60);
    return minutes >= 1440
      ? Math.floor(minutes / 1440) +
          "d " +
          Math.floor((minutes % 1440) / 60) +
          "h"
      : minutes >= 60
        ? Math.floor(minutes / 60) + "h " + (minutes % 60) + "m"
        : minutes + "m";
  }
  const field = binding === "metric_label" ? "label" : binding;
  return String(metric?.[field as keyof Metric] ?? "--");
}
export function queryDataSignature(data: Record<string, unknown>): string {
  const canonical = (value: unknown): unknown => {
    if (Array.isArray(value)) return value.map(canonical);
    if (value && typeof value === "object")
      return Object.fromEntries(
        Object.entries(value)
          .sort(([a], [b]) => a.localeCompare(b))
          .map(([k, v]) => [k, canonical(v)]),
      );
    return value;
  };
  const projection: Record<string, unknown> = {};
  for (const key of [
    "metrics",
    "subscription",
    "value",
    "unit",
    "remaining_percent",
    "reset_at",
    "status",
    "updated",
  ]) {
    if (Object.hasOwn(data, key))
      projection[key] =
        key === "metrics" && Array.isArray(data[key])
          ? [...(data[key] as Metric[])].sort((a, b) =>
              a.tag.localeCompare(b.tag),
            )
          : data[key];
  }
  return JSON.stringify(canonical(projection));
}
export function verifiedCandidateLayout(
  report: any,
  expected: {
    accountId: string;
    accountRevision: number;
    revision: number;
    job: number;
    scriptDigest: string;
    layout: Layout;
  },
): Layout {
  if (
    report.job !== expected.job ||
    report.running ||
    report.pending ||
    report.candidate !== true ||
    report.bundle_revision !== expected.revision ||
    report.script_sha256 !== expected.scriptDigest ||
    report.account?.id !== expected.accountId ||
    report.account?.revision !== expected.accountRevision
  )
    throw Error("设备结果不属于本次账号、脚本或候选版本，请重新试跑");
  return report.layout ?? expected.layout;
}
