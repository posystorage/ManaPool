import { canRenew, defaultDeployment, deliveryFor } from "./model/providers";
import { effectiveAccount, exclusionKey } from "./delivery";
import { snapshotForDevice, draftFromDevice } from "./account-workspace";
import "./style.css";
import { mountFirmwareUpdate, firmwareUpdateActive } from "./firmware-update";
import { mountWorkbench } from "./workbench";
import { desktopImportActions } from "./desktop-import";
import { queryDesktopQuota } from "./quota-service";
import { mountDeviceWorkspace } from "./device-workspace";
import { mountDesktopShell } from "./ui";
import { renderDesktopView } from "./desktop-view";
import { mountWindowControls } from "./window-controls";
import { mountSync, validDirectory, type AccountSnapshot } from "./sync";
import { deviceAccountValue } from "./sync-state";
import { saveDeviceCards } from "./cards-write";
import { RefreshScheduler, refreshSettings, exclusiveQuery } from "./refresh";
import { mountSettingsPage } from "./settings-page";
import {
  copy,
  providers,
  supportsDevice,
  builtins,
  recommendedCard,
  isLargeLayout,
  isWideLayout,
  materializeTemplate,
  templateSample,
  validateLayout,
  type Layout,
  type Template,
  type Provider,
} from "./model";
import { desktop, discover, discoverLanDevices, request, transientDeviceReadError, type Device } from "./transport";
import { repairStorage } from "./storage-repair";
import { publishQueryMetrics } from "./query-events";
import { emitAppEvent, type DeviceAccountEntry } from "./app-events";
import { HidMonitor, type DeviceHello } from "./hid-monitor";
import { DesktopLink } from "./desktop-link";
import { DeviceConnection } from "./device-connection";
import { resolveDraftLayouts, validateDeviceLayouts, type LayoutMode } from "./device-layouts";
import { deviceDefaultLayout, migrateAntigravityLayout } from "./device-card-defaults";
import { mountWifiSetup } from "./wifi-setup";
import { invoke } from "@tauri-apps/api/core";
import {
  loadLocal,
  loadAccountDrafts,
  saveAccountDrafts,
  accountDraft,
  querySuccessDraft,
  latestRealQuotaTime,
  upgradeBuiltinScript,
  type Account,
  type Metric,
} from "./accounts";
import { framePixels, type PixelFrame } from "./editor-preview";
import { mountCardEditor } from "./card-editor";
import { brandName } from "./overview";
import { inspectCredentials, safeAuthError } from "./auth";
import { scripts, defaultHosts } from "./provider-runtime";
import { antigravityHosts, queryError } from "./provider-config";
import { loginKind, credentialHosts } from './platforms';
import { resolveAccountService, servicePolicy } from './account-service';
import { profileFieldEqual, type ProfileEdit } from './account-profile';
import {
  CredentialBackupPoll, canReclaim, confirmDeviceRemoval, confirmLocalRemoval, reclaimUnavailableReason,
  credentialOwnershipError, credentialStatus, mayHaveDeviceRefresh, type ConfirmRemoval, type CredentialStatus,
} from "./credential-ownership";
import { loadAppearance, mountAppearance } from "./skins/appearance";
import "./skins/palette.css";
import "./skins/shell.css";
import "./skins/surfaces.css";
import "./skins/chooser.css";

let devices: Device[] = [],
  path = "",
  account = "",
  templates: Template[] = [],
  revision: Record<string, number> = {},
  busy = false;
let connectedDeviceId = "";
let presenceDeviceId: string | undefined;
let dualCardsAvailable = false;
let deviceProxyAvailable = false;
let credentialReclaimAvailable = false;
let backupPending = false;
const deviceConnection = new DeviceConnection(new DesktopLink(request), setDeviceConnection);
let accounts: Account[] = desktop ? [] : loadLocal("aqm.accounts", []);
let libraryReady = !desktop;
account = accounts[0]?.id ?? "";
const drafts = loadAccountDrafts();
const profileEdits = new Map<string, ProfileEdit>();
let metrics: Metric[] = [];
let quotaContext: {
  subscription?: { plan?: string };
  now?: number;
  status?: string;
  updated?: string;
  queriedAt?: number;
  source?: "desktop_live" | "replay" | "device" | "desktop_snapshot";
  queryState?: "idle" | "loading" | "success" | "error";
  error?: string;
} = {};
const authStates = new Map<string, CredentialStatus>();
const authReads = new Map<string, Promise<CredentialStatus>>();
function refreshAuth(id = account, force = false): Promise<CredentialStatus> {
  const unavailable: CredentialStatus = { state: "unavailable" };
  if (!desktop || !id) return Promise.resolve(unavailable);
  const pending = authReads.get(id);
  if (pending && !force) return pending;
  const read = invoke("credential_status", { account: id }).then(credentialStatus).catch(() => unavailable).then(status => {
    if (authReads.get(id) !== read) return status;
    authReads.delete(id);
    if (!accounts.some(a => a.id === id)) return status;
    const previous = authStates.get(id);
    authStates.set(id, status);
    if (JSON.stringify(previous) !== JSON.stringify(status)) {
      emitAppEvent("aqm-auth-status", { account: id });
      if (account === id) emitAppEvent("aqm-context");
      if (previous && deliveryStatus(previous) !== deliveryStatus(status)) emitAppEvent("aqm-sync-preview-retry");
    }
    return status;
  });
  authReads.set(id, read);
  return read;
}
function deliveryStatus({ backup_count, backup_revision, ...delivery }: CredentialStatus) {
  return JSON.stringify(delivery);
}
async function readMissingAuth() {
  if (!desktop || !libraryReady) return;
  for (const item of accounts) {
    if (loginKind(item.provider) !== "key" && !authStates.has(item.id) && accounts.some(a => a.id === item.id))
      await refreshAuth(item.id);
  }
}
const credentialBackups = new CredentialBackupPoll({
  target: () => desktop && path && connectedDeviceId && credentialReclaimAvailable
    ? { path, deviceId: connectedDeviceId, generation: deviceConnection.generation }
    : null,
  paused: () => !libraryReady || busy || firmwareUpdateActive() || !!document.querySelector("dialog[open]"),
  accounts: () => accounts.filter(a => supportsDevice(a.provider) && canRenew(a.provider)).map(a => a.id),
  status: refreshAuth,
  sync: async (id, target) => {
    await invoke("credential_sync_backup", { account: id, path: target });
    await refreshAuth(id);
  },
});
function startPendingBackups() {
  if (!backupPending || busy || !libraryReady) return;
  void credentialBackups.idle().then(() => {
    if (!backupPending || busy || !libraryReady) return;
    backupPending = false;
    void credentialBackups.tick();
  });
}
function requestCredentialBackup() {
  backupPending = true;
  startPendingBackups();
}
let metricsReceivedAt = Date.now();
const displayContext = () => ({
  ...quotaContext,
  now:
    quotaContext.source !== "replay"
      ? Math.floor(Date.now() / 1000)
      : quotaContext.now === undefined ? undefined
      : quotaContext.now + Math.floor((Date.now() - metricsReceivedAt) / 1000),
});
const currentAccount = (): Account =>
  accounts.find((a) => a.id === account) ?? {
    id: "",
    provider: "deepseek",
    account_name: "",
    remark: "",
    enabled: false,
  };
const provider = () => currentAccount().provider;
function persistDraft(companion?: Layout) {
  if (!account) return;
  const { layout, mode: layoutMode } = cardEditor;
  const cardLayouts = { ...drafts[account]?.cardLayouts };
  function setCard(mode: LayoutMode, value: Layout) {
    if (JSON.stringify(value) === JSON.stringify(deviceDefaultLayout(provider(), mode === "stack"))) delete cardLayouts[mode];
    else cardLayouts[mode] = copy(value);
  }
  setCard(layoutMode, layout);
  if (companion) setCard(layoutMode === "side" ? "stack" : "side", companion);
  drafts[account] = {
    ...drafts[account],
    layout: copy(layout),
    cardLayouts,
    // The active layout is an explicit v3 projection, even when it matches
    // the default. Only legacy drafts use query-driven layout regeneration.
    autoLayout: false,
    autoLayoutTemplate: undefined,
    script: $<HTMLTextAreaElement>("#script").value,
    metrics: copy(metrics),
    ...quotaContext,
  };
  saveAccountDrafts(drafts);
}
function persistAccounts() {
  localStorage.setItem("aqm.accounts", JSON.stringify(accounts));
}
let queryRuntime = false;
const root = document.querySelector<HTMLDivElement>("#app")!;
const appearance = loadAppearance();
document.documentElement.dataset.skin = appearance.skin;
renderDesktopView(root);
mountWindowControls(error => message(error, true));
const $ = <T extends HTMLElement = HTMLElement>(s: string) =>
  root.querySelector<T>(s)!;
