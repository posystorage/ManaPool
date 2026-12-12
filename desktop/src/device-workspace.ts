import { emitAppEvent } from "./app-events";
import "./device-workspace.css";

export function renderDeviceWorkspace() {
  return `
    <section data-page-view="devices" hidden>
      <div class="studio-pagehead">
        <h1>设备管理</h1>
      </div>
      <nav class="studio-tabs device-workspace-tabs" aria-label="设备管理">
        <button type="button" data-device-tab="connection" aria-pressed="true">设备连接与配网</button>
        <button type="button" data-device-tab="home" aria-pressed="false">显示与同步</button>
        <button type="button" data-device-tab="maintenance" aria-pressed="false">设备维护</button>
      </nav>
      <div class="device-workspace-panel" data-device-panel="connection">
        <section class="studio-box">
          <h2>连接方式</h2>
          <div id="device-connection" class="device-connection-grid">
            <div class="connection">
              <h3>USB HID</h3>
              <select id="devices" aria-label="USB 管理设备"><option value="">等待 USB 设备</option></select>
              <div class="toolbar">
                <button id="scan">刷新设备</button>
                <button id="connect">连接设备</button>
                <button id="v-pair" title="通过 HID 配对或重置已有管理密钥">配对管理密钥</button>
              </div>
            </div>
            <div id="v-lan">
              <h3>局域网 LAN</h3>
              <div class="lan-device-controls">
                <select id="v-lan-list" aria-label="已入网设备"><option value="" disabled selected>等待局域网设备</option></select>
                <button id="v-discover">刷新 LAN 设备</button>
              </div>
              <label>局域网 IP<input id="v-ip" placeholder="192.168.1.100"></label>
              <div class="toolbar"><button id="v-connect">连接 LAN</button></div>
              <p class="device-arrangement-note">先选择设备，再按需修改 IP。首次通过 LAN 连接前，请用 USB 配对。</p>
            </div>
          </div>
          <div id="device-connection-summary" class="studio-field"></div>
        </section>
        <div data-wifi-mount></div>
      </div>
      <div class="device-workspace-panel" data-device-panel="home" hidden>
        <section class="studio-box device-sync-section">
          <div class="studio-between">
            <h2>设备账号与同步</h2>
            <button type="button" id="show-sync-history" hidden>查看同步详情</button>
          </div>
          <div class="toolbar device-sync-actions">
            <p id="device-sync-target" class="device-arrangement-note">请先连接目标设备。</p>
            <button type="button" data-sync-connect>去连接设备</button>
            <button type="button" data-sync="push" class="primary" aria-describedby="device-sync-target sync-notice-push" disabled>下发已选账号</button>
            <button type="button" data-sync="pull" aria-describedby="device-sync-target sync-notice-pull" disabled>从设备读取</button>
          </div>
          <details id="device-sync-checks">
            <summary>同步预检<span id="sync-notice-push" role="status"></span><span id="sync-notice-pull" role="status"></span></summary>
            <div id="device-sync-preview">
              <section data-preview="push"><h3>下发预检</h3><p role="status"></p><details hidden><summary>查看逐项范围</summary><ul></ul></details></section>
              <section data-preview="pull"><h3>读取预检</h3><p role="status"></p><details hidden><summary>查看逐项范围</summary><ul></ul></details></section>
            </div>
            <button type="button" data-sync-preview-retry>重新检查</button>
          </details>
          <div id="device-sync-result" aria-live="polite"></div>
        </section>
        <section class="studio-box">
          <h2>设备账号查询</h2>
          <div class="toolbar device-account-refresh">
            <label>设备查询目标<select id="device-query-account" aria-describedby="device-refresh-target" disabled><option value="">请先连接设备</option></select></label>
            <button id="refresh" aria-describedby="device-refresh-target" disabled>在设备上查询此账号额度</button>
            <small id="device-refresh-target">未选择账号</small>
            <button type="button" id="device-query-retry" hidden>重新读取设备账号</button>
            <button type="button" id="device-query-sync" hidden>查看下发范围</button>
          </div>
          <p id="device-query-status" class="device-arrangement-note" role="status" aria-live="polite"></p>
        </section>
        <section class="studio-box">
          <div class="studio-between">
            <h2>主页布局</h2>
            <button id="apply-home" aria-describedby="home-help" type="button" disabled>应用主页安排</button>
          </div>
          <p id="home-help" class="device-arrangement-note">仅更新设备上已有账号的位置与顺序，不下发账号、凭据或脚本。</p>
          <div class="studio-home">
            <label><span id="home-left-label">第 1 个位置</span><select id="home-left"></select></label>
            <label><span id="home-right-label">第 2 个位置</span><select id="home-right"></select></label>
          </div>
          <h3>账号显示顺序</h3>
          <div id="device-account-order"></div>
          <p class="device-arrangement-note">更改自动保存在本机。点击「应用主页安排」后在设备上生效。</p>
        </section>
      </div>
      <div class="device-workspace-panel" data-device-panel="maintenance" hidden>
        <div data-firmware-mount></div>
        <details class="studio-box device-diagnostics">
          <summary>设备诊断与配置卷维护</summary>
          <div class="toolbar">
            <button id="status">读取设备状态</button>
            <button id="initialize" class="danger">恢复配置卷</button>
          </div>
          <pre id="device-status">未连接。可先离线设计卡片。</pre>
        </details>
      </div>
    </section>`;
}

export function mountDeviceWorkspace(root: HTMLElement) {
  const page = root.querySelector<HTMLElement>('[data-page-view="devices"]');
  if (!page) return;
  const tabs = page.querySelectorAll<HTMLButtonElement>("[data-device-tab]");
  const panels = page.querySelectorAll<HTMLElement>("[data-device-panel]");
  document.addEventListener("aqm-sync-preview", ({ detail }) => {
    const { direction, notice } = detail;
    const label = direction === "push" ? "下发" : "读取";
    page.querySelector<HTMLElement>(`#sync-notice-${direction}`)!.textContent = notice ? `${label}：${notice}` : "";
  });
  const show = (tab: string | undefined) => {
    const selected = tab === "sync" ? "home" :
      tab === "home" || tab === "maintenance" ? tab : "connection";
    tabs.forEach(button => button.setAttribute("aria-pressed", String(button.dataset.deviceTab === selected)));
    panels.forEach(panel => { panel.hidden = panel.dataset.devicePanel !== selected; });
  };
  tabs.forEach(button => {
    button.addEventListener("click", () => {
      emitAppEvent("aqm-navigate", { page: "devices", tab: button.dataset.deviceTab });
    });
  });
  document.addEventListener("aqm-route-changed", ({ detail }) => {
    if (detail.page === "devices") show(detail.tab);
  });
}
