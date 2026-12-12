import { textElement } from "./dom";
import { mountTemplateLibrary, type TemplateInfo } from "./template-library";
import { accountDisplayName, renderAccountList } from "./account-list";
import { mountHomeArrangement } from "./home-arrangement";
import { sameWorkspacePage, workspaceHistory, pageNames, type WorkspaceRoute } from "./workspace-navigation";
import { dashboardMetricRow, renderDashboard } from "./dashboard";
import { antigravityQuotaGroups, buildDashboardCard, type DashboardMetric } from "./dashboard-model";
import { latestRealQuotaTime, type Account, type Draft, type Metric } from "./accounts";
import { emitAppEvent, type DeploymentPreview } from "./app-events";
import { supportsDevice } from "./model";
import { accessOnlyProvider, canRenew, defaultDeployment, deliveryFor, type Delivery } from "./model/providers";
import { platformNames, loginKind } from "./platforms";
import { mountAccountWizard, type AccountWizardHooks } from "./account-wizard-view";
import { brandName, formatLocalDate, timestampSeconds } from "./overview";
import type { CredentialStatus } from "./credential-ownership";
import { readSyncHistory } from "./sync-history";
import type { mountWorkbench } from "./workbench";
import "./workspace-navigation.css";
export type OverviewContext = {
  subscription?: { plan?: string }; now?: number; status?: string; updated?: string;
  queriedAt?: number; source?: "desktop_live" | "replay" | "device" | "desktop_snapshot";
  queryState?: "idle" | "loading" | "success" | "error"; error?: string;
  templateName?: string; templateDirty?: boolean;
};
type ShellHooks = {
  workbench: Pick<ReturnType<typeof mountWorkbench>, "refreshQuota" | "readDeviceResult">;
  ready?: () => boolean;
  accounts: () => Account[];
  drafts: () => Record<string, Draft>;
  refreshAll?: () => Promise<void>;
  refreshAccount?: (id: string) => Promise<void>;
  current: () => Account;
  metrics: () => Metric[];
  connection: () => string;
  deviceLayoutsAvailable: () => boolean;
  connectionDeviceId: () => string;
  deviceHasAccount: (id: string) => boolean;
  context?: () => OverviewContext;
  auth?: () => CredentialStatus | undefined;
  authForAccount?: (id: string) => CredentialStatus | undefined;
  reclaimUnavailableReason?: () => string | undefined;
  reclaim?: () => Promise<void>;
  templatePreview?: (id: string, canvas: HTMLCanvasElement) => Promise<void>;
  templates: () => TemplateInfo[];
  applyTemplate: (id: string, accountId: string, force: boolean) => void;
  saveDeploymentPreference: (id: string, enabled: boolean) => Promise<void>;
  saveDelivery: (id: string, delivery: Delivery) => void | Promise<void>;
  pushAccount: (id: string) => void | Promise<void>;
} & AccountWizardHooks;
export function mountDesktopShell(root: HTMLElement, h: ShellHooks) {
  const el = <T extends HTMLElement = HTMLElement>(selector: string) =>
    root.querySelector<T>(selector)!;
  const navigation = workspaceHistory();
  const workspace = el(".workspace");
  const scrollPosition = new Map<string, number>();
  const scrollKey = (route: WorkspaceRoute) => JSON.stringify([route.page, route.account, route.tab]);
  let refreshingAll = false;
  const list = el("#accounts");
  const accountTargetName = (account: Account) => [
    brandName(account.provider), accountDisplayName(account), account.remark && account.account_name,
  ].filter(Boolean).join(" · ");
  const search = el<HTMLInputElement>("#account-search");
  search.addEventListener("input", updateLibrary);
  function updateLibrary() {
    const accounts = h.accounts();
    const matches = renderAccountList(list, accounts, {
      selected: h.current().id, drafts: h.drafts(), query: search.value, auth: h.authForAccount,
    });
    search.closest("label")!.hidden = !accounts.length;
    el("#account-search-empty").hidden = !accounts.length || matches !== 0;
    const total = `${accounts.length} 个账号 · ${new Set(accounts.map(account => account.provider)).size} 个数据源`;
    el("#account-count").textContent = search.value.trim() ? `${total} · 搜索到 ${matches} 个` : total;
  }
  list.addEventListener("click", event => {
    const id = event.target instanceof Element ? event.target.closest<HTMLElement>("[data-account]")?.dataset.account : undefined;
    if (id) openAccount(id);
  });
  function openAccount(id: string, tab = "overview") {
    if (h.accounts().some(a => a.id === id)) visit({ page: "account", account: id, tab });
  }
  function dashboard() {
    if (navigation.current.page !== "dashboard") return;
    const ready = h.ready?.() !== false;
    const accounts = h.accounts();
    const drafts = h.drafts();
    const refreshBlocked = refreshingAll || accounts.some(a => drafts[a.id]?.queryState === "loading");
    const refresh = el<HTMLButtonElement>("#dashboard-refresh");
    refresh.disabled = !ready || !h.refreshAll || !accounts.length || refreshBlocked;
    refresh.setAttribute("aria-busy", String(refreshingAll));
    refresh.querySelector("span")!.textContent = refreshingAll ? "正在刷新额度…" : "刷新全部额度";
    const add = el<HTMLButtonElement>("#dashboard-add");
    const empty = el("#dashboard-onboarding");
    empty.hidden = !ready || accounts.length > 0;
    refresh.hidden = !accounts.length;
    const actions = empty.hidden ? refresh.parentElement! : empty;
    if (add.parentElement !== actions) actions.append(add);
    add.hidden = !ready;
    add.querySelector("span")!.textContent = accounts.length ? "添加账号" : "添加第一个账号";
    if (!ready) { el("#dashboard-cards").textContent = "正在读取本地账号…"; return; }
    const cards = el("#dashboard-cards");
    const latest = accounts.reduce((time, a) => Math.max(time, latestRealQuotaTime(drafts[a.id]) ?? 0), 0);
    const updated = latest ? formatLocalDate(latest) : undefined;
    const when = updated?.slice(0, 10) === formatLocalDate(Date.now())?.slice(0, 10) ? updated?.slice(11) : updated;
    el("#dashboard-meta").textContent = `${accounts.length} 个账号${when ? "  ·  最近更新 " + when : ""}`;
    renderDashboard(cards, accounts, drafts, { openAccount, refreshAccount: h.refreshAccount && refreshAccount, refreshBlocked });
  }
  async function refreshAccount(id: string) {
    if (!h.refreshAccount || refreshingAll || h.drafts()[id]?.queryState === "loading") return;
    try { await h.refreshAccount(id); }
    catch (error) { h.message(error instanceof Error ? error.message : "额度刷新未完成", true); }
  }
  el("#dashboard-refresh").onclick = async () => {
    if (!h.refreshAll || refreshingAll) return;
    refreshingAll = true;
    dashboard();
    try { await h.refreshAll(); }
    catch (error) { h.message(error instanceof Error ? error.message : "额度刷新未完成", true); }
    finally { refreshingAll = false; dashboard(); }
  };
  window.setInterval(() => { if (!document.hidden) dashboard(); }, 60_000);
  const connectionButton = el<HTMLButtonElement>("#board");
  connectionButton.onclick = () => visit({ page: "devices", tab: "connection" });
  const pushAccounts = el<HTMLButtonElement>("#push-accounts");
  pushAccounts.onclick = () => emitAppEvent("aqm-push-accounts");
  const deploymentNote = el("#deployment-note");
  const deployment = el<HTMLInputElement>("#account-deploy-enabled");
  const deliveryMode = el<HTMLSelectElement>("#deployment-mode");
  const pushCurrent = el<HTMLButtonElement>("#push-current-account");
  let savingDeployment = false;
  async function saveDeployment(changeMode: boolean) {
    const id = h.current().id;
    if (!id || savingDeployment) return;
    savingDeployment = true;
    deployment.disabled = true;
    deliveryMode.disabled = true;
    pushCurrent.disabled = true;
    try {
      if (changeMode) await h.saveDelivery(id, deliveryMode.value as Delivery);
      else await h.saveDeploymentPreference(id, deployment.checked);
    } catch {
      h.message("下发偏好保存失败，请重试", true);
    } finally {
      savingDeployment = false;
      update();
    }
  }
  deployment.onchange = () => saveDeployment(false);
  deliveryMode.onchange = () => saveDeployment(true);
  pushCurrent.onclick = () => {
    if (!pushCurrent.disabled) void h.pushAccount(h.current().id);
  };
  el("#overview-refresh").onclick = h.workbench.refreshQuota;
  el("#overview-auth").onclick = () => {
    openAccount(h.current().id, "settings");
    const kind = loginKind(h.current().provider);
    if (kind === "import") el<HTMLDetailsElement>("#authentication details").open = true;
    el(kind === "import" ? "#credentials" : kind === "key" ? "#api-key" : "#oauth-login").focus();
  };
  const readDeviceQuota = el<HTMLButtonElement>("#editor-read-device-quota");
  readDeviceQuota.onclick = h.workbench.readDeviceResult;
  const updateEditorActions = () => {
    const supported = supportsDevice(h.current().provider);
    readDeviceQuota.hidden = !supported;
    readDeviceQuota.disabled = !supported || !h.connection();
    readDeviceQuota.title = h.connection() ? "读取此账号上次设备查询结果用于预览" : "请先连接设备";
    const writeLayouts = el<HTMLButtonElement>("#apply");
    writeLayouts.hidden = !supported;
    writeLayouts.disabled = !supported || !h.deviceLayoutsAvailable();
    writeLayouts.title = !h.connection() ? "请先连接设备" : !h.deviceLayoutsAvailable() ? "当前固件不支持双布局写入" : "将当前账号的左右、上下布局写入已连接设备";
  };
  const reclaim = el<HTMLButtonElement>("#credential-reclaim");
  const reclaimHelp = el("#credential-reclaim-help");
  reclaim.onclick = () => void h.reclaim?.();
  const syncHistory = el("#sync-history");
  const showSync = el("#show-sync-history");
  showSync.onclick = () => {
    visit({ page: "logs" });
    syncHistory.scrollIntoView({ block: "nearest" });
  };
  const syncStatuses: Record<string, string> = { success: "成功", failed: "失败", skipped: "跳过", conflict: "冲突", same: "一致" };
  const syncOwners = { desktop: "桌面续期", device: "设备续期", transfer_pending: "移交待确认", reclaim_pending: "取回待确认", device_removed: "设备续期凭据已移除" };
  function renderSyncRecord(title: string, items: { name: string; status: string; detail: string }[], latest: boolean) {
    syncHistory.querySelector("p")?.remove();
    const record = document.createElement("article"), heading = document.createElement("h3"), table = document.createElement("table");
    heading.textContent = title;
    for (const item of items) {
      const row = document.createElement("tr");
      for (const value of [item.name, syncStatuses[item.status] ?? item.status, item.detail]) { const cell = document.createElement("td"); cell.textContent = value; row.append(cell); }
      table.append(row);
    }
    record.append(heading, table);
    syncHistory.insertBefore(record, latest ? syncHistory.children[1] ?? null : null);
    while (syncHistory.querySelectorAll("article").length > 10) syncHistory.lastElementChild?.remove();
    showSync.hidden = false;
  }
  for (const report of readSyncHistory()) {
    const items = report.items.map((item, index) => ({
      name: item.provider ? platformNames[item.provider] : item.stage === "设备显示安排" ? "设备显示安排" : `第 ${index + 1} 项`,
      status: item.status as string,
      detail: [item.stage, item.owner && item.provider && canRenew(item.provider) ? syncOwners[item.owner] : undefined, item.code].filter(Boolean).join(" · "),
    }));
    if (report.status || report.stage || report.code) {
      items.unshift({ name: "整次同步", status: report.status ?? "", detail: [report.stage, report.code].filter(Boolean).join(" · ") });
    }
    const title = `${report.direction === "push" ? "下发到设备" : "从设备读取"} · ${new Date(report.time).toLocaleString()}`;
    renderSyncRecord(title, items, false);
  }
  document.addEventListener("aqm-sync-report", event => {
    const result = el("#device-sync-result");
    const heading = document.createElement("h3");
    heading.textContent = `${event.detail.direction === "push" ? "下发" : "读取"}结果 · ${event.detail.device_id || "未连接"}`;
    const list = document.createElement("ul");
    if (event.detail.status === "failed") {
      const row = document.createElement("li");
      row.textContent = `预检或同步失败：${event.detail.message || event.detail.code || event.detail.stage || "请查看提示"}`;
      list.append(row);
    }
    for (const item of event.detail.items) {
      const row = document.createElement("li");
      row.textContent = [item.name, syncStatuses[item.status] ?? item.status, item.detail,
        item.configuration && `配置：${item.configuration}`, item.authentication && `认证：${item.authentication}`,
        item.quota && `额度：${item.quota}`].filter(Boolean).join(" · ");
      list.append(row);
    }
    if (event.detail.device_id === h.connectionDeviceId()) {
      result.dataset.device = event.detail.device_id;
      result.replaceChildren(heading, list);
    }
    const title = `${event.detail.direction === "push" ? "下发到设备" : "从设备读取"} · ${event.detail.device_id || "未连接"} · ${new Date(event.detail.time).toLocaleString()}`;
    renderSyncRecord(title, event.detail.items, true);
  });
  document.addEventListener("aqm-task", event => {
    h.message(event.detail.message);
  });
  document.addEventListener("aqm-device-accounts", updateDeployment);
  const back = el<HTMLButtonElement>("#nav-back");
  const validRoute = (r: WorkspaceRoute) => r.page !== "account" || h.accounts().some(a => a.id === r.account);
  const accountTabs: Record<string, string> = { overview: "额度概览", settings: "资料与认证", design: "卡片布局" };
  const deviceTabs: Record<string, string> = { connection: "设备连接与配网", home: "显示与同步", maintenance: "设备维护" };
  const location = el("#nav-location");
  let breadcrumbSignature = "";
  function breadcrumb() {
    const r = navigation.current;
    const parts: { label: string; to?: WorkspaceRoute; accountName?: boolean }[] = [];
    if (r.page === "account") {
      parts.push({ label: pageNames.accounts, to: { page: "accounts" } });
      parts.push({ label: accountDisplayName(h.current()), accountName: true,
        to: r.tab !== "overview" ? { ...r, tab: "overview" } : undefined });
      parts.push({ label: accountTabs[r.tab ?? "overview"] });
    } else if (r.page === "logs") {
      parts.push({ label: pageNames.settings, to: { page: "settings" } }, { label: pageNames.logs });
    } else if (r.page === "devices") {
      parts.push({ label: pageNames.devices,
        to: r.tab !== "connection" ? { page: "devices", tab: "connection" } : undefined });
      parts.push({ label: deviceTabs[r.tab ?? "connection"] });
    } else parts.push({ label: pageNames[r.page] });
    const signature = JSON.stringify(parts);
    if (signature === breadcrumbSignature) return;
    breadcrumbSignature = signature;
    location.replaceChildren(...parts.map(({ label, to, accountName }, index) => {
      const item = document.createElement("li");
      if (accountName) item.className = "breadcrumb-account";
      if (index) {
        const separator = textElement("span", "/", "breadcrumb-separator");
        separator.setAttribute("aria-hidden", "true");
        item.append(separator);
      }
      if (to) {
        const button = textElement("button", label);
        button.type = "button";
        button.title = label;
        button.onclick = () => changeRoute(to, "up");
        item.append(button);
      } else {
        const text = textElement("span", label);
        text.title = label;
        if (index === parts.length - 1) text.setAttribute("aria-current", "page");
        item.append(text);
      }
      return item;
    }));
  }
  const diagnostics = el<HTMLSelectElement>("#diagnostics-account");
  diagnostics.onchange = () => {
    const id = diagnostics.value;
    if (h.accounts().some(account => account.id === id)) h.select(id);
    diagnostics.value = h.current().id;
  };
  el("#diagnostics-open-account").onclick = () => openAccount(h.current().id);
  let diagnosticsSignature = "";
  function updateDiagnostics() {
    const accounts = h.accounts();
    const selected = accounts.find(account => account.id === h.current().id);
    const options = accounts.map(account => ({
      id: account.id,
      label: accountTargetName(account),
    }));
    const signature = JSON.stringify(options);
    if (signature !== diagnosticsSignature) {
      diagnosticsSignature = signature;
      diagnostics.replaceChildren(...options.map(option => new Option(option.label, option.id)));
    }
    diagnostics.value = selected?.id ?? "";
    el("#diagnostics-empty").hidden = !!selected;
    el("#diagnostics-account-actions").hidden = !selected;
    for (const selector of ["#query-log", ".studio-debug"]) {
      const section = el(selector);
      section.inert = !selected;
      section.hidden = !selected;
    }
  }
  function showRoute() {
    const r = navigation.current;
    if (r.page === "account" && r.account && h.current().id !== r.account) h.select(r.account);
    const section = r.page === "account" ? "accounts" : r.page === "logs" ? "settings" : r.page;
    root.querySelectorAll<HTMLElement>("[data-page-view]").forEach(node => node.hidden = node.dataset.pageView !== r.page);
    root.querySelectorAll<HTMLElement>("[data-page]").forEach(node => node.setAttribute("aria-pressed", String(node.dataset.page === section)));
    root.querySelectorAll<HTMLElement>("[data-account-view]").forEach(node => node.hidden = node.dataset.accountView !== r.tab);
    root.querySelectorAll<HTMLElement>("[data-account-tab]").forEach(node => node.setAttribute("aria-pressed", String(node.dataset.accountTab === r.tab)));
    breadcrumb();
    back.disabled = !navigation.canGoBack;
    if (r.page === "templates") updateTemplates();
    dashboard();
    emitAppEvent("aqm-route-changed", r);
    workspace.scrollTop = scrollPosition.get(scrollKey(r)) ?? 0;
  }
  function changeRoute(route: WorkspaceRoute, kind: "visit" | "up") {
    if (!validRoute(route)) route = { page: "accounts" };
    if (route.page === "account" && route.account && h.current().id !== route.account) {
      h.select(route.account);
      if (h.current().id !== route.account) return;
    }
    if (route.page === "devices") route = { ...route, tab: route.tab === "sync" ? "home" : route.tab ?? "connection" };
    const current = navigation.current;
    if (sameWorkspacePage(current, route) && current.tab === route.tab) return;
    scrollPosition.set(scrollKey(current), workspace.scrollTop);
    if (kind === "up" && !sameWorkspacePage(current, route)) navigation.up(route);
    else navigation.visit(route);
    showRoute();
  }
  function visit(route: WorkspaceRoute) { changeRoute(route, "visit"); }
  back.onclick = () => {
    scrollPosition.set(scrollKey(navigation.current), workspace.scrollTop);
    navigation.back();
    showRoute();
  };
  document.addEventListener("aqm-navigate", ({ detail }) => {
    if (detail.page === "accounts" && detail.tab) openAccount(h.current().id, detail.tab);
    else if (Object.hasOwn(pageNames, detail.page)) visit({ page: detail.page as WorkspaceRoute["page"], tab: detail.tab });
  });
  root.querySelectorAll<HTMLElement>("[data-page]").forEach(node => node.onclick = () => visit({ page: node.dataset.page as WorkspaceRoute["page"] }));
  root.querySelectorAll<HTMLElement>("[data-account-tab]").forEach(node => node.onclick = () => openAccount(h.current().id, node.dataset.accountTab));
  const syncActions = root.querySelectorAll<HTMLButtonElement>("[data-sync]");
  for (const button of syncActions) {
    button.onclick = () => {
      if (!button.disabled) emitAppEvent(button.dataset.sync === "push" ? "aqm-push-all" : "aqm-pull-all");
    };
  }
  const connectForSync = el<HTMLButtonElement>("[data-sync-connect]");
  connectForSync.onclick = () => visit({ page: "devices", tab: "connection" });
  el<HTMLButtonElement>("[data-sync-preview-retry]").onclick = () => emitAppEvent("aqm-sync-preview-retry");
  let otaActive = false;
  let deploymentPreview: DeploymentPreview | undefined;
  document.addEventListener("aqm-deployment-preview", ({ detail }) => {
    deploymentPreview = detail;
    updateSyncActions();
    updateDeployment();
  });
  const syncPreviews: Partial<Record<'push' | 'pull', { summary: string; ready: boolean }>> = {};
  document.addEventListener("aqm-sync-preview", event => {
    syncPreviews[event.detail.direction] = event.detail;
    const { direction, summary, details = [] } = event.detail;
    const panel = el(`#device-sync-preview [data-preview="${direction}"]`);
    panel.querySelector("p")!.textContent = summary;
    const disclosure = panel.querySelector("details")!;
    disclosure.hidden = !details.length;
    disclosure.querySelector("ul")!.replaceChildren(...details.map(line => textElement("li", line)));
    updateSyncActions();
  });
  function updateSyncActions() {
    const path = h.connection();
    const id = h.connectionDeviceId();
    const result = el("#device-sync-result");
    if (result.dataset.device && result.dataset.device !== id) result.replaceChildren();
    el("#device-sync-preview").hidden = !path || otaActive;
    const count = h.accounts().filter(a => supportsDevice(a.provider) && (a.deploy_enabled ?? defaultDeployment(a.provider))).length;
    const canPushAccounts = count > 0;
    pushAccounts.textContent = `下发已选的 ${count} 个账号`;
    const applyHome = el<HTMLButtonElement>("#apply-home");
    applyHome.disabled = !path || !id || otaActive;
    applyHome.title = applyHome.disabled ? otaActive ? "固件升级完成后可应用" : "请先连接目标设备" : `仅更新 ${id} 的主页安排`;
    pushAccounts.disabled = !path || !id || otaActive || !canPushAccounts || !deploymentPreview?.ready;
    pushAccounts.title = otaActive ? "固件升级完成后可下发" : !path ? "请先连接设备" :
      !canPushAccounts ? "没有纳入设备同步的账号" : !deploymentPreview?.ready ? deploymentPreview?.summary || "正在检查同步范围…" :
      `将纳入设备同步的账号下发至 ${id}`;
    for (const button of syncActions) {
      const preview = syncPreviews[button.dataset.sync as "push" | "pull"];
      const pushing = button.dataset.sync === "push";
      if (pushing) button.textContent = `下发已选的 ${count} 个账号`;
      button.disabled = !path || !id || otaActive || !preview?.ready || (pushing && !canPushAccounts);
      button.title = !path ? "请先连接目标设备" : otaActive ? "固件升级完成后可同步" :
        pushing && !canPushAccounts ? "没有纳入设备同步的账号" :
        button.disabled ? preview?.summary || "正在检查同步范围…" : `目标设备 · ${id}`;
    }
    el<HTMLButtonElement>("[data-sync-preview-retry]").hidden = !path || otaActive;
    connectForSync.hidden = !!path || otaActive;
    const target = path ? `同步目标 · ${id || (path.startsWith("lan://") ? "LAN" : "USB HID")}` : "";
    const note = otaActive ? "固件升级完成后可同步。" : !path ? "请先连接目标设备。" : "";
    el("#device-sync-target").textContent = [target, note].filter(Boolean).join(" · ");
  }
  window.addEventListener("aqm-ota-active", event => {
    otaActive = typeof event.detail === "boolean" ? event.detail : event.detail.active;
    updateSyncActions();
    updateDeployment();
  });
  const homeArrangement = mountHomeArrangement(root, h);
  const updateTemplates = mountTemplateLibrary(root, { ...h,
    visible: () => navigation.current.page === "templates",
    openLayout: id => openAccount(id, "design"),
  });
  function field(label: string, value: string, note?: string) {
    const node = document.createElement("div"); node.className = "studio-field";
    node.append(textElement("small", label), textElement("span", value));
    if (note) node.append(textElement("small", note)); return node;
  }
  function antigravityOverview(container: HTMLElement, metrics: DashboardMetric[], status: string, retained: boolean): boolean {
    const { groups } = antigravityQuotaGroups(metrics);
    if (!groups.length) return false;
    const section = document.createElement("section"); section.className = "antigravity-overview";
    const heading = document.createElement("div"); heading.className = "studio-between quota-overview-heading";
    heading.append(textElement("span", "额度剩余"), textElement("span", status, "studio-pill" + (retained ? " warning" : "")));
    section.append(heading);
    const row = (metric: DashboardMetric) => {
      const node = dashboardMetricRow(metric);
      node.classList.add("quota-overview-row", "overview-detail-row");
      return node;
    };
    const columns = document.createElement("div"); columns.className = "quota-overview-columns";
    for (const group of groups) {
      const column = document.createElement("section"); column.className = "quota-overview-family"; column.dataset.quotaFamily = group.name;
      column.append(textElement("h3", group.name));
      for (const metric of group.metrics) column.append(row(metric));
      columns.append(column);
    }
    section.append(columns);
    container.append(section);
    return true;
  }
  function authText() {
    const auth = h.auth?.();
    if (!auth) return { summary: "认证状态读取中", access: "等待读取", refresh: "等待读取" };
    if (auth.state === "unavailable") return { summary: "认证状态暂时不可读", access: "暂时无法读取", refresh: "暂时无法读取" };
    if (auth.state === "missing") return { summary: "未配置认证", access: "尚未保存访问凭据", refresh: "尚未配置自动续期" };
    if (auth.has_api_key === true) return { summary: "API Key 已保存", access: "API Key 已保存", refresh: "API Key 无需自动续期" };
    const expiry = formatLocalDate(auth.expires_at);
    const expired = accessExpired(auth.expires_at);
    const access = auth.has_access_token === true ? expired ? "AT 已过期" : expiry ? `AT 有效至 ${expiry}` : "AT 已保存 · 有效期未知" : "未配置 AT";
    if (!canRenew(h.current().provider)) return { summary: access, access, refresh: "授权失效后需在桌面重新导入" };
    const refresh = auth.owner ? ({
      device: auth.device_refresh_bound ? "设备负责续期" : "已回读设备访问凭据，移交归属未知",
      transfer_pending: "移交设备待确认",
      reclaim_pending: "取回桌面待确认",
      device_removed: "设备续期凭据已移除",
      desktop: auth.has_refresh_token === true ? "桌面负责续期" : "桌面未配置续期凭据",
    })[auth.owner] : "续期归属未确认";
    const backup = auth.backup_count === undefined ? "当前不可读" : auth.backup_count === 0
      ? "尚无历史备份"
      : `${auth.backup_count} 份${auth.backup_revision === undefined ? "" : ` · 备份修订 ${auth.backup_revision}`}`;
    return { summary: `${access} · ${refresh}`, access, refresh, backup };
  }
  function updateReclaimButton() {
    const owner = h.auth?.()?.owner;
    const reason = h.reclaimUnavailableReason?.();
    const provider = h.current().provider;
    reclaim.hidden = !h.reclaim || !supportsDevice(provider) || !canRenew(provider);
    reclaim.disabled = !!reason;
    reclaim.textContent = owner === "reclaim_pending" ? "继续取回续期凭据" : "取回续期凭据";
    reclaimHelp.hidden = reclaim.hidden || (!reason && owner !== "transfer_pending");
    reclaimHelp.textContent = reason ?? "设备接收尚待确认。点击取回可核对接收记录，设备确认收到后才会取回。";
  }
  function renderOverviewPanel() {
    const account = h.current(), context = h.context?.() ?? {}, auth = authText();
    const dashboard = buildDashboardCard(account, { ...context, metrics: h.metrics() });
    el("#title").textContent = account.remark || account.account_name || "未命名账号";
    const badge = el("#account-plan-badge"); badge.textContent = dashboard.plan; badge.hidden = !dashboard.plan;
    el("#account-identity").textContent = [account.remark ? account.account_name : "", dashboard.brand].filter(Boolean).join(" · ");
    const verified = dashboard.verified;
    const failed = context.queryState === "error" || !!context.error;
    const retained = failed && dashboard.details.length > 0;
    const status = context.queryState === "loading" ? "查询中" : retained ? "保留上次结果" : failed ? "查询失败" : context.source === "replay" ? "离线回放" : verified ? "已验证" : context.queryState === "success" ? "查询完成" : dashboard.details.length ? "缓存数据" : "待查询";
    const container = el("#overview-metrics");
    container.replaceChildren();
    const grouped = account.provider === "antigravity" && antigravityOverview(container, dashboard.details, status, retained);
    const remaining = grouped ? dashboard.details.filter(metric => !metric.quotaGroup) : dashboard.details;
    if (!grouped) {
      const line = document.createElement("div"); line.className = "studio-between";
      line.append(textElement("span", "已获取指标"), textElement("span", status, "studio-pill" + (retained ? " warning" : "")));
      container.append(line);
    }
    if (remaining.length) {
      const rows = document.createElement("div"); rows.className = "overview-metric-list";
      for (const metric of remaining) {
        const row = dashboardMetricRow(metric); row.classList.add("overview-detail-row");
        rows.append(row);
      }
      container.append(rows);
    } else if (!dashboard.details.length) {
      container.append(textElement("p", "尚无可显示指标"));
    }
    const fields = document.createElement("div"); fields.className = "studio-fields overview-fields";
    fields.append(field("查询记录", dashboard.updated), field("认证状态", auth.summary), field("卡片配置", context.templateName || "当前布局", context.templateDirty ? "未保存修改" : "保存在桌面"));
    container.append(fields);
    el("#overview-note").textContent = dashboard.note ?? "";
    const retainedText = context.queriedAt && context.source !== "replay" ? "刷新失败，显示上次成功结果。" : "刷新失败，保留已有结果。";
    el("#overview-status").textContent = retained ? `${retainedText}${dashboard.status ?? ""}` :
      dashboard.status ?? (!verified && dashboard.details.length ? "当前显示上次保存的数据；刷新后可确认实际额度。" : "");
    el("#overview-status").classList.toggle("warning", failed || !!dashboard.status);
    const summary = el("#settings-auth-summary");
    summary.replaceChildren(field("访问凭据", auth.access), field("自动续期", auth.refresh));
    if (canRenew(account.provider) && auth.backup) {
      summary.append(field("历史续期备份", auth.backup, "历史备份用于恢复核对，桌面不会用它自动续期。"));
    }
    updateReclaimButton();
    const refresh = el<HTMLButtonElement>("#overview-refresh");
    refresh.disabled = context.queryState === "loading";
    refresh.textContent = refresh.disabled ? "查询中…" : "在电脑查询";
    const expired = accessExpired(h.auth?.()?.expires_at);
    el("#overview-auth").hidden = !expired && h.auth?.()?.state !== "missing" && !/认证|令牌|授权|登录|AUTH_|HTTP_UNAUTHORIZED/.test(context.error ?? "");
  }
  function accessExpired(value: unknown) {
    const expires = timestampSeconds(value);
    return expires !== undefined && expires * 1000 <= Date.now();
  }
  function updateDeployment() {
    const account = h.current();
    const canDeploy = !!account.id && supportsDevice(account.provider);
    const provider = account.provider;
    const draft = h.drafts()[account.id];
    const mode = deliveryFor(provider, draft?.delivery);
    const legacyBalance = provider === "openai-usage" && [draft?.layout, draft?.cardLayouts?.side, draft?.cardLayouts?.stack]
      .some(layout => layout?.widgets.some(widget => widget.metric_tag === "balance.available"));
    el("#legacy-balance-help").hidden = !legacyBalance;
    if (deliveryMode.dataset.provider !== provider) {
      deliveryMode.dataset.provider = provider;
      const options: HTMLOptionElement[] = [];
      if (!accessOnlyProvider(provider)) options.push(new Option(canRenew(provider) ? "独立查询与续期" : "独立查询", "direct"));
      if (canRenew(provider) || accessOnlyProvider(provider)) options.push(new Option("仅凭访问令牌查询", "access"));
      options.push(new Option("仅同步额度快照", "snapshot"));
      deliveryMode.replaceChildren(...options);
    }
    deliveryMode.value = mode;
    deployment.checked = canDeploy && (account.deploy_enabled ?? defaultDeployment(provider));
    deployment.disabled = deliveryMode.disabled = !canDeploy || savingDeployment || otaActive;
    const eligible = deploymentPreview?.eligible.includes(account.id);
    const issue = deploymentPreview && Object.hasOwn(deploymentPreview.errors, account.id)
      ? deploymentPreview.errors[account.id] : deploymentPreview?.summary;
    pushCurrent.disabled = deployment.disabled || !deployment.checked || !h.connection() || !h.connectionDeviceId() || !eligible;
    pushCurrent.title = otaActive ? "固件升级完成后可下发" : !deployment.checked ? "请先纳入设备同步"
      : !h.connectionDeviceId() ? "请先连接目标设备" : !eligible ? issue || "正在检查同步范围…" : "仅下发此账号";
    el("#device-interval-field").hidden = !deployment.checked || mode === "snapshot";
    const target = h.connectionDeviceId();
    const impact = mode === "snapshot" ? "只同步已查询的额度和卡片，设备不会独立查询。"
      : mode === "access" ? provider === "copilot" ? "复制 GitHub 根访问令牌，失效后需重新导入。" : "复制访问凭据，失效后需从电脑更新。"
      : canRenew(provider) ? "下发时可能向设备移交续期权，电脑保留只读查询能力。"
      : provider === "openai-usage" ? "将复制组织 Admin API Key，请核对目标设备。" : "将复制 API Key，设备可独立查询。";
    const precheck = target && !otaActive && !eligible ? (issue || "正在检查同步范围…") + " " : "";
    deploymentNote.textContent = !canDeploy ? "仅桌面" : deployment.checked
      ? `${otaActive ? "固件升级中。" : target ? `目标设备 · ${target}。` : "请先连接目标设备。"}${precheck}${impact}`
      : target && h.deviceHasAccount(account.id)
      ? "上次读取时，当前设备仍有副本。批量同步会跳过此账号，可在资料与认证中从设备移除。"
      : "批量同步会跳过此账号。设备已有副本仍会保留，可在资料与认证中从设备移除。";
  }
  function update() {
    updateEditorActions();
    const before = navigation.current;
    navigation.reconcile(validRoute, { page: "accounts" });
    if (before !== navigation.current) {
      scrollPosition.delete(scrollKey(before));
      showRoute();
    }
    back.disabled = !navigation.canGoBack;
    breadcrumb();
    updateSyncActions();
    dashboard();
    updateLibrary();
    updateDiagnostics();
    updateDeployment();
    renderOverviewPanel();
    if (h.ready?.() === false) return;
    homeArrangement.update();
    updateTemplates();
  }
  document.addEventListener("aqm-account", update);
  document.addEventListener("aqm-context", () => { renderOverviewPanel(); updateTemplates(); });
  const updateConnection = () => {
    updateEditorActions();
    const path = h.connection();
    const id = h.connectionDeviceId();
    const label = path ? path.startsWith("lan://") ? "LAN 已连接" : "HID 已连接" : "未连接设备";
    const summary = el("#device-connection-summary");
    const detail = id ? label + " · " + id : label;
    connectionButton.dataset.connected = String(Boolean(path));
    connectionButton.setAttribute("aria-label", label);
    el("#board-status").textContent = label;
    if (summary.querySelector("span")?.textContent !== detail)
      summary.replaceChildren(textElement("small", "连接状态"), textElement("span", detail));
    updateSyncActions();
    updateDeployment();
    updateLibrary();
    if (h.ready?.() !== false) homeArrangement.update();
    updateReclaimButton();
  };
  document.addEventListener("aqm-config", updateConnection);
  document.addEventListener("aqm-metrics", () => queueMicrotask(update));
  document.addEventListener("aqm-library", update);
  document.addEventListener("aqm-auth-status", updateLibrary);
  document.addEventListener("aqm-query-state", dashboard);
  document.addEventListener("aqm-templates", updateTemplates);
  const wizard = mountAccountWizard(root, {
    ...h,
    openAccountOverview: () => {
      openAccount(h.current().id);
    },
    update,
  });
  el("#dashboard-add").onclick = wizard.open;
  update();
  updateConnection();
  showRoute();
  return {
    update,
    display: homeArrangement.display,
    mergeDisplay: homeArrangement.mergeDisplay,
  };
}