function updateProfileState(feedback = "", error = false) {
  const dirty = !!account && profileEdits.has(account);
  $<HTMLButtonElement>("#save-account").disabled = !dirty;
  $<HTMLButtonElement>("#cancel-account-edit").disabled = !dirty;
  const status = $("#account-profile-status");
  status.textContent = feedback || (dirty ? "未保存 · 切换页面或账号保留编辑" : "");
  status.classList.toggle("error", error);
}
function renderProfileFields(feedback?: string) {
  const saved = currentAccount();
  const profile = { ...saved, ...profileEdits.get(saved.id) };
  $<HTMLInputElement>("#account-name").value = profile.account_name;
  $<HTMLInputElement>("#account-remark").value = profile.remark;
  $<HTMLInputElement>("#account-enabled").checked = profile.enabled;
  $<HTMLInputElement>("#account-hide-name-on-device").checked = profile.hide_name_on_device === true;
  $("#account-privacy-field").hidden = !saved.id || !supportsDevice(saved.provider);
  $("#account-enabled-help").textContent = supportsDevice(saved.provider)
    ? "保存停用状态后，桌面暂停自动查询，仍可手动刷新。下发后，设备暂停查询和显示此账号。"
    : "保存停用状态后，桌面暂停自动查询，仍可手动刷新。";
  updateProfileState(feedback);
}
for (const [selector, field] of [
  ["#account-name", "account_name"], ["#account-remark", "remark"], ["#account-enabled", "enabled"],
  ["#account-hide-name-on-device", "hide_name_on_device"],
] as const) {
  const input = $<HTMLInputElement>(selector);
  input.addEventListener("input", () => {
    if (!account) return;
    const value = input.type === "checkbox" ? input.checked : input.value;
    const saved = currentAccount()[field];
    const edit = { ...profileEdits.get(account), [field]: value };
    if (profileFieldEqual(field, value, saved)) delete edit[field];
    if (Object.keys(edit).length) profileEdits.set(account, edit);
    else profileEdits.delete(account);
    updateProfileState();
    emitAppEvent("aqm-sync-inputs");
  });
}
const cardEditor = mountCardEditor(root, {
  initialLayout: recommendedCard("deepseek", []),
  native: desktop,
  account: currentAccount,
  metrics: () => metrics,
  displayContext,
  draftLayouts: () => resolveDraftLayouts(provider(), drafts[account] ?? {}),
  renderCard: (layout, data) => invoke<PixelFrame>("render_card", { layout, data }),
  persist: persistDraft,
  customized: () => emitAppEvent("aqm-config"),
  message,
});
let messageTimer: ReturnType<typeof setTimeout> | undefined;
function message(s: string, error = false) {
  clearTimeout(messageTimer);
  if (s) messageTimer = setTimeout(() => { $("#message").textContent = ""; }, error ? 12000 : 6000);
  $("#message").textContent = s;
  $("#message").classList.toggle("error", error);
}
document.addEventListener("aqm-route-changed", () => message(""));
if (desktop) {
  $("#project-link").onclick = event => {
    event.preventDefault();
    void invoke("open_project_repository").catch(() => message("无法打开浏览器，请复制项目地址。", true));
  };
}
async function work(fn: () => Promise<void>) {
  if (busy) return;
  busy = true;
  root.classList.add("busy");
  root.inert = true;
  const target = account;
  try {
    await credentialBackups.idle();
    await fn();
  } catch (e) {
    if (account === target)
      message(e instanceof Error ? e.message : String(e), true);
  } finally {
    busy = false;
    root.inert = false;
    root.classList.remove("busy");
    startPendingBackups();
  }
}
function ask(title: string, initial = ""): Promise<string | null> {
  return new Promise((resolve) => {
    const d = document.createElement("dialog");
    const form = document.createElement("form");
    form.method = "dialog";
    const label = document.createElement("label");
    label.textContent = title;
    const input = document.createElement("input");
    input.value = initial;
    label.append(input);
    const cancel = document.createElement("button");
    cancel.textContent = "取消";
    cancel.type = "button";
    cancel.onclick = () => d.close("cancel");
    const ok = document.createElement("button");
    ok.textContent = "确定";
    ok.value = "ok";
    form.append(label, cancel, ok);
    d.append(form);
    document.body.append(d);
    d.onclose = () => {
      const value = d.returnValue === "ok" ? input.value : null;
      d.remove();
      resolve(value);
    };
    d.showModal();
    input.focus();
  });
}
const confirmRemoval: ConfirmRemoval = (title, description, actions) => new Promise(resolve => {
  const dialog = document.createElement("dialog");
  dialog.className = "removal-confirmation";
  const heading = document.createElement("h2");
  heading.id = "removal-confirmation-title";
  heading.textContent = title;
  dialog.setAttribute("aria-labelledby", heading.id);
  const body = document.createElement("p");
  body.textContent = description;
  const toolbar = document.createElement("div");
  toolbar.className = "toolbar";
  for (const action of actions) {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = action.label;
    button.autofocus = action.choice === "cancel";
    if (action.danger) button.classList.add("danger");
    button.onclick = () => dialog.close(action.choice);
    toolbar.append(button);
  }
  dialog.append(heading, body, toolbar);
  document.body.append(dialog);
  dialog.onclose = () => {
    const choice = actions.find(action => action.choice === dialog.returnValue)?.choice ?? "cancel";
    dialog.remove();
    resolve(choice);
  };
  dialog.showModal();
});
function templateTitle(template: Template) {
  const prefix = (template.provider ?? provider()) + " ·";
  return template.name.startsWith(prefix) ? brandName(template.provider ?? provider()) + template.name.slice(prefix.length - 2) : template.name;
}
function templateOptions() {
  const s = $<HTMLSelectElement>("#templates");
  s.replaceChildren();
  for (const t of [...builtins, ...templates].filter(
    (t) => t.provider === provider(),
  )) {
    const o = new Option(templateTitle(t), t.id);
    s.add(o);
  }
}
function selectAccount(id: string) {
  if (busy || id === account || !accounts.some(a => a.id === id)) return;
  account = id;
  pathChangedAccount();
}
let displayedAccount = "", accountGeneration = 0;
function pathChangedAccount(mode = cardEditor.mode) {
  if (displayedAccount !== account) {
    displayedAccount = account;
    ++accountGeneration;
  }
  cardEditor.invalidatePreview();
  message("");
  root.classList.toggle("empty-library", !account);
  emitAppEvent("aqm-account-changing");
  const draft = accountDraft(drafts, currentAccount(), scripts[provider()]);
  cardEditor.replaceLayout(resolveDraftLayouts(currentAccount().provider, draft)[mode], mode);
  if (account) {
    const migrated = JSON.stringify(drafts[account]) !== JSON.stringify(draft);
    drafts[account] = draft;
    if (migrated) saveAccountDrafts(drafts);
  }
  metrics = draft.metrics ?? [];
  quotaContext = {
    subscription: draft.subscription,
    now: draft.now,
    status: draft.status,
    updated: draft.updated,
    queriedAt: draft.queriedAt,
    source: draft.source,
    queryState: draft.queryState,
    error: draft.error,
  };
  metricsReceivedAt = Date.now();
  $("#title").textContent = currentAccount().remark || currentAccount().account_name || "未命名账号";
  if (!authStates.has(account)) void refreshAuth();
  renderProfileFields();
  const keyProvider = loginKind(provider()) === "key";
  $("#api-key-auth").hidden = !keyProvider;
  const policy = servicePolicy(provider());
  $("#api-key-label").textContent = `${brandName(provider())} API Key`;
  $("#api-base-url-field").hidden = !["optional", "required"].includes(policy.kind);
  $("#api-base-url-label").textContent = policy.kind === "required" ? "HTTPS 服务地址（必填）" : "HTTPS 服务地址（可选）";
  $("#api-region-field").hidden = policy.kind !== "official-choice";
  $("#api-service-help").textContent = policy.description;
  $("#oauth-auth").hidden = keyProvider;
  $<HTMLInputElement>("#api-base-url").value =
    draft.baseUrl ||
    (provider() === "deepseek"
      ? "https://api.deepseek.com"
      : draft.hosts?.split(",").length === 1
        ? "https://" + draft.hosts
        : "");
  if (policy.kind === "official-choice") {
    $<HTMLSelectElement>("#api-region").value = draft.baseUrl || ($<HTMLInputElement>("#api-base-url").value === "https://api.z.ai" ? "https://api.z.ai" : policy.defaultUrl!);
  }
  updateDeviceRefreshButton();
  $<HTMLInputElement>("#api-key").value = "";
  $<HTMLTextAreaElement>("#credentials").value = "";
  $("#auth-json-status").textContent = "请输入认证 JSON 后校验并导入";
  $<HTMLButtonElement>("#import-auth-json").disabled = true;
  $<HTMLButtonElement>("#auth-test-now").disabled = true;
  $<HTMLTextAreaElement>("#script").value = draft.script;
  templateOptions();
  cardEditor.draw();
  emitAppEvent("aqm-account");
}

