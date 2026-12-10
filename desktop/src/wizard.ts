import type { Account } from "./accounts.ts";
import type { Provider } from "./model.ts";
import { supportsDevice } from "./model.ts";
import { loginKind } from "./platforms.ts";
import { inspectCredentials } from "./auth.ts";
import { resolveAccountService } from "./account-service.ts";
export type WizardStep = 1 | 2 | 3 | 4;
export type AuthMethod = "oauth" | "paste" | "key";
export type WizardOAuthMode = "loopback" | "manual" | "device";
export type WizardDraft = {
  step: WizardStep;
  provider: Provider;
  method: AuthMethod;
  name: string;
  remark: string;
  baseUrl: string;
  customService?: boolean;
  methodInputs?: Partial<Record<AuthMethod, string>>;
  source: string;
  input: string;
  bareKind: "access_token" | "refresh_token";
  tested: boolean;
  session?: string;
  oauthMode?: WizardOAuthMode;
  oauthComplete?: boolean;
  oauthCallbackReceived?: boolean;
  loginUrl?: string;
  userCode?: string;
  callback?: string;
  account?: Account;
  resumeKey?: string;
  resumeHosts?: string[];
};
export const createWizardDraft = (provider: Provider): WizardDraft => ({
  step: 1,
  provider,
  method:
    loginKind(provider) === "key"
      ? "key"
      : loginKind(provider) === 'import' ? 'paste' : "oauth",
  name: "",
  remark: "",
  baseUrl: "",
  source: "",
  input: "",
  bareKind: "access_token",
  tested: false,
});
export function canAdvanceWizard(draft: WizardDraft) {
  return draft.step === 1 || (draft.step === 2 ? !wizardInputError(draft) : draft.tested);
}
export function wizardInputError(draft: WizardDraft): string | undefined {
  if (draft.resumeKey) return;
  if (draft.method === 'oauth') {
    if (!draft.session) return '请先开始浏览器授权';
    if (draft.oauthComplete) return;
    if (draft.oauthCallbackReceived) return '已收到授权回调，正在等待平台确认';
    if (draft.oauthMode === 'manual') return '完成浏览器授权后，请粘贴并提交回调';
    return '授权尚未完成，完成后将自动更新状态';
  }
  if (draft.method === 'key' && (!draft.input.trim() || /[\s{}\[\]"]/.test(draft.input.trim())))
    return '请输入单个 API key；完整 JSON 请切换到“导入认证资料”';
  const inspection = inspectCredentials(draft.method === 'key' ? JSON.stringify({api_key:draft.input.trim()}) : draft.input, draft.provider, draft.bareKind);
  if (!inspection.ok) return inspection.message;
  try { resolveAccountService(draft.provider, draft.baseUrl, inspection.credentials ?? {}); }
  catch (error) { return error instanceof Error ? error.message : '请检查服务地址'; }
}
export function switchWizardMethod(draft: WizardDraft, method: AuthMethod) {
  draft.methodInputs ??= {};
  draft.methodInputs[draft.method] = draft.input;
  draft.input = draft.methodInputs[method] ?? '';
  draft.method = method;
  draft.tested = false;
}
export function deploymentEnabled(account: Pick<Account, "deploy_enabled"> & {provider?: string}) {
  return account.deploy_enabled !== false && (!account.provider || supportsDevice(account.provider));
}
