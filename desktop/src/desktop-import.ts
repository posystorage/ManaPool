import { invoke } from "@tauri-apps/api/core";
import { desktop } from "./transport";
import { newAccount, type Account, type Draft } from "./accounts";
import { inspectCredentials } from "./auth";
import { defaultDeployment } from "./model/providers";
import { recommendedCard } from "./model";
import { scripts, defaultHosts } from "./provider-runtime";
import { loginKind, credentialHosts } from "./platforms";
import { resolveAccountService } from "./account-service";
import type { AccountWizardHooks } from "./account-wizard-view";

type ImportActions = Omit<AccountWizardHooks, "accounts" | "select" | "message">;

export function desktopImportActions(h: {
  accounts: () => Account[];
  committed: (account: Account, draft: Draft) => void;
  message: (message: string) => void;
}): ImportActions {
  const providerLoginSessions = new Set<string>();
  return {
    wizardQuery: async (draft, commit) => {
      if (!desktop) throw Error("请在桌面应用中验证认证与真实额度");
      const metadata = {
        ...(draft.account ?? newAccount(draft.provider)),
        account_name: draft.name || draft.account?.account_name || "",
        remark: draft.remark,
        deploy_enabled: defaultDeployment(draft.provider),
      };
      if (metadata.account_name.trim() && h.accounts().some(a => a.id !== metadata.id && a.provider === metadata.provider && a.account_name === metadata.account_name.trim()))
        throw Error('已有同平台同名账号，请修改名称后再验证；不会覆盖现有账号');
      draft.account = metadata;
      const script = scripts[draft.provider];
      const inspection =
        draft.method === "key"
          ? {
              ok: !!draft.input.trim(),
              credentials: {
                api_key: draft.input.trim(),
                data_source: draft.source,
              },
            }
          : inspectCredentials(draft.input, draft.provider, draft.bareKind);
      if (draft.method !== "oauth" && !draft.resumeKey && !inspection.ok)
        throw Error("认证资料未通过结构校验，请返回上一步检查");
      const importedCredentials = {
        ...inspection.credentials,
        ...(draft.source ? { data_source: draft.source } : {}),
      };
      // Resumed credentials and host bindings remain in the protected backend draft.
      const service = draft.resumeKey
        ? { credentials: {}, baseUrl: '', hosts: undefined }
        : resolveAccountService(draft.provider, draft.baseUrl, importedCredentials);
      const { credentials, baseUrl } = service;
      const hosts = draft.resumeHosts ?? credentialHosts(draft.provider, credentials, service.hosts ?? defaultHosts(draft.provider));
      const query = { script, credentials: {}, hosts, now: null, replay: null };
      const result = await invoke<any>(
        draft.resumeKey ? "credential_import_resume" : draft.method === "oauth" ? (loginKind(draft.provider) === 'provider' ? 'provider_login_probe' : "oauth_probe") : "credential_import_probe",
        draft.resumeKey ? { key: draft.resumeKey, query, commit, account: metadata } : draft.method === "oauth"
          ? { session: draft.session, query, commit, account: metadata }
          : { account: metadata, credentials, query, commit },
      );
      if (commit && result.report?.ok) {
        const saved = result.account as Account;
        h.committed(saved, {
          layout: recommendedCard(
            saved.provider,
            result.report.data?.metrics ?? [],
          ),
          script,
          hosts: hosts.join(","),
          baseUrl,
          metrics: result.report.data?.metrics ?? [],
          ...result.report.data,
          queriedAt: result.report.queried_at ?? Math.floor(Date.now() / 1000),
          source: "desktop_live",
          queryState: "success",
          autoLayout: true,
        });
      }
      return result;
    },
    pendingImports: async () => desktop ? invoke<any[]>("credential_import_pending") : [],
    discardImport: async (key) => { await invoke('credential_import_discard', { key }); },
    oauthStart: async (draft) => {
      if (!desktop) throw Error("浏览器授权需要桌面应用");
      if (loginKind(draft.provider) === 'provider') {
        draft.account ??= newAccount(draft.provider);
        const result = await invoke<any>('provider_login_start', {utcOffsetMinutes:-new Date().getTimezoneOffset(),account:draft.account.id,draft:draft.account});
        providerLoginSessions.add(result.session);
        h.message('请在授权页面完成登录' + (result.user_code ? '，设备码：' + result.user_code : ''));
        return { session: result.session, mode: 'device', loginUrl: result.verification_uri_complete || result.verification_uri, userCode: result.user_code };
      }
      const profiles = await invoke<any[]>("oauth_profiles");
      const profile = profiles.find((value) => value.provider === draft.provider);
      if (!profile) throw Error("此平台暂未提供浏览器授权，请导入认证资料");
      draft.account ??= newAccount(draft.provider);
      const result = await invoke<any>("oauth_start", {
        account: draft.account.id,
        profile,
        draft: draft.account,
      });
      return { session: result.session, mode: result.manual ? 'manual' : 'loopback', loginUrl: result.authorization_url };
    },
    oauthFinish: async (session, callback) =>
      invoke(providerLoginSessions.has(session) ? 'provider_login_status' : "oauth_finish", providerLoginSessions.has(session) ? {session} : { session, callbackUrl: callback || null }),
    oauthCancel: async (session) => {
      await invoke(providerLoginSessions.has(session) ? 'provider_login_cancel' : "oauth_cancel", { session });
      providerLoginSessions.delete(session);
    },
    cancelDraft: async (draft) => {
      if (desktop && draft.account)
        await invoke("credential_import_cancel", { account: draft.account.id });
    },
  };
}