function storedTemplates(value: unknown): Template[] {
  if (!Array.isArray(value)) throw new Error("模板库格式错误");
  return value.filter((t: Template) => {
    if (t?.layout?.schema !== "aqm.card/v3" || !isLargeLayout(t.layout) || !providers.includes(t.provider as Provider)) return false;
    try {
      validateLayout(t.layout);
      return true;
    } catch {
      return false;
    }
  }).map((template: Template) => template.provider === "antigravity"
    ? { ...template, layout: migrateAntigravityLayout(template.layout) }
    : template);
}
async function saveAccount(a: Account) {
  for (const value of [a.account_name, a.remark])
    if (new TextEncoder().encode(value).length > 192)
      throw Error("账号名称与备注各最多 192 UTF-8 字节");
  const saved = desktop
    ? await invoke<Account>("account_save", { account: a })
    : a;
  accounts = accounts.map((x) => (x.id === saved.id ? saved : x));
  if (!accounts.some((x) => x.id === saved.id)) accounts.push(saved);
  persistAccounts();
}
function forDevice(a: Account) {
  return effectiveAccount({...a, deploy_enabled:a.deploy_enabled ?? defaultDeployment(a.provider)}, connectedDeviceId);
}
function autoShareSnapshot(metadata: Account) {
  if (!path || !connectedDeviceId || deliveryFor(metadata.provider, drafts[metadata.id]?.delivery) !== 'snapshot') return;
  void syncOperations.refreshSnapshot(snapshotForDevice(forDevice(metadata), drafts));
}
async function syncAccount(target = currentAccount()) {
  if (!forDevice(target).deploy_enabled) throw Error('请先勾选此账号，允许下发到这台设备');
  if (deliveryFor(target.provider, drafts[target.id]?.delivery) === 'snapshot') throw Error('当前仅同步快照，请使用账号下发入口');
  if (!supportsDevice(target.provider)) throw Error('仅桌面，本轮未适配设备');
  const destination = path, deviceId = connectedDeviceId;
  if (!destination || !deviceId) throw Error("请先连接设备");
  const hello = target.hide_name_on_device ? await request(destination, { op: "hello" }, deviceId) : undefined;
  const value = deviceAccountValue(target, hello?.capabilities?.account_display_privacy === true);
  const result = await request(destination, { op: "account.list" }, deviceId);
  const old = result.accounts.find((a: any) => a.id === target.id);
  if (path !== destination || deviceId !== connectedDeviceId) throw Error("目标连接已改变，未执行");
  const saved = await request(destination, {
    op: "account.put",
    id: target.id,
    revision: old?.revision ?? 0,
    value,
  }, deviceId);
  return saved.revision as number;
}
$("#save-account").onclick = () =>
  work(async () => {
    const saved = currentAccount();
    const edit = profileEdits.get(saved.id);
    if (!edit) return;
    updateProfileState("正在保存账号资料…");
    try {
      await saveAccount({
        ...saved,
        ...edit,
        account_name: (edit.account_name ?? saved.account_name).trim(),
        remark: (edit.remark ?? saved.remark).trim(),
      });
    } catch (error) {
      const reason = error instanceof Error ? error.message : String(error);
      updateProfileState(`保存失败 · ${reason}。编辑已保留`, true);
      return;
    }
    profileEdits.delete(saved.id);
    renderProfileFields("账号资料已保存");
    emitAppEvent("aqm-library");
    emitAppEvent("aqm-config");
    cardEditor.schedulePreview();
  });
$("#cancel-account-edit").onclick = () => {
  profileEdits.delete(account);
  renderProfileFields("已取消账号资料编辑");
  emitAppEvent("aqm-sync-inputs");
};
$("#delete-account").onclick = () =>
  work(async () => {
    const target = currentAccount();
    if (!target.id || !await confirmLocalRemoval(confirmRemoval, target.remark || target.account_name || "当前账号")) return;
    if (desktop) await invoke("account_delete", { id: target.id });
    delete drafts[target.id];
    cardEditor.forget(target.id);
    profileEdits.delete(target.id);
    authStates.delete(target.id);
    authReads.delete(target.id);
    accounts = accounts.filter((a) => a.id !== target.id);
    persistAccounts();
    saveAccountDrafts(drafts);
    if (account === target.id) {
      account = accounts[0]?.id ?? "";
      pathChangedAccount();
    } else emitAppEvent("aqm-library");
    message("本地账号已删除");
  });
$("#remove-device-account").onclick = () =>
  work(async () => {
    const target = currentAccount();
    const connection = { path, deviceId: connectedDeviceId, generation: deviceConnection.generation };
    const requireSameDevice = () => {
      if (!connection.path || !connection.deviceId) throw Error("请先连接要移除账号的设备");
      if (connection.generation !== deviceConnection.generation) throw Error("连接设备已变化，请重新确认");
    };
    if (!target.id) return;
    requireSameDevice();
    const list = await request(connection.path, { op: "account.list" }, connection.deviceId) as { accounts: (Account & { revision: number })[] };
    requireSameDevice();
    if (!validDirectory(list?.accounts)) throw Error("ACCOUNT_LIST_SCHEMA");
    const deviceAccount = list.accounts.find(remote => remote.id === target.id);
    if (!deviceAccount) {
      message("设备没有此账号");
      return;
    }
    if (!Number.isSafeInteger(deviceAccount.revision) || deviceAccount.revision < 1)
      throw Error("无法确认设备账号修订，请重新连接");
    const oauth = canRenew(target.provider);
    const [status, remote] = await Promise.all([
      refreshAuth(target.id),
      oauth ? request(connection.path, { op: "record.get", id: target.id, kind: "credentials" }, connection.deviceId).catch(() => undefined) : undefined,
    ]);
    requireSameDevice();
    if (typeof remote?.device_id === "string" && remote.device_id !== connection.deviceId)
      throw Error("连接设备已变化，请重新确认");
    const mayHoldRefresh = mayHaveDeviceRefresh(oauth, status, connection.deviceId, remote);
    const decision = await confirmDeviceRemoval(
      confirmRemoval, target.remark || target.account_name || "当前账号",
      mayHoldRefresh, credentialReclaimAvailable && canReclaim(status, connection.deviceId),
      reclaimUnavailableReason(status, connection.deviceId, credentialReclaimAvailable),
    );
    if (!decision) return;
    requireSameDevice();
    try {
      await invoke("credential_delete_device", {
        account: target.id, path: connection.path, reclaim: decision.reclaim,
        deviceId: connection.deviceId, accountRevision: deviceAccount.revision,
      });
    } catch (error) {
      throw Error((decision.reclaim ? "取回并移除未完成。" : "未确认设备账号已移除。") + credentialOwnershipError(error));
    } finally {
      await refreshAuth(target.id);
    }
    localStorage.setItem(exclusionKey(connection.deviceId, target.id), "1");
    requireSameDevice();
    emitAppEvent("aqm-library");
    emitAppEvent("aqm-config");
    emitAppEvent("aqm-device-accounts", {
      records: list.accounts.filter((remote: Account) => remote.id !== target.id),
    });
    message(decision.reclaim ? "已取回续期凭据并移除设备账号，桌面负责续期" : "账号已从设备移除，本地卡片保留");
  });
async function verifyAndReplace(target: Account, credentials: Record<string, unknown>, fromJson: boolean) {
  if (!desktop || !target.id) throw Error("请先在桌面应用选择账号");
  const policy = servicePolicy(target.provider);
  const override = fromJson && typeof credentials.base_url === "string" && credentials.base_url.trim() ? "" :
    policy.kind === "official-choice" ? $<HTMLSelectElement>("#api-region").value :
    policy.kind === "managed" ? "" : $<HTMLInputElement>("#api-base-url").value;
  const service = resolveAccountService(target.provider, override, credentials);
  const hosts = credentialHosts(target.provider, service.credentials, service.hosts ?? defaultHosts(target.provider));
  const previous = drafts[target.id]?.baseUrl;
  if (service.baseUrl && previous && new URL(service.baseUrl).origin !== new URL(previous).origin &&
      !window.confirm(`即将用本次提供的密钥验证 ${new URL(service.baseUrl).origin}。该地址与原服务不同，确认更换？`)) return false;
  const query = {script: scripts[target.provider], credentials: {}, hosts, now: null, replay: null};
  message("正在验证新认证，验证成功后才替换当前凭据…");
  let result;
  try {
    result = await exclusiveQuery(() => invoke<any>("credential_import", {
      account: target.id, credentials: service.credentials, query,
    }));
  } catch (error) {
    if (String(error).includes("IMPORT_QUERY_FAILED")) throw Error("新认证未通过额度查询，原凭据和服务配置已保留");
    throw Error(safeAuthError(error));
  }
  if (!result?.report?.ok || !result.report.data) throw Error("未收到新认证验证结果，请重新核对");
  const draft = drafts[target.id];
  if (!draft || !accounts.some(a => a.id === target.id)) return false;
  drafts[target.id] = { ...draft, baseUrl: service.baseUrl, hosts: hosts.join(",") };
  saveAccountDrafts(drafts);
  if (account === target.id) {
    workbench.setHostsInput(hosts.join(","));
    if (policy.kind === "official-choice") $<HTMLSelectElement>("#api-region").value = service.baseUrl;
    else $<HTMLInputElement>("#api-base-url").value = service.baseUrl;
  }
  emitAppEvent("aqm-auth-changed", { account: target.id });
  publishQueryMetrics(target.id, result.report, "desktop_live", Math.floor(Date.now() / 1000));
  emitAppEvent("aqm-config");
  message("验证通过，已更新凭据和服务配置");
  return true;
}
$("#import-api-key").onclick = () =>
  work(async () => {
    const input = $<HTMLInputElement>("#api-key");
    const target = currentAccount(), original = input.value;
    if (!original.trim()) throw Error("请输入 API Key");
    if (await verifyAndReplace(target, {api_key: original.trim()}, false) && account === target.id && input.value === original)
      input.value = "";
  });
