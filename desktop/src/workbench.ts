import { extendedProvider } from "./model/providers";
import { invoke } from "@tauri-apps/api/core";
import { exclusiveQuery } from "./refresh";
import { desktop, discoverLanDevices, request, transientDeviceReadError, type LanCandidate } from "./transport";
import { publishQueryMetrics } from "./query-events";
import { emitAppEvent } from "./app-events";
import { antigravityHosts, queryError } from "./provider-config";
import { diagnosticReport, safeCode } from "./diagnostics";
import { supportsDevice, type Layout, type Provider } from "./model";
import { platformHosts, loginKind, authHint } from "./platforms";
import { queryDataSignature, verifiedCandidateLayout, type Account, type Draft } from "./accounts";
import { credentialStatus } from "./credential-ownership";
import { scripts, defaultHosts } from "./provider-runtime";
import { inspectCredentials } from "./auth";
import { deviceCardIdentity } from "./account-privacy";
type State = {
  account: string;
  provider: Provider;
  metadata: Account;
  layout: Layout;
  script: string;
  path: string;
  deviceId: string;
};
type Hooks = {
  state: () => State;
  replaceAuth: (account: Account, credentials: Record<string, unknown>, fromJson: boolean) => Promise<boolean>;
  queryOptions: (id: string) => Pick<Draft, "hosts" | "interval"> | undefined;
  saveQueryOptions: (id: string, options: Pick<Draft, "hosts" | "interval">) => void;
  oauth: Record<"panel" | "status" | "login" | "finish" | "cancel" | "restart", HTMLElement>;
  work: (fn: () => Promise<void>) => Promise<void>;
  message: (s: string, error?: boolean) => void;
  connect: (path: string, hello: any) => Promise<void>;
  disconnect: () => Promise<void>;
  selectedHidPath: () => string;
  syncAccount: (account?: Account) => Promise<number>;
  pushAccount: (id: string) => Promise<void>;
  identityHint: (id: string, hint: string) => Promise<void>;
};
const hosts: Partial<Record<Provider, string[]>> = {
  newapi: [],
  sub2api: [],
  deepseek: ["api.deepseek.com"],
  codex: ["chatgpt.com", "auth.openai.com"],
  claude: ["api.anthropic.com", "platform.claude.com"],
  antigravity: ["daily-cloudcode-pa.googleapis.com", "cloudcode-pa.googleapis.com", "oauth2.googleapis.com"],
};
const fixtures: Partial<Record<Provider, unknown[]>> = {
  newapi: [{ method: "GET", url: "https://relay.example/dashboard/billing/subscription", status: 200, body: { hard_limit_usd: 25 } }, { method: "GET", url: "https://relay.example/dashboard/billing/usage", status: 200, body: { total_usage: 500 } }, { method: "GET", url: "https://relay.example/api/usage/token/", status: 404, body: {} }],
  sub2api: [{ method: "GET", url: "https://relay.example/usage", status: 200, body: { balance: 20, currency: "USD" } }],
  deepseek: [
    {
      method: "GET",
      url: "https://api.deepseek.com/user/balance",
      status: 200,
      body: {
        balance_infos: [
          { currency: "CNY", total_balance: "12.34" },
          { currency: "USD", total_balance: "2.5" },
        ],
      },
    },
  ],
  codex: [
    {
      method: "GET",
      url: "https://chatgpt.com/backend-api/wham/usage",
      status: 200,
      body: {
        plan_type: "plus",
        rate_limit: {
          primary_window: { used_percent: 23, limit_window_seconds: 18000, reset_at: 1790996400 },
          secondary_window: { used_percent: 8, limit_window_seconds: 604800, reset_at: 1791417600 },
        },
        rate_limit_reset_credits: { available_count: 3 },
      },
    },
    {
      method: "GET",
      url: "https://chatgpt.com/backend-api/wham/rate-limit-reset-credits",
      status: 200,
      body: { available_count: 3, credits: [
        { status: "available", expires_at: "2099-06-27T08:30:00Z" },
        { status: "available", expires_at: "2099-06-25T08:30:00Z" },
        { status: "available", expires_at: "2099-06-28T08:30:00Z" },
      ] },
    },
  ],
  claude: [
    {
      method: "GET",
      url: "https://api.anthropic.com/api/oauth/usage",
      status: 200,
      body: {
        five_hour: { utilization: 31, resets_at: "2026-10-03T08:00:00Z" },
      },
    },
  ],
  antigravity: [
    {
      method: "POST",
      url: "https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
      status: 200,
      body: { cloudaicompanionProject: "fixture-project", paidTier: { availableCredits: [] } },
    },
    {
      method: "POST",
      url: "https://daily-cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
      status: 200,
      body: {
        models: {
          "example-model": {
            quotaInfo: {
              remainingFraction: 0.75,
              resetTime: "2026-10-03T08:00:00Z",
            },
          },
        },
      },
    },
  ],
};
fixtures.antigravity!.push({ method: "POST", url: "https://daily-cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary", status: 200, body: { groups: [{ buckets: [
  { bucketId: "3p-5h", displayName: "Claude 5H", remainingFraction: 0.6, resetTime: "2026-10-03T08:00:00Z" },
  { bucketId: "3p-weekly", displayName: "Claude weekly", remainingFraction: 0.8, resetTime: "2026-10-09T08:00:00Z" },
] }] } });
export function mountWorkbench(root: HTMLElement, h: Hooks) {
  const $ = <T extends HTMLElement = HTMLElement>(id: string) =>
    root.querySelector<T>("#v-" + id)!;
  let latestLog: ReturnType<typeof diagnosticReport> | null = null;
  const logText = $("log");
  const exportLog = $<HTMLButtonElement>("export-log");
  $("show-log").onclick = () => { logText.hidden = !logText.hidden; };
  exportLog.onclick = () => void h.work(async () => {
    if (!latestLog) return;
    if (desktop) {
      const path = await invoke<string>('export_diagnostic', { report: latestLog });
      h.message('诊断文件已保存：' + path);
      return;
    }
    const url = URL.createObjectURL(new Blob([JSON.stringify(latestLog,null,2)],{type:"application/json"}));
    const link = document.createElement("a"); link.href=url; link.download=`manapool-${latestLog.provider}-diagnostic-${Date.now()}.json`; link.click();
    setTimeout(()=>URL.revokeObjectURL(url),1000);
  });
  function showLog(report: any, provider: Provider) {
    latestLog = diagnosticReport(report,provider); exportLog.disabled=false;
    logText.textContent=JSON.stringify(latestLog,null,2);
    const failure=(!latestLog.ok || latestLog.partial_error) ? [...latestLog.diagnostics].reverse().find((step: {error: string | null})=>step.error) : undefined;
    const code=failure?.error ?? latestLog.error ?? latestLog.partial_error;
    $("log-summary").textContent=code ? `查询异常：${code}${failure ? ` · 第${failure.step ?? "?"}步 ${failure.operation}` : ""} · ${queryError(code)}。可导出诊断文件。` : "本次查询完成，可查看或导出脱敏日志。";
    if(code) logText.hidden=false;
  }
  const input = (id: string) =>
    $<HTMLInputElement | HTMLTextAreaElement>(id).value;
  const output = (id: string, value: unknown) => {
    $(id).textContent =
      typeof value === "string" ? value : JSON.stringify(value, null, 2);
  };
  let profiles: any[] = [],
    lastSignature = "",
    lastCandidate: {
      id: string;
      revision: number;
      accountRevision: number;
      signature: string;
    } | null = null;
  let viewGeneration = 0;
  const viewMatches = (id: string, generation: number) => h.state().account === id && viewGeneration === generation;
  const signature = () =>
    JSON.stringify({
      ...h.state(),
      hosts: input("hosts"),
      interval: input("interval"),
    });
  const allowed = () =>
    input("hosts")
      .split(",")
      .map((x) => x.trim())
      .filter(Boolean);
  const mark = (source: string, report: unknown, account = h.state().account, generation = viewGeneration) => {
    if (!viewMatches(account, generation)) return;
    lastSignature = signature();
    output("source", source);
    output("report", report);
    output("validity", "针对当前脚本与布局；更改后需重新验证");
  };
  const decode = (r: any) =>
    r.encoding === "mono1-msb-black-hex"
      ? Uint8Array.from(
          (r.pixels as string).match(/../g)!.map((x) => parseInt(x, 16)),
        )
      : Uint8Array.from(atob(r.pixels), (x) => x.charCodeAt(0));
  const images: Record<string, any> = {};
  let deviceReport: any = null;
  function paint(id: string, r: any) {
    images[id] = r;
    const c = $<HTMLCanvasElement>(id);
    c.width = r.width;
    c.height = r.height;
    c.style.width = r.width * Number(input("zoom")) + "px";
    c.style.height = r.height * Number(input("zoom")) + "px";
    const ctx = c.getContext("2d")!;
    const img = ctx.createImageData(c.width, c.height);
    const bits = decode(r);
    for (let i = 0; i < c.width * c.height; i++) {
      const v = bits[i >> 3] & (128 >> (i % 8)) ? 0 : 255;
      img.data.set([v, v, v, 255], i * 4);
    }
    ctx.putImageData(img, 0, 0);
  }
  $("zoom").onchange = () => {
    for (const [id, r] of Object.entries(images)) paint(id, r);
  };
  async function render(data: any, s = h.state(), generation = viewGeneration) {
    const r = await invoke<any>("render_card", {
      layout: s.layout,
      data: { ...data, ...deviceCardIdentity(s.metadata), card_status_icon: true, card_status_icon_left: true },
    });
    if (viewMatches(s.account, generation)) paint("canvas", r);
    return r;
  }
  const action = (id: string, fn: () => Promise<void>) => {
    const updatesQueryView = ["live", "replay", "preview"].includes(id);
    const runAction = () => {
      const target = h.state().account, generation = viewGeneration + (updatesQueryView ? 1 : 0);
      const perform = async () => {
        if (!desktop)
          throw Error("精确渲染、查询与设备管理请使用 Tauri 桌面应用");
        await fn();
      };
      if (updatesQueryView || id === "auth-status") void perform().catch(error => { if (viewMatches(target, generation)) h.message(error instanceof Error ? error.message : "操作失败", true); });
      else void h.work(perform);
    };
    $<HTMLButtonElement>(id).onclick = runAction;
    return runAction;
  };
  async function confirmReauthorization() {
    const status = await invoke('credential_status', { account: h.state().account }).then(credentialStatus)
      .catch(() => credentialStatus(null));
    if (status.state === 'missing' || status.owner === 'desktop' || status.owner === 'device_removed') return true;
    if (!status.owner) throw Error('暂时无法核验桌面凭据归属，请稍后重试。');
    return new Promise<boolean>(resolve => {
      const dialog = document.createElement('dialog'), note = document.createElement('p');
      note.textContent = '此账号的续期凭据由设备持有或正在移交。可在账号设置取回现有会话。重新授权会创建独立的桌面会话，设备原会话不会自动撤销。';
      for (const [label, value] of [['取消', 'cancel'], ['重新认证', 'replace']]) {
        const button = document.createElement('button'); button.textContent = label; button.onclick = () => dialog.close(value); dialog.append(button);
      }
      dialog.prepend(note); document.body.append(dialog);
      dialog.onclose = () => { const accepted = dialog.returnValue === 'replace'; dialog.remove(); resolve(accepted); }; dialog.showModal();
    });
  }
  async function importAuth() {
    const input = root.querySelector<HTMLTextAreaElement>("#credentials")!;
    if (!input.value.trim())
      throw Error("请先在认证资料 JSON 中输入独立会话或 API key");
    const s = h.state();
    const original = input.value;
    const inspection = inspectCredentials(original, s.provider);
    if (!inspection.ok || !inspection.credentials) throw Error(inspection.message);
    if (!await confirmReauthorization() || h.state().account !== s.account) return;
    const saved = await h.replaceAuth(s.metadata, inspection.credentials, true);
    if (saved && s.account === h.state().account && input.value === original) input.value = "";
  }
  action("import-auth", importAuth);
  async function run(replay: boolean) {
    const s = h.state();
    const generation = viewGeneration + 1;
    let report: any;
    let started = false;
    try {
      report = await exclusiveQuery(() => {
        started = true;
        viewGeneration = generation;
        if (!replay) emitAppEvent("aqm-query-state", { account: s.account, state: "loading" });
        return invoke<any>("run_query", {
          account: s.account,
          query: {
            script: s.script,
            credentials: replay ? JSON.parse(input("fake")) : {},
            hosts: allowed(),
            now: replay ? Number(input("now")) : null,
            replay: replay ? JSON.parse(input("fixtures")) : null,
          },
        });
      });
    } catch (error) {
      if (!started) {
        // A rejected click must not replace another query's state or invalidate its render.
        if (viewMatches(s.account, generation - 1)) h.message(error instanceof Error ? error.message : String(error), true);
        return;
      }
      if (!replay) emitAppEvent("aqm-query-state", { account: s.account, state: "error", error: queryError(error instanceof Error ? error.message : String(error)) });
      if (viewMatches(s.account,generation)) {
        showLog({ok:false,error:safeCode(String(error)),source:replay?"replay":"desktop_live"},s.provider);
      }
      throw error;
    }
    // Results belong to the account that started the query. View changes only
    // invalidate painting; they must not discard its data or leave it loading.
    if (report.ok && !replay)
      publishQueryMetrics(s.account, report, "desktop_live", Math.floor(Date.now() / 1000));
    else if (!report.ok && !replay)
      emitAppEvent("aqm-query-state", { account: s.account, state: "error", error: queryError(report.error ?? "QUERY_FAILED") });
    if (!viewMatches(s.account, generation)) return;
    showLog(report,s.provider);
    mark(
      replay ? "离线回放 · 不证明真实认证可用" : "桌面实时 · 供应商 HTTPS 请求",
      report, s.account, generation,
    );
    if (report.ok) {
      await render(report.data, h.state(), generation);
      if (!viewMatches(s.account, generation)) return;
      lastSignature = signature();
      const status = String(report.data?.status ?? "");
      if (status.startsWith("SUMMARY_")) {
        output("source", (replay ? "离线回放" : "桌面实时") + " · 模型额度已更新，窗口汇总失败");
        h.message("已显示本次模型额度；5H／周汇总未获取：" + queryError(status.slice(8)), true);
      } else if (status.startsWith("MODELS_")) {
        output("source", (replay ? "离线回放" : "桌面实时") + " · 窗口汇总已更新，模型明细未获取");
        h.message("已显示本次窗口汇总。模型明细未获取：" + queryError(status.slice(7)), true);
      } else if (status === "METRICS_TRUNCATED") {
        output("source", (replay ? "离线回放" : "桌面实时") + " · 部分模型明细已省略");
        h.message(queryError("METRICS_TRUNCATED"));
      } else if (status.startsWith("RESET_CREDITS_")) {
        output("source", (replay ? "离线回放" : "桌面实时") + " · 额度已更新，重置卡到期时间未获取");
        h.message("额度与重置卡次数已更新；到期详情未获取：" + queryError(status.slice(14)), true);
      } else h.message(replay ? "离线回放完成；请用真实认证验证后同步" : "当前账号验证通过，全部已获取指标可用于卡片");
    }
    else {
      output(
        "source",
        (replay ? "回放" : "桌面实时") + (images.canvas ? "失败 · 当前账号上次成功预览已过期" : "失败 · 当前账号尚无成功预览"),
      );
      lastSignature = "";
      h.message("当前账号查询失败：" + queryError(report.error ?? "QUERY_FAILED"), true);
    }
  }
  action("replay", () => run(true));
  const refreshQuota = action("live", () => run(false));
  action("preview", async () => {
    const s=h.state(), generation=++viewGeneration;
    await render({
      value: 58,
      unit: "%",
      remaining_percent: 58,
      status: "示例数据",
      updated: "示例",
    },s,generation);
    mark("示例排版 · 未查询", {},s.account,generation);
  });
  type OAuthState = {
    session: string;
    dedicated: boolean;
    manual: boolean;
    status: string;
    expiresAt: number;
    timer?: ReturnType<typeof setTimeout>;
    polling?: boolean;
    cancelling?: boolean;
  };
  const oauthStates = new Map<string, OAuthState>();
  const callbackLabel = $("callback").closest("label")!;
  const prepare = h.oauth.panel.querySelector<HTMLButtonElement>("#antigravity-prepare")!;
  const prepareStatus = h.oauth.panel.querySelector<HTMLElement>("#antigravity-prepare-status")!;
  const preparations = new Map<string, { pending: boolean; message: string }>();
  function displayPrepare() {
    const s = h.state(), state = preparations.get(s.account);
    prepare.hidden = prepareStatus.hidden = s.provider !== "antigravity";
    prepare.disabled = !!state?.pending;
    prepareStatus.textContent = state?.message ?? "授权后可检查并初始化供应商项目；完成后再查询额度。";
  }
  prepare.onclick = async () => {
    const s = h.state();
    if (s.provider !== "antigravity" || preparations.get(s.account)?.pending) return;
    const state = { pending: true, message: "正在检查项目，必要时初始化，请稍候…" };
    preparations.set(s.account, state); displayPrepare(); lastSignature = "";
    try {
      if (!desktop) throw Error("DESKTOP_REQUIRED");
      const result = await invoke<any>("antigravity_prepare", { account: s.account });
      state.message = result.ready ? "项目已就绪，可验证当前账号额度" : "项目仍在初始化，请稍后再次检查（PROJECT_PENDING）";
    } catch (error) { state.message = "项目检查未完成：" + queryError(String(error)); }
    finally { state.pending = false; displayPrepare(); }
  };
  function displayOAuth() {
    const { account, provider } = h.state();
    const state = oauthStates.get(account);
    const pending = !!state?.session;
    const canLogin = ["oauth", "provider"].includes(loginKind(provider));
    h.oauth.status.textContent = state?.status ?? (canLogin ? "当前没有进行中的授权" : authHint(provider));
    h.oauth.login.hidden = $("login").hidden = pending || !canLogin;
    h.oauth.cancel.hidden = $("cancel").hidden = h.oauth.restart.hidden = !pending;
    $("finish").hidden = !pending;
    h.oauth.finish.hidden = callbackLabel.hidden = !(pending && state?.manual);
  }
  const expiredMessage = "授权已超时，请重新登录";
  function finishOAuth(account: string, state: OAuthState, status: string) {
    clearTimeout(state.timer);
    state.timer = undefined;
    state.session = "";
    state.status = status;
    if (h.state().account === account) {
      $<HTMLInputElement>("callback").value = "";
      displayOAuth();
    }
  }
  function scheduleOAuth(account: string, state: OAuthState) {
    clearTimeout(state.timer);
    if (!state.session || state.cancelling || state.polling || oauthStates.get(account) !== state) return;
    const remaining = state.expiresAt - Date.now();
    if (remaining <= 0) {
      finishOAuth(account, state, expiredMessage);
      return;
    }
    const session = state.session;
    // A manual Claude session is idle until the user submits a callback.
    state.timer = setTimeout(() => {
      if (oauthStates.get(account) !== state || state.session !== session || state.cancelling) return;
      if (state.manual) finishOAuth(account, state, expiredMessage);
      else void pollOAuth(account, session);
    }, state.manual ? remaining : Math.min(1500, remaining));
  }
  async function pollOAuth(account: string, session: string, callback: string | null = null) {
    const state = oauthStates.get(account);
    if (!state || state.session !== session || state.polling || state.cancelling) return;
    state.polling = true;
    clearTimeout(state.timer);
    const current = () => oauthStates.get(account) === state && state.session === session && !state.cancelling;
    try {
      const r = await invoke<any>(state.dedicated ? "provider_login_status" : "oauth_finish",
        state.dedicated ? { session } : { session, callbackUrl: callback });
      if (!current()) return;
      if (r.account && r.account !== account) {
        finishOAuth(account, state, "授权账号不匹配，请重新登录");
      } else if (r.state === "complete") {
        finishOAuth(account, state, "授权成功，凭据已保存；可查询当前账号额度");
        emitAppEvent("aqm-auth-changed", { account });
        if (typeof r.identity_hint === "string" && r.identity_hint) await h.identityHint(account, r.identity_hint);
      } else if (r.state === "error") {
        finishOAuth(account, state, /TIMEOUT|EXPIRED/.test(String(r.error)) ? expiredMessage : "授权失败或已取消，请重新登录");
      } else if (r.callback_received === true) {
        state.manual = false;
        state.status = "已收到浏览器回调，正在完成平台授权";
        if (h.state().account === account) $<HTMLInputElement>("callback").value = "";
      } else state.status = state.manual ? "等待授权：完成浏览器登录后提交回调" : "等待浏览器授权，完成后将自动保存";
    } catch (error) {
      if (!current()) return;
      if (/(OAUTH|PROVIDER_LOGIN)_(SESSION|EXPIRED|CANCELLED)/.test(String(error)))
        finishOAuth(account, state, expiredMessage);
      else state.status = callback ? "手动回调无效或尚未完成，请检查后重试" : "正在等待授权状态，连接异常时可取消并重新登录";
    } finally {
      state.polling = false;
      if (current()) scheduleOAuth(account, state);
      if (h.state().account === account) displayOAuth();
    }
  }
  async function startOAuth() {
    const s = h.state();
    if (!['oauth','provider'].includes(loginKind(s.provider))) throw Error("此平台请导入认证资料");
    if (oauthStates.get(s.account)?.session) { displayOAuth(); return; }
    if (!await confirmReauthorization()) return;
    const dedicated = loginKind(s.provider) === 'provider';
    const profile = dedicated ? null : JSON.parse(input("profile"));
    if (!dedicated && profile.provider !== s.provider) throw Error("OAuth 平台必须与当前账号一致");
    const r = await invoke<any>(dedicated ? 'provider_login_start' : "oauth_start", dedicated ? {utcOffsetMinutes:-new Date().getTimezoneOffset(), account:s.account} : { account:s.account, profile }).catch(error => {
      if (String(error).includes('OAUTH_CLIENT_UNCONFIGURED'))
        throw Error('此平台的 OAuth 客户端尚未配置。请配置客户端后重新启动 ManaPool，或导入已有的认证资料。');
      if (String(error).includes('BROWSER_OPEN')) throw Error('无法打开浏览器，本次授权已停止；请重新尝试授权');
      throw error;
    });
    if (r.user_code) h.message('设备授权码：' + r.user_code);
    const ttl = Number.isFinite(r.expires_in) && r.expires_in > 0 ? r.expires_in : 300;
    const state: OAuthState = {
      session: r.session, dedicated, manual: !!r.manual, expiresAt: Date.now() + ttl * 1000,
      status: r.manual ? "等待浏览器授权后提交手动回调" : "等待浏览器授权，完成后将自动保存",
    };
    oauthStates.set(s.account, state);
    if (h.state().account === s.account) displayOAuth();
    if (state.manual) scheduleOAuth(s.account, state);
    else void pollOAuth(s.account, state.session);
  }
  async function cancelOAuth(account = h.state().account) {
    const state = oauthStates.get(account);
    if (!state?.session || state.cancelling) return;
    state.cancelling = true;
    clearTimeout(state.timer);
    try {
      await invoke(state.dedicated ? "provider_login_cancel" : "oauth_cancel", { session: state.session });
      if (oauthStates.get(account) === state) finishOAuth(account, state, "授权已取消，可重新登录");
    } finally {
      state.cancelling = false;
      if (state.session) scheduleOAuth(account, state);
    }
  }
  const login = action("login", startOAuth);
  const finishLogin = action("finish", async () => {
    const account = h.state().account, state = oauthStates.get(account);
    if (!state?.session) throw Error("请先登录");
    const callback = state.manual ? input("callback").trim() : null;
    if (state.manual && !callback) throw Error("请先填写浏览器授权回调");
    await pollOAuth(account, state.session, callback);
  });
  const cancelLogin = action("cancel", () => cancelOAuth());
  h.oauth.login.onclick = login;
  h.oauth.finish.onclick = finishLogin;
  h.oauth.cancel.onclick = cancelLogin;
  h.oauth.restart.onclick = () => void h.work(async () => { await cancelOAuth(); await startOAuth(); });
  action("options-save", async () => {
    await invoke("credential_options", {
      account: h.state().account,
      options: JSON.parse(input("options")),
    });
    lastSignature = "";
    h.message("账号参数已保存，请重新验证");
  });
  action("auth-status", async () => {
    const s = h.state(), generation = viewGeneration;
    const status = credentialStatus(await invoke("credential_status", { account: s.account }));
    if (viewMatches(s.account, generation)) output("source", status);
  });
  action("transfer", async () => {
    const s = h.state();
    if (!s.path) throw Error("请先连接设备");
    if (!supportsDevice(s.provider)) throw Error("此账号仅支持桌面");
    await h.pushAccount(s.account);
  });
  async function requireQueryFeatures(s = h.state()) {
    if (!supportsDevice(s.provider)) throw Error('此账号仅支持桌面');
    if (!s.path) throw Error("请先连接设备");
    const hello = await request(s.path, { op: "hello" }, s.deviceId);
    if (!s.deviceId || hello.device_id !== s.deviceId || h.state().deviceId !== s.deviceId || h.state().path !== s.path) throw Error("设备连接已变化，请重新核对");
    if (extendedProvider(s.provider) && !hello.capabilities?.extended_providers) throw Error("请先升级至支持扩展平台的固件");
    if (hello.protocol !== 3) throw Error("请使用配套的 0.14 固件");
    if (s.provider === "openai-usage" && !hello.capabilities?.openai_org_usage) throw Error("请先升级至支持 OpenAI 组织查询的固件");
  }
  function bundle() {
    const s = h.state();
    const seconds = Number(input("interval"));
    if (!Number.isInteger(seconds) || seconds < 60 || seconds > 86400)
      throw Error("刷新间隔应为60–86400秒");
    return {
      runtime_abi: 2,
      script: s.provider === "openai-usage" ? scripts[s.provider] : s.script,
      layout: s.layout,
      hosts: s.provider === "openai-usage" ? defaultHosts(s.provider) : allowed(),
      interval_seconds: seconds,
    };
  }
  action("stage", async () => {
    const s = h.state();
    await requireQueryFeatures(s);
    const candidate = bundle();
    if (extendedProvider(s.provider)) {
      const auth = credentialStatus(await invoke("credential_status", {account:s.account}));
      if (!auth.device_hosts?.length) throw Error("请先补全平台授权与路由信息");
      candidate.hosts = auth.device_hosts;
      candidate.script = scripts[s.provider];
    }
    if (!candidate.script.trim() || new TextEncoder().encode(candidate.script).length > 8192 ||
        !candidate.hosts.length || candidate.hosts.length > 8 || candidate.hosts.some(host => !/^(?=.{1,253}$)(?:[a-z0-9-]+\.)+[a-z0-9-]+$/.test(host)))
      throw Error("请检查脚本大小和允许访问的域名");
    if (h.state().account !== s.account || h.state().deviceId !== s.deviceId || h.state().path !== s.path) throw Error("设备或账号已变化，请重试");
    try {
      const accountRevision = await h.syncAccount(s.metadata);
      const old = await request(s.path, {
          op: "record.get",
          id: s.account,
          kind: "candidate",
        }, s.deviceId);
      const r = await request(s.path, {
        op: "record.put",
        id: s.account,
        kind: "candidate",
        revision: old.revision,
        value: candidate,
      }, s.deviceId);
      lastCandidate = {
        id: s.account,
        revision: r.revision,
        accountRevision,
        signature: signature(),
      };
      mark("候选包已暂存 · 尚未设备验证", r);
    } finally {
      // The account may already have changed even when staging the candidate failed.
      emitAppEvent("aqm-sync-preview-retry");
    }
  });
  action("device", async () => {
    const s = h.state();
    await requireQueryFeatures(s);
    if (
      !lastCandidate ||
      lastCandidate.signature !== signature() ||
      lastCandidate.id !== s.account
    )
      throw Error("请先暂存当前候选包");
    const job = await request(s.path, {
      op: "candidate.test",
      id: s.account,
      capture: $<HTMLInputElement>("capture").checked,
    });
    const deadline = Date.now() + 45000;
    let r: any;
    let failedReads = 0;
    while (Date.now() < deadline) {
      await new Promise((resolve) => setTimeout(resolve, 600));
      try {
        r = await request(s.path, { op: "query.result", id: s.account });
        failedReads = 0;
      } catch (error) {
        if (!transientDeviceReadError(error) || ++failedReads > 3) throw error;
        continue;
      }
      if (r.job === job.job && !r.running && !r.pending) break;
    }
    if (r?.job !== job.job || r.running || r.pending)
      throw Error("设备任务尚未完成，可稍后回读");
    const scriptDigest = Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s.script)))).map(b => b.toString(16).padStart(2, "0")).join("");
    const candidateLayout = verifiedCandidateLayout(r, { accountId: s.account, accountRevision: lastCandidate.accountRevision, revision: lastCandidate.revision, job: job.job, scriptDigest, layout: s.layout });
    mark("设备实时 · ESP32 执行查询", r);
    deviceReport = r;
    if (!r.ok) throw Error(r.error ?? "DEVICE_QUERY_FAILED");
    await render(r.data, s);
    await request(s.path, { op: "card.show", id: s.account, candidate: true, card_status_icon: true, card_status_icon_left: true });
    let frame: any;
    for (let i = 0; i < 15; i++) {
      await new Promise((resolve) => setTimeout(resolve, 300));
      try {
        frame = await request(s.path, { op: "card.capture", id: s.account });
        if (frame.job === job.job) break;
      } catch {
        /* Wait for the next LVGL flush. */
      }
    }
    if (frame?.job !== job.job)
      throw Error("查询通过，但尚未取得本次设备显示帧");
    if (frame.layout_revision !== ((lastCandidate.revision | 0x80000000) >>> 0)) throw Error("设备显示帧不属于本次候选布局");
    paint("device-canvas", frame);
    const expected = await invoke<any>("render_card", {
      layout: candidateLayout,
      data: frame.data,
    });
    const a = decode(frame),
      b = decode(expected);
    let different = 0,
      interior = 0;
    if (frame.width !== expected.width || frame.height !== expected.height)
      throw Error("设备显示尺寸不匹配");
    for (let y = 0; y < frame.height; y++)
      for (let x = 0; x < frame.width; x++) {
        const i = y * frame.width + x;
        if (((a[i >> 3] ^ b[i >> 3]) & (128 >> (i % 8))) !== 0) {
          different++;
          // Only the four rounded corners belong to the system card frame.
          // Compare top/bottom/side content too, rather than ignoring an 8px border.
          if ((x >= 8 && x < frame.width - 8) || (y >= 8 && y < frame.height - 8))
            interior++;
        }
      }
    output("evidence", {
      evidence: frame.evidence,
      job: frame.job,
      layout_revision: frame.layout_revision,
      device_sha256: frame.sha256,
      desktop_sha256: expected.sha256,
      different_pixels: different,
      interior_different_pixels: interior,
      note: "仅排除四个8×8系统圆角，其余像素必须一致。证据来自显示驱动帧，不是物理LCD读回。",
    });
    if (interior) throw Error("设备与桌面内部像素有差异，请检查后再启用");
    h.message("设备查询和实际卡片帧取证完成");
  });
  action("activate", async () => {
    try {
      await h.pushAccount(h.state().account);
    } finally {
      emitAppEvent("aqm-sync-preview-retry");
    }
  });
  const readDeviceResult = action("device-read", async () => {
    const s = h.state(), generation = ++viewGeneration;
    const report = await request(s.path, { op: "query.result", id: s.account });
    if (!viewMatches(s.account, generation)) return;
    deviceReport = report;
    mark("设备结果回读 · 请核对获取时间与任务编号", deviceReport, s.account, generation);
    if (deviceReport.ok) {
      // Reading an editor preview must not publish or persist a new quota sample.
      await render(deviceReport.data, h.state(), generation);
    }
  });
  action("device-replay", async () => {
    if (!deviceReport?.evidence)
      throw Error(
        "先勾选脱敏取证并在设备试跑；超出大小或白名单范围不能完整重放",
      );
    const s = h.state(), generation = ++viewGeneration;
    const originalReport = deviceReport;
    const e = originalReport.evidence;
    const r = await invoke<any>("run_query", {
      account: s.account,
      query: {
        script: s.script,
        credentials: e.credentials,
        hosts: allowed(),
        now: e.now,
        replay: e.responses,
      },
    });
    if (!viewMatches(s.account, generation)) return;
    mark("回放设备同次响应 · 字段白名单投影", r, s.account, generation);
    if (!r.ok) throw Error(r.error);
    await render(r.data, s, generation);
    if (!viewMatches(s.account, generation)) return;
    const replayAccount = r.data?.account?.id ?? r.account?.id;
    const deviceAccount = originalReport.data?.account?.id ?? originalReport.account?.id ?? originalReport.id;
    if (replayAccount !== deviceAccount) throw Error("重放结果的账号身份与设备不同");
    const a = queryDataSignature(r.data), b = queryDataSignature(originalReport.data ?? {});
    if (a !== b) throw Error("重放标准字段与设备不同；检查脚本变更或取证投影");
    h.message("同次响应重放的标准字段与设备一致");
  });
  action("pair", async () => {
    const target = h.selectedHidPath();
    if (!target) throw Error("请先在 HID 列表中选择要配对的 USB 设备");
    const r = await request(target, { op: "lan.pair" });
    await invoke("lan_store_pair", { deviceId: r.device_id, key: r.key });
    if (lanCandidates.has(r.device_id)) {
      lanSelect.value = r.device_id;
      updateLanIp();
    }
    h.message("配对密钥已存入系统凭据库，旧管理密钥已撤销");
  });
  let lanDiscovery: Promise<number> | undefined;
  const lanSelect = $<HTMLSelectElement>("lan-list");
  const lanIp = $<HTMLInputElement>("ip");
  const connectionPanel = lanSelect.closest<HTMLElement>('[data-device-panel="connection"]');
  const devicePage = lanSelect.closest<HTMLElement>('[data-page-view="devices"]');
  const canDiscoverLan = () => desktop && !document.hidden && devicePage?.hidden === false && connectionPanel?.hidden === false;
  let lanDiscoveryVisible = false;
  let discoveryGeneration = 0;
  let lanPollTimer: number | undefined;
  const lanCandidates = new Map<string, { host: string; lastSeen: number }>();
  const lanDiscoveryGraceMs = 30_000;
  let discoveredIp = "";
  const updateLanIp = () => {
    const host = lanCandidates.get(lanSelect.value)?.host;
    discoveredIp = host ?? "";
    lanIp.value = discoveredIp;
  };
  function renderLanDevices(list: LanCandidate[]) {
    const now = Date.now();
    for (const { device_id, host } of list) lanCandidates.set(device_id, { host, lastSeen: now });
    for (const [id, { lastSeen }] of lanCandidates) {
      const connected = h.state().path.startsWith(`lan://${id}@`);
      if (!connected && now - lastSeen >= lanDiscoveryGraceMs) lanCandidates.delete(id);
    }
    const entries = [...lanCandidates].sort(([a], [b]) => a.localeCompare(b));
    const selected = lanSelect.value;
    const options = new Map(Array.from(lanSelect.options).map(option => [option.value, option]));
    const placeholder = options.get("")!;
    placeholder.hidden = entries.length > 0;
    entries.forEach(([id, { host }], index) => {
      const label = `${id} · ${host}`;
      const option = options.get(id) ?? new Option(label, id);
      if (option.text !== label) option.text = label;
      if (lanSelect.options[index + 1] !== option) {
        lanSelect.insertBefore(option, lanSelect.options[index + 1] ?? null);
      }
    });
    for (const [id, option] of options) {
      if (id && !lanCandidates.has(id)) option.remove();
    }
    const next = lanCandidates.has(selected) ? selected : entries[0]?.[0] ?? "";
    if (lanSelect.value !== next) lanSelect.value = next;
    const host = lanCandidates.get(next)?.host ?? "";
    if (next !== selected || (host !== discoveredIp && lanIp.value === discoveredIp)) updateLanIp();
    updateLanConnectButton();
  }
  function discoverLan() {
    if (lanDiscovery) return lanDiscovery;
    const generation = discoveryGeneration;
    lanDiscovery = discoverLanDevices().then((list) => {
      if (generation === discoveryGeneration && canDiscoverLan()) renderLanDevices(list);
      return list.length;
    }).finally(() => {
      lanDiscovery = undefined;
      if (generation !== discoveryGeneration && canDiscoverLan()) tickLan();
    });
    return lanDiscovery;
  }
  action("discover", async () => {
    const count = await discoverLan();
    h.message("发现 " + count + " 台；发现信息将在连接时认证");
  });
  const tickLan = () => { void discoverLan().catch(() => { /* Preserve the list when discovery itself fails. */ }); };
  const updateLanVisibility = () => {
    const visible = canDiscoverLan();
    if (lanDiscoveryVisible === visible) return;
    lanDiscoveryVisible = visible;
    discoveryGeneration++;
    if (visible) {
      tickLan();
      lanPollTimer = window.setInterval(tickLan, 2_000);
    } else if (lanPollTimer !== undefined) {
      window.clearInterval(lanPollTimer);
      lanPollTimer = undefined;
    }
  };
  const lanConnected = () => !!lanSelect.value && h.state().path.startsWith(`lan://${lanSelect.value}@`);
  const updateLanConnectButton = () => {
    $("connect").textContent = lanConnected() ? "断开 LAN" : "连接 LAN";
  };
  document.addEventListener("aqm-route-changed", () => queueMicrotask(updateLanVisibility));
  document.addEventListener("visibilitychange", updateLanVisibility);
  updateLanVisibility();
  document.addEventListener("aqm-config", updateLanConnectButton);
  lanSelect.onchange = () => {
    updateLanIp();
    updateLanConnectButton();
  };
  action("connect", async () => {
    if (lanConnected()) {
      await h.disconnect();
      return;
    }
    const id = lanSelect.value;
    const host = lanIp.value.trim();
    if (!id) throw Error("请先选择局域网设备");
    if (!host) throw Error("请输入局域网 IP");
    const path = `lan://${id}@${host}`;
    const previousPath = h.state().path;
    let hello;
    try {
      hello = await request(path, { op: "hello" });
    } catch (error) {
      if (String(error).includes("VAULT_NOT_FOUND_OR_LOCKED"))
        throw Error("无法读取这台设备的管理密钥。请接上 USB，在 HID 区配对后重试。");
      throw error;
    }
    if (h.state().path !== previousPath) throw Error("设备连接已变化，请重试");
    if (hello.device_id !== id || hello.protocol !== 3 || !hello.capabilities?.records) throw Error("设备身份或协议不匹配");
    await h.connect(path, hello);
  });
  function reset() {
    viewGeneration++;
    latestLog=null; exportLog.disabled=true; logText.textContent="尚未查询当前账号"; logText.hidden=true;
    $("log-summary").textContent="查询后可查看分步日志；不包含账号名称、认证、脚本或响应正文。";
    const s = h.state();
    const draft = h.queryOptions(s.account);
    $<HTMLInputElement>("hosts").value = (s.provider === "antigravity" ? antigravityHosts(draft?.hosts) : draft?.hosts) ?? (platformHosts[s.provider] ?? hosts[s.provider] ?? []).join(",");
    $<HTMLInputElement>("interval").value = draft?.interval ?? "300";
    $<HTMLTextAreaElement>("fixtures").value = JSON.stringify(
      fixtures[s.provider] ?? [],
      null,
      2,
    );
    $<HTMLTextAreaElement>("fake").value = JSON.stringify(
      {
        api_key: "fixture-only",
        access_token: "fixture-only",
        project_id: "fixture-project",
        model_id: "example-model",
      },
      null,
      2,
    );
    $<HTMLTextAreaElement>("profile").value = JSON.stringify(
      profiles.find((p) => p.provider === s.provider) ?? {},
      null,
      2,
    );
    output("source", "尚未验证当前账号");
    output("report", "当前账号尚未发起查询");
    output("validity", ""); output("evidence", "");
    $<HTMLInputElement>("callback").value = "";
    for (const id of ["canvas", "device-canvas"]) {
      delete images[id];
      const canvas = $<HTMLCanvasElement>(id); canvas.width = s.layout.width; canvas.height = s.layout.height;
      canvas.style.width = canvas.width * Number(input("zoom")) + "px";
      canvas.style.height = canvas.height * Number(input("zoom")) + "px";
      const context = canvas.getContext("2d")!; context.fillStyle = "white"; context.fillRect(0,0,canvas.width,canvas.height);
    }
    lastSignature = "";
    lastCandidate = null;
    deviceReport = null;
    displayOAuth();
    displayPrepare();
    if (!supportsDevice(s.provider)) output('source', authHint(s.provider) + ' 仅桌面，本轮未适配设备。');
    for (const id of ['transfer','stage','device','activate','device-read']) {
      $<HTMLButtonElement>(id).disabled = !supportsDevice(s.provider);
    }
    $<HTMLTextAreaElement>("options").value = "{}";
  }
  for (const id of ["hosts", "interval"] as const) $(id).addEventListener("input", () => {
    h.saveQueryOptions(h.state().account, { [id]: input(id) });
  });
  document.addEventListener("aqm-account", reset);
  const invalidate = () => {
    if (lastSignature && lastSignature !== signature())
      output("validity", "配置已变化，前次验证结果过期");
  };
  document.addEventListener("input", invalidate);
  document.addEventListener("aqm-config", invalidate);
  reset();
  if (desktop)
    invoke<any[]>("oauth_profiles")
      .then((p) => {
        profiles = p;
        $<HTMLTextAreaElement>("profile").value = JSON.stringify(profiles.find(profile=>profile.provider===h.state().provider)??{},null,2);
      })
      .catch((e) => h.message(String(e), true));
  return {
    refreshQuota,
    readDeviceResult: () => {
      if (supportsDevice(h.state().provider)) readDeviceResult();
    },
    setHostsInput: (value: string) => { $<HTMLInputElement>("hosts").value = value; },
  };
}
