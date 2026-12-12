import type { Account, Draft } from './accounts';
import { emitAppEvent } from './app-events';
import type { RefreshSettings } from './refresh';
import { defaultDeployment, deliveryFor } from './model/providers';
import { brandName } from './overview';
import { mountProxySettings } from './proxy-settings';
import { accountRefreshSummary, exportRefreshPreferences, intervalLabel, refreshPresets, updateAccountRefresh, validDesktopInterval } from './settings-model';
import './settings.css';

export function mountSettingsPage(h: {
  accounts: () => Account[]; current: () => string; select: (id: string) => void;
  settings: () => RefreshSettings; save: (settings: RefreshSettings, id?: string) => void;
  draft: (id: string) => Draft | undefined; pause: () => string;
  proxy: Parameters<typeof mountProxySettings>[1];
}) {
  const root = document.querySelector<HTMLElement>('[data-page-view="settings"]')!;
  root.innerHTML = `<div class="studio-pagehead"><h1>设置与诊断</h1><small>桌面偏好保存在本机；设备操作需显式同步</small></div>
  <details id="appearance-settings" class="studio-box skin-pane" open>
    <summary><strong>界面皮肤</strong><span id="selected-skin"></span></summary>
    <div id="skin-picker"></div>
    <label class="preference"><span><strong>总览插图</strong><small>在额度总览顶部显示当前皮肤的插图</small></span>
      <input type="checkbox" role="switch" id="art-toggle"></label>
    <label class="preference"><span><strong>紧凑布局</strong><small>减小总览卡片的间距和高度，保留额度信息</small></span>
      <input type="checkbox" role="switch" id="compact-toggle"></label>
    <p id="appearance-status" role="status">外观自动保存到本机，不改变设备上的卡片模板。</p>
  </details>
  <section class="studio-box"><h2>桌面查询 · 当前应用</h2><label><input id="desktop-refresh-enabled" type="checkbox">允许桌面自动查询</label><label>桌面默认间隔（秒，30–1800）<input id="desktop-refresh-seconds" type="number" min="30" max="1800" step="1"></label><div id="desktop-refresh-presets"></div><p id="settings-runtime" role="status"></p><p>启动、恢复或改变间隔后等待完整间隔；程序关闭后不执行。目标间隔可能因串行排队、休眠、网络或失败退避延后，失败最长退避 30 分钟。手动查询仍可使用。</p><button id="desktop-refresh-save">保存桌面设置</button><button id="desktop-refresh-cancel">取消桌面编辑</button><button id="desktop-refresh-reset">恢复桌面刷新默认</button><p id="desktop-refresh-status" role="status"></p></section>
  <section class="studio-box"><h2>按账号调整刷新设置</h2><label>账号<select id="settings-account"></select></label>
    <div id="settings-desktop-refresh"><div id="desktop-refresh-editor">
      <label>桌面查询模式<select id="account-refresh-mode"><option value="follow">跟随全局</option><option value="custom">独立间隔</option><option value="off">关闭</option></select></label>
      <label>独立间隔（秒，30–1800）<input id="account-refresh-seconds" type="number" min="30" max="1800" step="1"></label>
      <div class="toolbar" id="account-refresh-presets"></div>
      <p id="account-refresh-effective"></p><p id="account-refresh-last"></p>
      <div class="toolbar"><button id="account-refresh-save">保存桌面刷新设置</button><button id="account-refresh-cancel">取消编辑</button><button id="account-refresh-reset">恢复此账号跟随全局</button></div>
      <p id="account-refresh-status" role="status"></p>
    </div></div>
    <p id="settings-device-query"></p><button id="settings-device-edit">打开账号刷新设置</button>
  </section>
  <section class="studio-box proxy-settings" data-proxy-desktop></section>
  <section class="studio-box proxy-settings" data-proxy-device></section>
  <section class="studio-box"><h2>诊断与数据</h2><p>设置导出仅包含桌面刷新偏好与账号 ID，不含认证、查询脚本、连接地址或配对密钥。</p><button id="settings-export">导出刷新设置</button><button data-settings-open="logs">查看运行记录与脱敏诊断</button></section>`;
  // Move one editor between the two entry points and keep unsaved changes keyed by account.
  const el = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;
  const editor = el('desktop-refresh-editor');
  let editingProfile = false;
  let settingsChoice = '';
  const input = (id: string) => el<HTMLInputElement>(id);
  const navigate = (page: string, tab?: string) => emitAppEvent('aqm-navigate', { page, tab });
  let selected = h.current(), globalDirty = false, otaActive = false;
  const pause = () => otaActive ? '暂停：设备固件升级进行中' : h.pause();
  const edits = new Map<string, { mode: 'follow' | 'custom' | 'off'; seconds: string }>();
  const mode = () => el<HTMLSelectElement>('account-refresh-mode').value as 'follow' | 'custom' | 'off';
  function markOwn() {
    const draft = { mode: mode(), seconds: input('account-refresh-seconds').value };
    const saved = h.settings().accounts[selected] ?? { mode: 'follow', seconds: 300 };
    if (draft.mode === saved.mode && (draft.mode !== 'custom' || draft.seconds === String(saved.seconds))) edits.delete(selected);
    else edits.set(selected, draft);
    el('account-refresh-status').textContent = edits.has(selected) ? '未保存 · 切换页面或账号保留编辑' : '';
    effective();
  }
  function effective() {
    const a = h.accounts().find(a => a.id === selected);
    const disabled = !a || mode() !== 'custom';
    input('account-refresh-seconds').disabled = disabled;
    el<HTMLSelectElement>('account-refresh-mode').disabled = !a;
    el('account-refresh-presets').querySelectorAll('button').forEach(b => b.disabled = disabled);
    el<HTMLButtonElement>('account-refresh-reset').disabled = !a;
    el<HTMLButtonElement>('account-refresh-cancel').disabled = !edits.has(selected);
    el('account-refresh-effective').textContent = a ? accountRefreshSummary(h.settings(), selected, a.enabled) + (edits.has(selected) ? ' · 上方编辑尚未生效' : '') : '尚无账号';
    const d = h.draft(selected);
    el('account-refresh-last').textContent = a ? `${d?.source === 'replay' ? '上次回放' : '上次成功查询'}：${d?.queriedAt ? new Date(d.queriedAt < 1e12 ? d.queriedAt * 1000 : d.queriedAt).toLocaleString() : '暂无记录'}${d?.queryState === 'loading' ? ' · 正在查询' : d?.queryState === 'error' ? ' · 最近一次查询失败' : ''}` : '';
    const selectedForDevice = a && (a.deploy_enabled ?? defaultDeployment(a.provider));
    const deviceQuery = a && selectedForDevice && deliveryFor(a.provider, d?.delivery) !== 'snapshot';
    el('settings-device-query').textContent = !a ? '尚无账号' : !selectedForDevice ? '未纳入设备同步' :
      !deviceQuery ? '仅同步额度快照，设备不独立查询' : `设备查询间隔 · 本地草稿 ${d?.interval ?? '300'} 秒，待目标设备同步核验`;
    el<HTMLButtonElement>('settings-device-edit').disabled = !a;
    el<HTMLButtonElement>('account-refresh-save').disabled = !a || !edits.has(selected);
  }
  function showOwn() {
    const own = edits.get(selected) ?? h.settings().accounts[selected] ?? { mode: 'follow', seconds: 300 };
    el<HTMLSelectElement>('account-refresh-mode').value = own.mode; input('account-refresh-seconds').value = String(own.seconds);
    el('account-refresh-status').textContent = edits.has(selected) ? '未保存 · 切换页面或账号保留编辑' : ''; effective();
  }
  function globalValues() { input('desktop-refresh-enabled').checked = h.settings().enabled; input('desktop-refresh-seconds').value = String(h.settings().seconds); globalDirty = false; globalControls(); }
  function globalControls() { el<HTMLButtonElement>('desktop-refresh-save').disabled = !globalDirty; el<HTMLButtonElement>('desktop-refresh-cancel').disabled = !globalDirty; }
  for (const prefix of ['desktop', 'account']) for (const seconds of refreshPresets) {
    const b = document.createElement('button'); b.textContent = intervalLabel(seconds); b.type = 'button';
    b.onclick = () => { input(`${prefix}-refresh-seconds`).value = String(seconds); prefix === 'desktop' ? markGlobal() : markOwn(); };
    el(`${prefix}-refresh-presets`).append(b);
  }
  function markGlobal() { globalDirty = input('desktop-refresh-enabled').checked !== h.settings().enabled || input('desktop-refresh-seconds').value !== String(h.settings().seconds); el('desktop-refresh-status').textContent = globalDirty ? '未保存 · 切换页面保留编辑' : ''; globalControls(); }
  input('desktop-refresh-enabled').onchange = markGlobal; input('desktop-refresh-seconds').oninput = markGlobal;
  input('account-refresh-seconds').oninput = markOwn; el<HTMLSelectElement>('account-refresh-mode').onchange = markOwn;
  el('desktop-refresh-save').onclick = () => {
    const seconds = Number(input('desktop-refresh-seconds').value);
    if (!validDesktopInterval(seconds)) { el('desktop-refresh-status').textContent = '桌面间隔须为 30–1800 的整数秒'; return; }
    try { h.save({ ...h.settings(), enabled: input('desktop-refresh-enabled').checked, seconds }); globalDirty = false; globalControls(); el('desktop-refresh-status').textContent = '桌面设置已保存，恢复后等待完整间隔'; effective(); } catch (e) { el('desktop-refresh-status').textContent = String(e); }
  };
  el('account-refresh-save').onclick = () => {
    try { h.save(updateAccountRefresh(h.settings(), selected, mode(), Number(input('account-refresh-seconds').value)), selected); edits.delete(selected); showOwn(); el('account-refresh-status').textContent = '账号覆盖已保存'; } catch (e) { el('account-refresh-status').textContent = String(e); }
  };
  el('desktop-refresh-cancel').onclick = () => { globalValues(); el('desktop-refresh-status').textContent = '已取消桌面编辑'; };
  el('account-refresh-cancel').onclick = () => { edits.delete(selected); showOwn(); el('account-refresh-status').textContent = '已取消账号编辑'; };
  el('desktop-refresh-reset').onclick = () => { if (confirm('仅恢复桌面总开关为开启、默认间隔为 300 秒；账号覆盖和设备配置保留。继续？')) { input('desktop-refresh-enabled').checked = true; input('desktop-refresh-seconds').value = '300'; markGlobal(); } };
  el('account-refresh-reset').onclick = () => { if (selected && confirm('仅将所选账号的桌面覆盖改为跟随全局，保存后生效。继续？')) { el<HTMLSelectElement>('account-refresh-mode').value = 'follow'; markOwn(); } };
  el<HTMLSelectElement>('settings-account').onchange = () => { selected = el<HTMLSelectElement>('settings-account').value; showOwn(); };
  el('settings-device-edit').onclick = () => { h.select(selected); if (h.current() !== selected) { el('account-refresh-status').textContent = '当前操作进行中，请稍后切换账号'; return; } navigate('accounts', 'settings'); el('account-refresh-mode').focus(); };
  root.querySelector<HTMLButtonElement>('[data-settings-open="logs"]')!.onclick = () => navigate('logs');
  el('settings-export').onclick = () => { const url = URL.createObjectURL(new Blob([JSON.stringify(exportRefreshPreferences(h.settings()), null, 2)], { type: 'application/json' })); const a = document.createElement('a'); a.href = url; a.download = 'aqm-refresh-settings.json'; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); };
  function update() {
    const selector = el<HTMLSelectElement>('settings-account'); const ids = h.accounts();
    const label = (a: Account) => [brandName(a.provider), a.remark, a.account_name || a.id].filter(Boolean).join(' · ');
    if (ids.length !== selector.length || ids.some((a, i) => selector.options[i].value !== a.id || selector.options[i].text !== label(a))) {
      selector.replaceChildren(...ids.map(a => new Option(label(a), a.id)));
    }
    if (!ids.some(a => a.id === selected)) { selected = ids.find(a => a.id === h.current())?.id ?? ids[0]?.id ?? ''; showOwn(); }
    if (editingProfile && selected !== h.current()) { selected = h.current(); showOwn(); }
    selector.value = selected;
    el('settings-runtime').textContent = `已保存桌面默认：${intervalLabel(h.settings().seconds)}；${pause()}`;
    if (!globalDirty) globalValues(); effective();
  }
  document.addEventListener('aqm-config', update); document.addEventListener('aqm-metrics', update);
  document.addEventListener('aqm-library', update); document.addEventListener('aqm-account', update);
  document.addEventListener('aqm-route-changed', event => {
    const profile = event.detail.page === 'account' && event.detail.tab === 'settings';
    if (profile !== editingProfile) {
      if (profile) settingsChoice = selected;
      editingProfile = profile;
      selected = profile ? h.current() : settingsChoice;
      el(profile ? 'profile-desktop-refresh' : 'settings-desktop-refresh').append(editor);
      showOwn();
    }
    if (profile || event.detail.page === 'settings') update();
  });
  window.addEventListener('online', update); window.addEventListener('offline', update);
  window.addEventListener('aqm-ota-active', event => {
    otaActive = typeof event.detail === 'boolean' ? event.detail : !!event.detail?.active;
    update();
  });
  const refreshProxy = mountProxySettings(root, h.proxy);
  setInterval(() => { if (!root.hidden) { update(); refreshProxy(); } }, 3000);
  globalValues(); showOwn(); update();
}