let authValidationTimer: ReturnType<typeof setTimeout>;
function inspectAuthInput() {
  const result = inspectCredentials(
    $<HTMLTextAreaElement>("#credentials").value,
    provider(),
  );
  $("#auth-json-status").textContent = result.message;
  $("#auth-json-status").classList.toggle("error", !result.ok);
  $<HTMLButtonElement>("#import-auth-json").disabled = !result.ok || busy;
  return result;
}
$("#credentials").addEventListener("input", () => {
  clearTimeout(authValidationTimer);
  $<HTMLButtonElement>("#import-auth-json").disabled = true;
  authValidationTimer = setTimeout(inspectAuthInput, 200);
});
$("#import-auth-json").onclick = () => {
  const target = currentAccount(),
    input = $<HTMLTextAreaElement>("#credentials"),
    original = input.value;
  const inspected = inspectCredentials(original, target.provider);
  if (!inspected.ok) {
    inspectAuthInput();
    return;
  }
  void work(async () => {
    $<HTMLButtonElement>("#import-auth-json").disabled = true;
    try {
      if (!await verifyAndReplace(target, inspected.credentials!, true) || account !== target.id) return;
      const status = await refreshAuth(target.id);
      if (input.value === original) input.value = "";
      $("#auth-json-status").textContent =
        "已导入当前账号的系统凭据库 · " +
        (status.owner === "desktop" ? "桌面可查询" : "已保存") +
        " · 输入已清空";
      $("#auth-json-status").classList.remove("error");
      $<HTMLButtonElement>("#auth-test-now").disabled = false;
      message("认证已导入，可立即查询额度");
    } catch (error) {
      if (account === target.id) {
        $("#auth-json-status").textContent = error instanceof Error ? error.message : safeAuthError(error);
        $("#auth-json-status").classList.add("error");
      }
    } finally {
      if (account === target.id)
        $<HTMLButtonElement>("#import-auth-json").disabled =
          !inspectCredentials(input.value, target.provider).ok;
    }
  });
};
document.addEventListener("aqm-metrics", event => {
  const id = event.detail.account;
  if (!accounts.some(a => a.id === id)) return;
  const metadata = accounts.find(a => a.id === id)!;
  const previous = accountDraft(drafts, metadata, scripts[metadata.provider]);
  const next = querySuccessDraft(previous, event.detail);
  if (previous === next) {
    if (event.detail.source !== "replay") {
      message("收到更早或未标注时间的查询结果，保留已有额度");
      if (previous.queryState === "loading") {
        emitAppEvent("aqm-query-state", { account: id, state: "success" });
      }
    }
    return;
  }
  drafts[id] = next;
  saveAccountDrafts(drafts);
  if (next.source === 'desktop_live') {
    autoShareSnapshot(metadata);
    void refreshAuth(id);
  }
  if (deliveryFor(metadata.provider, next.delivery) === "snapshot") emitAppEvent("aqm-sync-inputs");
  if (event.detail.account !== account) return;
  metrics = event.detail.metrics ?? [];
  quotaContext = {
    subscription: event.detail.data?.subscription,
    now: event.detail.data?.now,
    status: event.detail.data?.status,
    updated: event.detail.data?.updated,
    queriedAt: event.detail.queriedAt,
    source: event.detail.source,
    queryState: "success",
    error: undefined,
  };
  metricsReceivedAt = Date.now();
  cardEditor.refreshData();
});

document.addEventListener("aqm-query-state", event => {
  const { account: id, state, error } = event.detail;
  if (!accounts.some(a => a.id === id)) return;
  if (drafts[id]) { drafts[id] = { ...drafts[id], queryState: state, error }; }
  if (id === account) {
    quotaContext.queryState = state;
    quotaContext.error = error;
    emitAppEvent("aqm-context");
  }
  saveAccountDrafts(drafts);
});
document.addEventListener("aqm-auth-changed", event => {
  void refreshAuth(event.detail?.account ?? account, true);
  requestCredentialBackup();
});
document.addEventListener("aqm-identity", event => {
  const a = accounts.find((a) => a.id === event.detail.account);
  if (!a) return;
  a.account_name = event.detail.identity;
  persistAccounts();
  if (a.id === account) pathChangedAccount();
  else emitAppEvent("aqm-library");
});
document.addEventListener("aqm-library", readMissingAuth);
document.addEventListener("aqm-account", readMissingAuth);
$<HTMLTextAreaElement>("#script").addEventListener("input", () => {
  persistDraft();
  emitAppEvent("aqm-sync-inputs");
});
$("#update-builtin-script").onclick = () => {
  const input = $<HTMLTextAreaElement>("#script");
  drafts[account] = {
    ...drafts[account],
    scriptBackups: [
      ...(drafts[account]?.scriptBackups ?? []),
      input.value,
    ].slice(-5),
  };
  input.value = scripts[provider()];
  persistDraft();
  emitAppEvent("aqm-config");
  message("已恢复最新内置脚本，原脚本已在本地备份；请重新验证");
};
$("#restore-script-backup").onclick = () => {
  const backups = drafts[account]?.scriptBackups;
  if (!backups?.length) {
    message("当前账号没有脚本备份");
    return;
  }
  $<HTMLTextAreaElement>("#script").value = backups.pop()!;
  persistDraft();
  emitAppEvent("aqm-config");
  message("已恢复上次脚本，请重新验证");
};
setInterval(() => {
  emitAppEvent("aqm-context");
  if (account && cardEditor.hasCountdown()) cardEditor.schedulePreview();
}, 60000);
async function hidHello(next: string, probe = false): Promise<DeviceHello> {
  const hello = await request(next, { op: "hello" }, undefined, probe);
  if (hello.protocol !== 3 || !hello.capabilities?.records || !hello.device_id)
    throw new Error("设备协议不兼容");
  return hello;
}
function setDeviceConnection(next: string, hello?: DeviceHello) {
  path = next;
  connectedDeviceId = hello?.device_id ?? "";
  if (connectedDeviceId && next.startsWith(`lan://${connectedDeviceId}@`)) {
    localStorage.setItem("aqm.last-lan-device", connectedDeviceId);
    localStorage.setItem("aqm.last-lan-path", next);
  }
  presenceDeviceId = next ? connectedDeviceId : undefined;
  dualCardsAvailable = next !== "" && hello?.capabilities?.dual_card_layout === true && hello.capabilities.card_metric_visibility === true;
  deviceProxyAvailable = next !== "" && hello?.capabilities?.query_proxy === true;
  credentialReclaimAvailable = hello?.capabilities?.credential_reclaim === true && hello?.capabilities?.credential_backup === true;
  revision = {};
  queryRuntime = hello?.capabilities?.query_runtime === true;
  resetDeviceQueryTargets();
  updateDeviceRefreshButton();
  $("#device-status").textContent = hello ? JSON.stringify(hello, null, 2) : "USB 设备已断开，等待重新连接。";
  const select = $<HTMLSelectElement>("#devices");
  if (devices.some((device) => device.path === next)) select.value = next;
  updateHidConnectButton();
  emitAppEvent("aqm-config");
  if (credentialReclaimAvailable) requestCredentialBackup();
}
function updateHidConnectButton() {
  const selectedPath = $<HTMLSelectElement>("#devices").value;
  $("#connect").textContent = selectedPath && selectedPath === path ? "断开设备" : "连接设备";
}
async function disconnectDevice() {
  await deviceConnection.disconnect(true);
}
async function findHidDevices() {
  const list = await discover();
  return list.sort((a, b) => a.serial.localeCompare(b.serial) || a.path.localeCompare(b.path));
}
function renderHidDevices(list: Device[]) {
  if (list.length === devices.length && list.every((device, i) =>
    device.path === devices[i].path && device.serial === devices[i].serial && device.name === devices[i].name
  )) return;
  const select = $<HTMLSelectElement>("#devices");
  const selectedPath = select.value;
  devices = list;
  select.replaceChildren(new Option(devices.length ? "选择 USB 设备" : "等待 USB 设备", ""));
  for (const device of devices) {
    select.add(new Option(device.serial ? device.name + " · " + device.serial : device.name, device.path));
  }
  const wanted = devices.some((device) => device.path === selectedPath) ? selectedPath : path;
  if (devices.some((device) => device.path === wanted)) select.value = wanted;
  updateHidConnectButton();
}
async function connectHid(next: string, hello: DeviceHello) {
  await deviceConnection.connect(next, hello);
}
const hidMonitor = new HidMonitor({
  target: () => ({ path, generation: deviceConnection.generation, deviceId: connectedDeviceId, presenceDeviceId }),
  paused: () => busy,
  wirePaused: () => firmwareUpdateActive(),
  autoConnect: () => deviceConnection.autoConnect,
  discover: findHidDevices,
  discoverLan: discoverLanDevices,
  preferredLanId: () => localStorage.getItem("aqm.last-lan-device"),
  preferredLanPath: () => localStorage.getItem("aqm.last-lan-path"),
  hello: hidHello,
  presence: async (target, deviceId) => {
    await deviceConnection.link.presence(target, deviceId);
  },
  devices: renderHidDevices,
  connect: connectHid,
  disconnect: () => {
    void deviceConnection.disconnect(false);
  },
});
$("#scan").onclick = () =>
  work(async () => {
    if (!desktop) {
      message("浏览器模式需要通过 Tauri 桌面应用管理 USB 设备");
      return;
    }
    const list = await findHidDevices();
    renderHidDevices(list);
    message(list.length ? "发现 " + list.length + " 台 USB 设备" : "正在等待 USB 设备");
  });
