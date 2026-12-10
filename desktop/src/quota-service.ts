import { invoke } from "@tauri-apps/api/core";
import type { Account, Draft } from "./accounts";
import type { QueryMetrics } from "./app-events";
import { defaultHosts, scripts } from "./provider-runtime";

/** Run one live query against the credential store using this account's own draft. */
export async function queryDesktopQuota(account: Account, draft?: Draft) {
  const hosts = draft?.hosts?.trim();
  const query = {
    script: draft?.script ?? scripts[account.provider],
    credentials: {},
    hosts: hosts ? hosts.split(",").map(host => host.trim()).filter(Boolean) : defaultHosts(account.provider),
    now: null,
    replay: null,
  };
  const report = await invoke<{ ok: boolean; error?: string; data?: QueryMetrics["data"]; queried_at?: number }>(
    "run_query", { account: account.id, query },
  );
  if (!report.ok) throw Error(report.error || "QUERY_FAILED");
  return report;
}
