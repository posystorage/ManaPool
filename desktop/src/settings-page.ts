import type { Account, Draft } from './accounts';
import { emitAppEvent } from './app-events';
import { appVersion } from './app-version.ts';
import type { RefreshSettings } from './refresh';
import { supportsDevice } from './model';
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
  <section class="studio-box"><h2>桌面查询 · 当前应用</h2><label><input id="desktop-refresh-enabled" type="checkbox">允许桌面自动查询</label><label>桌面默认间隔（秒，30–1800）<input id="desktop-refresh-seconds" type="number" min="30" max="1800" step="1"></label><div id="desktop-refresh-presets"></div><p id="settings-runtime" role="status"></p><p>启动、恢复或改变间隔后等待完整间隔；程序关闭后不执行。目标间隔可能因串行排队、休眠、网络或失败退避延后，失败最长退避 30 分钟。手动查询仍可使用。</p><button id="desktop-refresh-save">保存桌面设置</button><button id="desktop-refresh-cancel">取消桌面编辑</button><button id="desktop-refresh-reset">恢复桌面刷新默认</button><p id="desktop-refresh-status" role="status"></p></section>
  <section class="studio-box"><h2>账号覆盖 · 桌面查询</h2><label>账号<select id="settings-account"></select></label><label>桌面查询模式<select id="account-refresh-mode"><option value="follow">跟随全局</option><option value="custom">独立间隔</option><option value="off">关闭</option></select></label><label>独立间隔（秒，30–1800）<input id="account-refresh-seconds" type="number" min="30" max="1800" step="1"></label><div id="account-refresh-presets"></div><p id="account-refresh-effective"></p><p id="account-refresh-last"></p><button id="account-refresh-save">保存账号覆盖</button><button id="account-refresh-cancel">取消账号编辑</button><button id="account-refresh-reset">恢复此账号跟随全局</button><p id="account-refresh-status" role="status"></p></section>
  <section class="studio-box"><h2>设备查询 · 设备独立执行</h2><p id="settings-device-query"></p><p>设备独立查询间隔范围为 60–86400 秒。设备串行执行，实际开始时间可能受其他账号任务影响；与桌面默认及账号覆盖互不覆盖。</p><p>沿用账号本地草稿与设备同步核验流程。未回读核验的本地值不会显示为设备已确认。</p><button id="settings-device-edit">管理此账号设备查询草稿</button></section>
  <section class="studio-box"><h2>设备显示与连接管理</h2><p>选择目标设备、HID/LAN 连接与配对、账号顺序及左右主页卡片安排，统一使用设备页现有操作。</p><button data-settings-open="devices">打开设备管理</button></section>
  <section class="studio-box proxy-settings" data-proxy-desktop></section>
  <section class="studio-box proxy-settings" data-proxy-device></section>
  <section class="studio-box"><h2>诊断与数据</h2><p>设置导出仅包含桌面刷新偏好与账号 ID，不含认证、查询脚本、连接地址或配对密钥。</p><button id="settings-export">导出刷新设置</button><button data-settings-open="logs">查看运行记录与脱敏诊断</button></section>
  <section class="studio-box" id="settings-about"><h2>关于与更新</h2><p>桌面应用 ${appVersion}。设备版本与连接信息见设备页。</p></section>`;
  const el = <T extends HTMLElement = HTMLElement>(id: string) => root.querySelector<T>('#' + id)!;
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
    const supported = a && supportsDevice(a.provider);
    el('settings-device-query').textContent = !a ? '尚无账号' : !supported ? '仅桌面，本轮未适配设备' : `当前账号本地草稿：${d?.interval || '300'} 秒 · 待目标设备同步核验`;
    el<HTMLButtonElement>('settings-device-edit').disabled = !supported;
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
  el('settings-device-edit').onclick = () => { h.select(selected); if (h.current() !== selected) { el('account-refresh-status').textContent = '当前操作进行中，请稍后切换账号'; return; } navigate('accounts', 'settings'); document.querySelector<HTMLElement>('#v-interval')?.focus(); };
  root.querySelectorAll<HTMLElement>('[data-settings-open]').forEach(b => b.onclick = () => navigate(b.dataset.settingsOpen!));
  el('settings-export').onclick = () => { const url = URL.createObjectURL(new Blob([JSON.stringify(exportRefreshPreferences(h.settings()), null, 2)], { type: 'application/json' })); const a = document.createElement('a'); a.href = url; a.download = 'aqm-refresh-settings.json'; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); };
  const summary = document.createElement('p'); summary.id = 'account-refresh-summary';
  const link = document.createElement('button'); link.textContent = '管理此账号刷新'; link.onclick = () => { selected = h.current(); update(); showOwn(); navigate('settings'); el('settings-account').focus(); };
  document.querySelector('#account-refresh-settings')!.append(summary, link);
  function update() {
    const selector = el<HTMLSelectElement>('settings-account'); const ids = h.accounts();
    const label = (a: Account) => [brandName(a.provider), a.remark, a.account_name || a.id].filter(Boolean).join(' · ');
    if (ids.length !== selector.length || ids.some((a, i) => selector.options[i].value !== a.id || selector.options[i].text !== label(a))) {
      selector.replaceChildren(...ids.map(a => new Option(label(a), a.id)));
    }
    if (!ids.some(a => a.id === selected)) { selected = ids.find(a => a.id === h.current())?.id ?? ids[0]?.id ?? ''; showOwn(); }
    selector.value = selected; const a = ids.find(a => a.id === h.current());
    summary.textContent = a ? `桌面：${accountRefreshSummary(h.settings(), a.id, a.enabled)}；设备：${supportsDevice(a.provider) ? `${h.draft(a.id)?.interval || '300'} 秒（本地草稿）` : '仅桌面，本轮未适配设备'}` : '';
    el('settings-runtime').textContent = `已保存桌面默认：${intervalLabel(h.settings().seconds)}；${pause()}`;
    if (!globalDirty) globalValues(); effective();
  }
  document.addEventListener('aqm-config', update); document.addEventListener('aqm-metrics', update);
  document.addEventListener('aqm-library', update); document.addEventListener('aqm-account', update);
  document.addEventListener('aqm-route-changed', event => {
    if (event.detail.page === 'settings' || (event.detail.page === 'account' && event.detail.tab === 'settings')) update();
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