$("#connect").onclick = () =>
  work(async () => {
    if (firmwareUpdateActive()) throw new Error("固件升级期间无法切换设备");
    const next = $<HTMLSelectElement>("#devices").value;
    if (!next) throw new Error("请在列表中选择 USB 设备");
    if (next === path) {
      await disconnectDevice();
      return;
    }
    const expectedGeneration = deviceConnection.generation;
    const hello = await hidHello(next);
    if (expectedGeneration !== deviceConnection.generation) throw Error("设备连接已变化，请重试");
    await connectHid(next, hello);
  });
$<HTMLSelectElement>("#devices").onchange = updateHidConnectButton;
$("#status").onclick = () =>
  work(async () => {
    const status = await request(path, { op: "status" });
    const fields = [
      ["Flash 物理容量", status.flash_physical_bytes],
      ["/cfg 分区", status.cfg_partition_bytes],
      ["文件系统总量", status.cfg_total_bytes],
      ["可用空间", status.cfg_free_bytes],
    ] as const;
    const capacity = fields.filter(([, bytes]) => typeof bytes === "number")
      .map(([label, bytes]) => `${label} ${(bytes / 1048576).toLocaleString("zh-CN", { maximumFractionDigits: 3 })} MiB`);
    $("#device-status").textContent = [...capacity, JSON.stringify(status, null, 2)].join("\n");
  });
let deviceRefreshSequence = 0;
let deviceQuerySelection = "";
let deviceQueryGeneration = 0;
let deviceQueryRead = 0;
let deviceQueryRecords: DeviceAccountEntry[] | undefined;
let deviceQueryReadError = "";

function resetDeviceQueryTargets() {
  ++deviceQueryRead;
  ++deviceQueryGeneration;
  deviceQuerySelection = "";
  deviceQueryRecords = undefined;
  deviceQueryReadError = "";
  clearDeviceQueryStatus();
  if (path && !firmwareUpdateActive()) void loadDeviceQueryTargets();
}

async function loadDeviceQueryTargets() {
  if (!path || firmwareUpdateActive()) return;
  const target = path, generation = deviceConnection.generation, read = ++deviceQueryRead;
  deviceQueryReadError = "";
  updateDeviceRefreshButton();
  try {
    const result = await request(target, { op: "account.list" }, connectedDeviceId);
    if (path !== target || deviceConnection.generation !== generation || read !== deviceQueryRead || firmwareUpdateActive()) return;
    if (!validDirectory(result?.accounts)) throw Error("ACCOUNT_LIST_SCHEMA");
    const first = !deviceQueryRecords;
    const records: DeviceAccountEntry[] = result.accounts;
    emitAppEvent("aqm-device-accounts", { records });
    if (first) for (const a of accounts) {
      if (records.some(r => r.id === a.id && r.snapshot_only && r.provider === a.provider)) autoShareSnapshot(a);
    }
  } catch (error) {
    if (path !== target || deviceConnection.generation !== generation || read !== deviceQueryRead || firmwareUpdateActive()) return;
    deviceQueryRecords = undefined;
    deviceQueryReadError = error instanceof Error && error.message === "RECORD_CORRUPT"
      ? "设备账号目录不完整。请先恢复账号元数据，再重新读取。"
      : "无法读取设备账号，请重试";
    updateDeviceRefreshButton();
  }
}

function updateDeviceRefreshButton() {
  const select = $<HTMLSelectElement>("#device-query-account");
  const records = deviceQueryRecords ?? [];
  const remoteIds = new Set(records.map(item => item.id));
  const localOnly = accounts.filter(item => supportsDevice(item.provider) && !remoteIds.has(item.id));
  select.replaceChildren();
  const name = (item: { id: string; account_name?: string; remark?: string; provider?: string }) =>
    [item.provider, item.remark || item.account_name || item.id].filter(Boolean).join(" · ");
  if (!path || !deviceQueryRecords) select.add(new Option(!path ? "请先连接设备" : deviceQueryReadError ? "读取设备账号失败" : "正在读取设备账号…", ""));
  else {
    if (!records.length && !localOnly.length) select.add(new Option("没有可查询的账号", ""));
    for (const item of records) select.add(new Option(`${name(item)} · ${item.snapshot_only ? '电脑快照' : '设备已有'}`, item.id));
    for (const item of localOnly) select.add(new Option(`${name(item)} · 尚未下发`, item.id));
  }
  if (!deviceQuerySelection && deviceQueryRecords) deviceQuerySelection = records[0]?.id ?? localOnly[0]?.id ?? "";
  if (deviceQuerySelection && !records.some(item => item.id === deviceQuerySelection) && !localOnly.some(item => item.id === deviceQuerySelection)) {
    deviceQuerySelection = records[0]?.id ?? localOnly[0]?.id ?? "";
    ++deviceQueryGeneration;
    clearDeviceQueryStatus();
  }
  select.value = deviceQuerySelection;
  const onDevice = remoteIds.has(deviceQuerySelection);
  const ota = firmwareUpdateActive();
  const chosen = records.find(item => item.id === deviceQuerySelection);
  const overview = records.find(item => item.id === account && (!item.provider || item.provider === provider()));
  const overviewButton = $<HTMLButtonElement>("#overview-device-refresh");
  overviewButton.disabled = !path || !queryRuntime || !overview || !!overview.snapshot_only || ota;
  $("#overview-device-target").textContent = ota ? "固件升级期间暂停查询" : !path ? "连接设备后可在设备查询" :
    !deviceQueryRecords ? deviceQueryReadError || "正在读取设备账号…" : !overview ? "此账号尚未下发到当前设备" :
    overview.snapshot_only ? "设备仅显示电脑快照，请在电脑查询" : !queryRuntime ? "请升级设备固件" : "查询设备 " + connectedDeviceId;
  if (deviceQuerySelection !== account || !overview) $("#overview-device-status").textContent = "";
  select.disabled = !path || !deviceQueryRecords || ota;
  $<HTMLButtonElement>("#refresh").disabled = !path || !queryRuntime || !onDevice || !!chosen?.snapshot_only || ota;
  $("#device-refresh-target").textContent = ota ? "固件升级期间无法查询" : !path ? "请先连接设备" : !deviceQueryRecords
    ? deviceQueryReadError || "正在读取设备账号…"
    : !deviceQuerySelection ? "设备和桌面均无可查询账号" : !onDevice ? "此账号尚未下发到当前设备，请先同步配置" : !queryRuntime ? "此固件不支持设备查询" : chosen?.snapshot_only ? "设备仅显示电脑快照，请在电脑查询" : "查询目标为所选设备账号";
  $("#device-query-sync").hidden = !path || !deviceQueryRecords || !deviceQuerySelection || onDevice || ota;
  $("#device-query-retry").hidden = !path || !deviceQueryReadError || ota;
}
function clearDeviceQueryStatus() {
  $("#device-query-status").textContent = "";
  $("#overview-device-status").textContent = "";
  $("#device-query-status").classList.remove("error");
}
function showDeviceQueryStatus(text: string, error = false) {
  const select = $<HTMLSelectElement>("#device-query-account");
  const label = select.selectedOptions[0]?.textContent || deviceQuerySelection;
  const status = $("#device-query-status");
  status.textContent = `${connectedDeviceId} · ${label}：${text}`;
  status.classList.toggle("error", error);
  if (account === deviceQuerySelection) {
    $("#overview-device-status").textContent = text;
    $("#overview-device-status").classList.toggle("error", error);
  }
  message(text, error);
}
$<HTMLSelectElement>("#device-query-account").onchange = event => {
  deviceQuerySelection = (event.currentTarget as HTMLSelectElement).value;
  ++deviceQueryGeneration;
  clearDeviceQueryStatus();
  updateDeviceRefreshButton();
};
$("#device-query-retry").onclick = () => { void loadDeviceQueryTargets(); };
$("#device-query-sync").onclick = () => {
  emitAppEvent("aqm-navigate", { page:"devices", tab:"home" });
  const checks = $<HTMLDetailsElement>("#device-sync-checks");
  checks.open = true;
  const summary = checks.querySelector("summary")!;
  summary.scrollIntoView({block:"center"});
  summary.focus();
};
$("#overview-device-refresh").onclick = () => {
  if (!account || !deviceQueryRecords?.some(r => r.id === account && (!r.provider || r.provider === provider()) && !r.snapshot_only)) return;
  deviceQuerySelection = account;
  ++deviceQueryGeneration;
  clearDeviceQueryStatus();
  updateDeviceRefreshButton();
  $("#refresh").click();
};
document.addEventListener("aqm-library", updateDeviceRefreshButton);
document.addEventListener("aqm-device-accounts", ({ detail }) => {
  if (!path || firmwareUpdateActive()) return;
  ++deviceQueryRead;
  deviceQueryRecords = detail.records;
  deviceQueryReadError = "";
  updateDeviceRefreshButton();
});
window.addEventListener("aqm-ota-active", () => {
  ++deviceQueryRead;
  ++deviceQueryGeneration;
  clearDeviceQueryStatus();
  if (!firmwareUpdateActive() && path) void loadDeviceQueryTargets();
  updateDeviceRefreshButton();
});

function pendingDeviceRefreshMessage(reason: unknown) {
  switch (reason) {
    case "NETWORK_UNAVAILABLE": return "设备查询等待 Wi-Fi 连接";
    case "TIME_NOT_SYNCED": return "设备查询等待校时";
    case "QUERY_PAUSED": return "设备查询等待设备恢复";
    case "QUERY_BUSY": return "设备查询等待账号配置更新";
    case "ACCOUNT_UNAVAILABLE": return "设备查询等待账号可用";
    default: return "设备查询已排队";
  }
}

$("#refresh").onclick = () =>
  work(async () => {
    if (!path) throw Error("请先连接设备");
    if (firmwareUpdateActive()) throw Error("固件升级期间无法查询");
    if (!deviceQuerySelection || !deviceQueryRecords?.some(item => item.id === deviceQuerySelection)) throw Error("请选择当前设备已有的账号");
    if (!queryRuntime) throw new Error("此固件只保存脚本，尚不执行额度查询");
    const target = path, id = deviceQuerySelection, deviceId = connectedDeviceId, connection = deviceConnection.generation, selection = deviceQueryGeneration;
    const sequence = ++deviceRefreshSequence;
    const current = () => path === target && deviceQuerySelection === id &&
      deviceConnection.generation === connection && deviceQueryGeneration === selection &&
      deviceRefreshSequence === sequence && !firmwareUpdateActive();
    showDeviceQueryStatus("正在请求设备查询…");
    const accepted = await request(target, { op: "refresh", id }, deviceId).catch(error => {
      if (!current()) return undefined;
      if (error instanceof Error) {
        if (error.message === "QUERY_BUSY") error = Error("设备暂未接受查询，请在当前查询或配置操作结束后重试");
        if (error.message === "INVALID_RECORD") error = Error("当前设备没有此账号，请先同步账号配置");
      }
      showDeviceQueryStatus(error instanceof Error ? error.message : String(error), true);
      throw error;
    });
    if (!current()) return;
    if (!Number.isSafeInteger(accepted?.job) || accepted.job <= 0) {
      showDeviceQueryStatus("设备查询未返回有效任务编号", true);
      throw new Error("设备查询未返回有效任务编号");
    }
    const job = accepted.job;
    let shown = "设备查询已排队";
    showDeviceQueryStatus(shown);
    void (async () => {
      const deadline = performance.now() + 65000;
      let failedReads = 0;
      while (current() && performance.now() < deadline) {
        await new Promise(resolve => setTimeout(resolve, 1000));
        if (!current() || performance.now() >= deadline) break;
        let report;
        try {
          report = await request(target, { op: "query.result", id }, deviceId);
          failedReads = 0;
        } catch (error) {
          if (!transientDeviceReadError(error) || ++failedReads > 3) throw error;
          continue;
        }
        if (!current()) return;
        if (performance.now() >= deadline) break;
        if (Number.isSafeInteger(report?.requested_job) && report.requested_job > job) {
          showDeviceQueryStatus("本次查询结果已被后续任务覆盖，可查看设备当前额度");
          return;
        }
        const isCurrentJob = report?.requested_job === job;
        if (report?.job === job && typeof report.ok === "boolean" &&
            (isCurrentJob || report.requested_job === undefined) && !report.running && !report.pending) {
          if (report.ok && (report.candidate === true || !report.data || typeof report.data !== "object" || Array.isArray(report.data))) {
            throw Error("设备查询未返回可用额度");
          }
          if (report.ok) publishQueryMetrics(id, report, "device");
          const error = report.error ?? "RUNTIME_FAILED";
          const result = error === "QUERY_PAUSED" ? "设备已暂停查询，请稍后重试"
            : error === "QUERY_BUSY" ? "账号配置更新超时，请稍后重试" : queryError(error, report.transport_failure?.stage);
          showDeviceQueryStatus(report.ok ? "设备查询已完成" : result, !report.ok);
          return;
        }
        const progress = isCurrentJob && report.running ? "设备正在查询"
          : pendingDeviceRefreshMessage(isCurrentJob && report.pending ? report.wait_reason : undefined);
        if (progress !== shown) {
          shown = progress;
          showDeviceQueryStatus(shown);
        }
      }
      if (current()) showDeviceQueryStatus(`${shown}。上位机停止等待，可稍后回读设备结果。`);
    })().catch(() => {
      if (current()) showDeviceQueryStatus("设备已接受查询，暂时无法读取结果", true);
    });
  });
$("#read-layout").onclick = () =>
  work(async () => {
    if (!dualCardsAvailable) throw Error(path ? "请先升级固件以读取双布局" : "请先连接设备");
    const target = path, id = account, generation = deviceConnection.generation;
    const result = await request(target, { op: "cards.get", id });
    if (path !== target || account !== id || deviceConnection.generation !== generation) throw Error("设备或账号已变化，未应用读取结果");
    if (!Number.isSafeInteger(result.revision) || result.revision < 0) throw Error("设备返回的布局版本无效");
    if (result.value === null) {
      revision["cards" + id] = result.revision;
      message("设备尚未收到两套卡片布局");
      return;
    }
    validateDeviceLayouts(result.value);
    revision["cards" + id] = result.revision;
    const { side, stack } = result.value;
    const narrow = provider() === "antigravity" ? migrateAntigravityLayout(side, metrics) : side;
    const wide = provider() === "antigravity" ? migrateAntigravityLayout(stack, metrics) : stack;
    const saved = cardEditor.mode === "side"
      ? cardEditor.applyLayout(narrow, "side", wide)
      : cardEditor.applyLayout(wide, "stack", narrow);
    if (saved) message(narrow !== side || wide !== stack
      ? "已读取两套布局，旧版默认卡片已在本机更新。写入设备后生效。"
      : "已读取设备两个方向的卡片");
  });
$("#apply").onclick = () =>
  work(async () => {
    if (!dualCardsAvailable) throw Error(path ? "请先升级固件以保存双布局" : "请先连接设备");
    persistDraft();
    const value = resolveDraftLayouts(provider(), drafts[account]);
    const target = path, id = account, generation = deviceConnection.generation, key = "cards" + account;
    const current = () => path === target && account === id && deviceConnection.generation === generation;
    try {
      const savedRevision = await saveDeviceCards(request, target, id, value, revision[key], current);
      revision[key] = savedRevision;
    } catch (error) {
      if (current()) delete revision[key];
      throw error;
    }
    emitAppEvent("aqm-sync-preview-retry");
    cardEditor.deviceWritten();
    message("两个方向的卡片已保存到设备");
  });
const repairButton = $<HTMLButtonElement>("#initialize");
repairButton.onclick = async () => {
  if (busy || repairButton.disabled) return;
  repairButton.disabled = true;
  try {
    const target = path;
    const generation = deviceConnection.generation;
    await repairStorage(target, {
      current: () => path === target && generation === deviceConnection.generation,
      confirm: ask,
      starting: () => { ++deviceRefreshSequence; emitAppEvent("aqm-sync-preview-retry"); },
      progress: message,
    });
  } catch (error) {
    message(error instanceof Error ? error.message : String(error), true);
  } finally {
    repairButton.disabled = false;
  }
};
function applyTemplate(id: string, targetId: string, force = false) {
  if (busy || !libraryReady) throw Error("账号正在更新，请稍后再试");
  const target = accounts.find((a) => a.id === targetId);
  const template = [...builtins, ...templates].find((t) => t.id === id);
  if (!target || !template) throw Error("账号或模板有变化，请重新选择");
  const draft = accountDraft(drafts, target, scripts[target.provider]);
  const chosen = materializeTemplate(template, draft.metrics?.length ? draft.metrics : undefined, target.provider, force);
  const mode: LayoutMode = isWideLayout(chosen) ? "stack" : "side";
  const pair = resolveDraftLayouts(target.provider, draft);
  pair[mode] = chosen;
  validateDeviceLayouts(pair);
  if (account !== targetId) {
    account = targetId;
    pathChangedAccount(mode);
  }
  if (cardEditor.applyLayout(chosen, mode)) message("模板已应用到该账号的卡片");
}
$("#use-template").onclick = () => {
  const id = $<HTMLSelectElement>("#templates").value;
  if (!id || !account) return;
  try { applyTemplate(id, account); }
  catch (error) { message(error instanceof Error ? error.message : "应用模板失败", true); }
};
$("#save-template").onclick = () =>
  work(async () => {
    const name = await ask("新模板名称（不含账户凭据）");
    if (!name?.trim()) return;
    const t = {
      id: crypto.randomUUID(),
      name: name.trim().slice(0, 80),
      provider: provider(),
      layout: copy(cardEditor.layout),
    };
    if (desktop) {
      templates = storedTemplates(await invoke("templates_add", { template: t }));
    } else {
      const next = [...templates, t];
      if (next.length > 100) throw new Error("最多100个模板");
      localStorage.setItem("aqm.templates", JSON.stringify(next));
      templates = next;
    }
    templateOptions();
    emitAppEvent("aqm-templates");
    message("模板已保存到上位机");
  });
$("#export").onclick = () => {
  const blob = new Blob([JSON.stringify(cardEditor.layout, null, 2)], {
    type: "application/json",
  });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = account + "-card.json";
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
};
$("#import").onclick = () => $<HTMLInputElement>("#file").click();
$<HTMLInputElement>("#file").onchange = () =>
  work(async () => {
    const f = $<HTMLInputElement>("#file").files?.[0];
    if (!f) return;
    if (f.size > 8192) throw new Error("布局文件超过8KiB");
    const x = JSON.parse(await f.text());
    validateLayout(x);
    if (x.schema !== "aqm.card/v3")
      throw Error("旧版布局已停用，请使用新版推荐布局或 v3 模板");
    const mode: LayoutMode = isWideLayout(x) ? "stack" : "side";
    const pair = resolveDraftLayouts(provider(), drafts[account]);
    pair[mode] = x;
    validateDeviceLayouts(pair);
    const imported = provider() === "antigravity" ? migrateAntigravityLayout(x, metrics) : x;
    if (cardEditor.applyLayout(imported, mode))
      message(imported === x ? "布局已导入，尚未下发" : "已导入并更新旧版默认布局，尚未下发");
  });
async function acceptIdentityHint(id: string, hint: string): Promise<void> {
  if (busy) {
    setTimeout(() => void acceptIdentityHint(id, hint), 100);
    return;
  }
  await work(async () => {
    const a = accounts.find((a) => a.id === id);
    if (!a) return;
    const editedUnsaved = profileEdits.get(id)?.account_name !== undefined;
    const placeholder =
      drafts[id]?.placeholderName === a.account_name && !editedUnsaved;
    const name = placeholder
      ? hint
      : await ask(
          "平台识别身份：" + hint + "。确认更新原授权账号，取消保留自定义名称",
          hint,
        );
    if (name === null || !name.trim()) return;
    await saveAccount({ ...a, account_name: name.trim() });
    if (account === id) {
      renderProfileFields();
      cardEditor.draw();
    }
    emitAppEvent("aqm-library");
    emitAppEvent("aqm-config");
  });
}
const workbench = mountWorkbench(root, {
  state: () => ({
    account,
    provider: provider(),
    metadata: currentAccount(),
    deviceId: connectedDeviceId,
    layout: cardEditor.layout,
    script: $<HTMLTextAreaElement>("#script").value,
    path,
  }),
  replaceAuth: verifyAndReplace,
  queryOptions: id => drafts[id],
  saveQueryOptions: (id, options) => {
    if (!drafts[id]) return;
    drafts[id] = { ...drafts[id], ...options };
    saveAccountDrafts(drafts);
    if (options.interval !== undefined || options.hosts !== undefined) emitAppEvent("aqm-sync-inputs");
  },
  oauth: {
    panel: $("#oauth-auth"),
    status: $("#oauth-state"),
    login: $("#oauth-login"),
    finish: $("#oauth-finish"),
    cancel: $("#oauth-cancel"),
    restart: $("#oauth-restart"),
  },
  work,
  message,
  syncAccount,
  pushAccount: id => syncOperations.pushAccount(id),
  identityHint: acceptIdentityHint,
  connect: connectHid,
  disconnect: disconnectDevice,
  selectedHidPath: () => $<HTMLSelectElement>("#devices").value,
});
$("#auth-test-now").onclick = workbench.refreshQuota;
$("#size").addEventListener("change", () => emitAppEvent("aqm-config"));
mountDeviceWorkspace(root);
const shell = mountDesktopShell(root, {
  drafts: () => drafts,
  refreshAccount: desktop ? id => exclusiveQuery(async () => {
    if (busy || firmwareUpdateActive() || document.querySelector("dialog[open]")) {
      throw Error("请等待当前操作完成后再刷新额度");
    }
    await queryAccountSnapshot(id);
  }) : undefined,
  refreshAll: desktop ? () => exclusiveQuery(async () => {
    let successes = 0;
    const ids = accounts.map(a => a.id);
    for (const id of ids) {
      if (busy || firmwareUpdateActive() || document.querySelector("dialog[open]")) {
        message(`已完成 ${successes} 个账号的额度刷新，后续查询已暂停，可稍后重试。`);
        return;
      }
      if (await queryAccountSnapshot(id)) successes++;
    }
    message(`额度已刷新 ${successes} / ${ids.length} 个账号`);
  }) : undefined,
  workbench,
  ready: () => libraryReady,
  accounts: () => accounts.map(forDevice),
  current: () => forDevice(currentAccount()),
  pushAccount: id => work(() => syncOperations.pushAccount(id)),
  saveDelivery: (id, delivery) => work(async () => {
    const target = accounts.find(a => a.id === id);
    if (!target) throw Error('账号已变化，请重新选择');
    persistDraft();
    const updated = {...accountDraft(drafts, target, scripts[target.provider]), delivery:deliveryFor(target.provider, delivery)};
    saveAccountDrafts({...drafts, [id]:updated});
    drafts[id] = updated;
    emitAppEvent("aqm-library");
    emitAppEvent("aqm-config");
    updateDeviceRefreshButton();
    message("已保存下发方式，确认下发后在设备生效");
  }),
  metrics: () => metrics,
  context: () => ({ ...displayContext(), templateName: drafts[account]?.cardLayouts?.[cardEditor.mode] ? "自定义布局" : "推荐布局" }),
  auth: () => authStates.get(account),
  authForAccount: id => authStates.get(id),
  reclaimUnavailableReason: () => reclaimUnavailableReason(authStates.get(account), connectedDeviceId, credentialReclaimAvailable),
  reclaim: () => work(async () => {
    const id = account, targetPath = path, deviceId = connectedDeviceId, generation = deviceConnection.generation;
    const status = await refreshAuth(id);
    if (!targetPath || generation !== deviceConnection.generation) throw Error("请重新确认连接的设备");
    const unavailable = reclaimUnavailableReason(status, deviceId, credentialReclaimAvailable);
    if (unavailable) throw Error(unavailable);
    try {
      await invoke("credential_reclaim", { account: id, path: targetPath });
      message("续期凭据已取回，桌面负责续期");
    } catch (error) {
      throw Error("取回续期凭据失败。" + credentialOwnershipError(error));
    } finally {
      await refreshAuth(id);
    }
  }),
  templates: () => [...builtins, ...templates].flatMap((template) => template.provider ? [{
    id: template.id, name: templateTitle(template), provider: template.provider,
    width: template.layout.width, height: template.layout.height, layout: template.layout,
  }] : []),
  applyTemplate,
  templatePreview: desktop ? async (id, canvas) => {
    const template = [...builtins, ...templates].find(t => t.id === id);
    if (!template) throw Error("模板已变化");
    const source = template.provider!;
    const plan = ({ codex: "plus", antigravity: "pro", claude: "max" } as Partial<Record<Provider, string>>)[source];
    const data = {
      valid: true, status: "ok", now: 1700000000, metrics: templateSample(template),
      account: { provider: source, account_name: "示例账号" }, provider_name: source, name: "示例账号",
      ...(plan ? { subscription: { plan } } : {}), card_status_icon: true, card_status_icon_left: true,
    };
    const frame = await invoke<PixelFrame>("render_card", { layout: template.layout, data });
    canvas.width = frame.width; canvas.height = frame.height;
    canvas.getContext("2d")!.putImageData(new ImageData(new Uint8ClampedArray(framePixels(frame, template.layout.width, template.layout.height)), frame.width, frame.height), 0, 0);
    canvas.dataset.rendered = "native";
  } : undefined,
  connection: () => path,
  connectionDeviceId: () => connectedDeviceId,
  deviceHasAccount: id => !!deviceQueryRecords?.some(item => item.id === id),
  deviceLayoutsAvailable: () => dualCardsAvailable,
  select: selectAccount,
  saveDeploymentPreference: (id, enabled) => work(async () => {
    const saved = accounts.find(a => a.id === id);
    if (!saved || !supportsDevice(saved.provider)) return;
    const device = connectedDeviceId;
    await saveAccount({ ...saved, deploy_enabled: enabled });
    if (enabled && device) localStorage.removeItem(exclusionKey(device, id));
    emitAppEvent("aqm-library");
    emitAppEvent("aqm-config");
    message("下发偏好已保存");
  }),
  message,
  ...desktopImportActions({
    accounts: () => accounts,
    committed(saved, draft) {
      accounts = [...accounts.filter(a => a.id !== saved.id), saved];
      drafts[saved.id] = draft;
      persistAccounts();
      saveAccountDrafts(drafts);
    },
    message,
  }),
});
mountFirmwareUpdate(() => path, desktop ? () => invoke<string[]>("rom_boot_devices") : undefined);
mountWifiSetup({ path: () => path, work, paused: () => busy || firmwareUpdateActive() });
if (desktop) {
  void hidMonitor.tick();
  setInterval(() => void hidMonitor.tick(), 500);
  setInterval(() => void credentialBackups.tick(), 20_000);
}
let desktopRefresh = refreshSettings(loadLocal("aqm.desktop-refresh", null));
async function queryAccountSnapshot(id: string) {
  const a = accounts.find(a => a.id === id);
  if (!a || !libraryReady) return false;
  emitAppEvent("aqm-query-state", { account: id, state: "loading" });
  try {
    const report = await queryDesktopQuota(a, drafts[id]);
    if (!accounts.some(a => a.id === id)) return false;
    publishQueryMetrics(id, report, "desktop_live", Math.floor(Date.now() / 1000));
    return true;
  } catch (error) {
    emitAppEvent("aqm-query-state", { account: id, state: "error", error: queryError(error instanceof Error ? error.message : String(error)) });
    return false;
  }
}
const autoRefresh = new RefreshScheduler(id => busy ? Promise.resolve(false) : queryAccountSnapshot(id));
document.addEventListener("aqm-metrics", e => autoRefresh.defer(e.detail.account));
let autoRefreshAllowed = false;
mountSettingsPage({
  accounts: () => accounts.map(forDevice), current: () => account,
  select: selectAccount,
  settings: () => desktopRefresh, draft: id => drafts[id],
  proxy: {
    target: () => ({ path, id: connectedDeviceId, generation: deviceConnection.generation, supportsProxy: deviceProxyAvailable }),
    upgrading: firmwareUpdateActive,
    work,
  },
  pause: () => !desktopRefresh.enabled ? '暂停：桌面总开关已关闭' : !navigator.onLine ? '暂停：网络离线' : !desktop || !autoRefreshAllowed ? '暂停：当前运行环境未允许后台查询' : busy || document.querySelector('dialog[open]') ? '暂停：查询、授权或编辑进行中' : '等待目标间隔；失败时退避重试',
  save: (next, id) => {
    localStorage.setItem('aqm.desktop-refresh', JSON.stringify(next)); desktopRefresh = next;
    autoRefresh.configure(accounts.filter(a => a.enabled).map(a => a.id), desktopRefresh);
    for (const a of accounts) if (!id || a.id === id) autoRefresh.defer(a.id);
  },
});
mountAppearance(root, appearance);
if (desktop) void invoke<boolean>("desktop_auto_refresh_allowed").then(allowed => { autoRefreshAllowed = allowed; }).catch(() => {});
if (desktop) setInterval(() => {
  if (!autoRefreshAllowed || !libraryReady || busy || firmwareUpdateActive() || document.querySelector("dialog[open]")) return;
  autoRefresh.configure(accounts.filter(a => a.enabled).map(a => a.id), desktopRefresh);
  void autoRefresh.tick(navigator.onLine);
}, 1000);

$("#apply-home").onclick = () => work(() => syncOperations.applyHome());
const syncOperations = mountSync({
  target: () => ({ id: connectedDeviceId, generation: deviceConnection.generation }),
  profileDraft: id => profileEdits.get(id),
  quotaTime: id => latestRealQuotaTime(drafts[id]),
  path: () => path,
  paused: () => busy || !libraryReady,
  snapshots: () => accounts.map(metadata =>
    snapshotForDevice(forDevice(metadata), drafts, authStates.get(metadata.id)?.device_hosts)),
  merge: async (snapshot: AccountSnapshot, replaceProfileDraft) => {
    const existing = accounts.find(
      (value) => value.id === snapshot.metadata.id,
    );
    const metadata = {
      ...snapshot.metadata,
      deploy_enabled:
        existing?.deploy_enabled ?? snapshot.metadata.deploy_enabled ?? true,
    };
    const draft = draftFromDevice({ ...snapshot, metadata }, drafts);
    const profileDraftBeforeSave = profileEdits.get(metadata.id);
    await saveAccount(metadata);
    if (replaceProfileDraft && profileEdits.get(metadata.id) === profileDraftBeforeSave) profileEdits.delete(metadata.id);
    drafts[metadata.id] = draft;
    saveAccountDrafts(drafts);
    if (!account) account = metadata.id;
    if (account === metadata.id) pathChangedAccount();
    else emitAppEvent("aqm-library");
  },
  work,
  message,
  resolveConflict: async (conflict) => {
    return new Promise<"local" | "device" | "skip" | "cancel">((resolve) => {
      const dialog = document.createElement("dialog"),
        title = document.createElement("h2"),
        reason = document.createElement("p"),
        actions = document.createElement("div");
      title.textContent = conflict.name + " · 同步冲突";
      reason.textContent = conflict.reason;
      actions.className = "toolbar";
      for (const [choice, label] of [
        ["local", "保留桌面配置"],
        ["device", "使用设备配置"],
        ["skip", "跳过此账号"],
        ["cancel", "取消本次同步"],
      ] as const) {
        const button = document.createElement("button");
        button.textContent = label;
        button.onclick = () => dialog.close(choice);
        actions.append(button);
      }
      dialog.append(title, reason, actions);
      document.body.append(dialog);
      dialog.onclose = () => {
        const choice = dialog.returnValue;
        dialog.remove();
        resolve(
          choice === "local" || choice === "device" || choice === "skip"
            ? choice
            : "cancel",
        );
      };
      dialog.showModal();
    });
  },
  display: shell.display,
  mergeDisplay: shell.mergeDisplay,
});
templateOptions();
pathChangedAccount();
work(async () => {
  if (desktop) {
    const savedAccounts = await invoke<Account[]>("account_list");
    accounts = savedAccounts;
    libraryReady = true;
    for (const a of accounts) drafts[a.id] = accountDraft(drafts, a, scripts[a.provider]);
    saveAccountDrafts(drafts);
    if (!accounts.some((a) => a.id === account))
      account = accounts[0]?.id ?? "";
    persistAccounts();
    pathChangedAccount();
  }
  const migrated: string[] = [];
  let deviceSyncNeeded = false;
  for (const a of accounts) {
    const draft = drafts[a.id];
    if (
      draft &&
      (await upgradeBuiltinScript(draft, a.provider, scripts[a.provider]))
    ) {
      migrated.push(a.id);
      deviceSyncNeeded ||= supportsDevice(a.provider) && a.deploy_enabled !== false;
    }
    if (
      draft &&
      a.provider === "antigravity" &&
      draft.hosts !== antigravityHosts(draft.hosts)
    ) {
      draft.hosts = antigravityHosts(draft.hosts);
      migrated.push(a.id);
    }
  }
  if (migrated.length) {
    saveAccountDrafts(drafts);
    pathChangedAccount();
    message(deviceSyncNeeded
      ? "内置查询脚本已更新，可在账号管理中一键下发"
      : "内置查询脚本已更新，请重新验证");
  }
  const saved = desktop
    ? await invoke<Template[]>("templates_migrate_v3")
    : JSON.parse(localStorage.getItem("aqm.templates") ?? "[]");
  templates = storedTemplates(saved);
  templateOptions();
  emitAppEvent("aqm-templates");
});
