import { desktop, request } from './transport';

type WifiNetwork = { ssid: string; rssi: number; secured: boolean };
type WifiStatus = {
  state: 'unavailable' | 'unconfigured' | 'setup' | 'connecting' | 'connected' | 'error' | 'paused';
  portal_active: boolean; saved: boolean; scan_busy: boolean;
  scan_state: 'idle' | 'queued' | 'scanning' | 'done' | 'error';
  connect_pending: boolean; wired_candidate: boolean;
  ssid: string; ip: string; message: string; disconnect_reason?: number; networks: WifiNetwork[];
};
type Hooks = { path: () => string; work: (fn: () => Promise<void>) => Promise<void>; paused: () => boolean };

export function mountWifiSetup(h: Hooks) {
  const page = document.querySelector<HTMLElement>('[data-page-view="devices"]');
  const panel = page?.querySelector<HTMLElement>('[data-device-panel="connection"]');
  const mount = panel?.querySelector<HTMLElement>('[data-wifi-mount]');
  if (!page || !panel || !mount) return;
  const box = document.createElement('section');
  box.className = 'studio-box studio-wifi-box';
  box.setAttribute('aria-labelledby', 'usb-wifi-heading');
  box.innerHTML = `<h2 id="usb-wifi-heading">USB 配置设备 Wi-Fi</h2>
    <div class="toolbar"><button type="button" data-scan>扫描网络</button></div>
    <label>扫描到的网络<select data-networks><option value="">选择网络或手动输入</option></select></label>
    <div class="studio-home">
      <label>Wi-Fi 名称（SSID）<input data-ssid type="text" autocomplete="off" spellcheck="false" maxlength="32" placeholder="选择网络或输入隐藏网络名称"></label>
      <label>Wi-Fi 密码（开放网络留空）<input data-password type="password" autocomplete="new-password" maxlength="64"></label>
    </div>
    <div class="toolbar"><button type="button" class="primary" data-connect>连接</button><button type="button" data-cancel>取消连接</button><button type="button" data-save>重试保存</button></div>
    <p data-status role="status"></p>`;
  mount.append(box);
  const scan = box.querySelector<HTMLButtonElement>('[data-scan]')!;
  const networks = box.querySelector<HTMLSelectElement>('[data-networks]')!;
  const ssid = box.querySelector<HTMLInputElement>('[data-ssid]')!;
  const password = box.querySelector<HTMLInputElement>('[data-password]')!;
  const connect = box.querySelector<HTMLButtonElement>('[data-connect]')!;
  const cancel = box.querySelector<HTMLButtonElement>('[data-cancel]')!;
  const save = box.querySelector<HTMLButtonElement>('[data-save]')!;
  const status = box.querySelector<HTMLElement>('[data-status]')!;
  const diagnostics = document.createElement('pre');
  diagnostics.setAttribute('aria-label', 'Wi-Fi 诊断');
  diagnostics.hidden = true;
  page.querySelector('#device-status')?.after(diagnostics);
  let target = h.path(), generation = 0, polling = false, acting = false;
  let viewGeneration = 0;
  let pollTimer: number | undefined;
  let snapshot: WifiStatus | undefined;
  let statusUnavailable = false;
  let notice = '';
  let shownNetworks = '';
  const hid = () => desktop && !!target && !target.startsWith('lan://');
  const activePanel = () => !page.hidden && !panel.hidden;
  const visible = () => activePanel() && !document.hidden;
  let panelVisible = visible();
  const current = (path: string, version: number) => target === path && h.path() === path && generation === version;
  const setStatus = (text: string) => {
    if (status.textContent !== text) status.textContent = text;
  };
  const setDisabled = (button: HTMLButtonElement, disabled: boolean) => {
    if (button.disabled !== disabled) button.disabled = disabled;
  };
  const controls = () => {
    const disabled = !hid() || acting || h.paused();
    const portal = !!snapshot?.portal_active;
    const scanning = !statusUnavailable && (snapshot?.scan_state === 'queued' || !!snapshot?.scan_busy);
    const joining = !statusUnavailable && (!!snapshot?.connect_pending || snapshot?.state === 'connecting');
    setDisabled(scan, disabled || scanning || joining || portal);
    setDisabled(connect, disabled || scanning || joining || portal);
    setDisabled(cancel, disabled || portal || !snapshot?.wired_candidate);
    setDisabled(save, disabled || portal || !snapshot?.wired_candidate || snapshot.state !== 'connected' || snapshot.saved);
  };
  const errorText = (error: unknown) => {
    const text = String(error);
    if (text.includes('WIFI_HOTSPOT_ACTIVE')) return '设备热点配网正在使用，请先在设备上退出热点配网。';
    if (text.includes('WIFI_BUSY')) return '设备正在处理其他 Wi-Fi 操作，请稍后重试。';
    if (text.includes('WIFI_CREDENTIALS')) return 'Wi-Fi 名称或密码不符合设备要求。';
    if (text.includes('OTA_BUSY')) return '设备正在升级固件，暂不能配网。';
    if (text.includes('UNKNOWN_COMMAND')) return '设备固件不支持 USB 配网，请更新固件或使用设备触摸屏配网。';
    return 'USB 配网请求失败，请检查设备连接后重试。';
  };
  const render = (s: WifiStatus) => {
    const list = s.networks || [];
    const key = JSON.stringify(list);
    if (key !== shownNetworks) {
      shownNetworks = key;
      const selected = networks.value;
      networks.replaceChildren(new Option('选择网络或手动输入', ''));
      for (const network of list) {
        if (!network.ssid) continue;
        networks.add(new Option(`${network.ssid} · ${network.rssi} dBm · ${network.secured ? '加密' : '开放'}`, network.ssid));
      }
      networks.value = [...networks.options].some(option => option.value === selected) ? selected : '';
    }
    diagnostics.hidden = false;
    const details = JSON.stringify({
      ssid: s.ssid, ip: s.ip, state: s.state, saved: s.saved,
      disconnect_reason: s.disconnect_reason ?? 0, message: s.message,
    }, null, 2);
    if (diagnostics.textContent !== details) diagnostics.textContent = details;
    const labels: Record<WifiStatus['state'], string> = {
      unavailable: 'Wi-Fi 不可用', unconfigured: '尚未配置 Wi-Fi', setup: '配网中', connecting: '正在连接',
      connected: '已连接', error: '连接失败', paused: 'Wi-Fi 已暂停',
    };
    const connected = ['已连接', s.ssid, s.ip && `IP：${s.ip}`].filter(Boolean).join(' · ');
    if (notice) setStatus(notice);
    else if (s.portal_active) setStatus('设备热点配网正在使用');
    else if (s.scan_state === 'queued' || s.scan_state === 'scanning') setStatus('正在扫描网络');
    else if (s.scan_state === 'error' && s.state !== 'connecting' && !s.connect_pending)
      setStatus(s.state === 'connected' ? `${connected} · 扫描失败` : '扫描失败');
    else if (s.connect_pending || s.state === 'connecting') setStatus(['正在连接', s.ssid].filter(Boolean).join(' · '));
    else if (s.state === 'connected') setStatus(connected);
    else if (s.state === 'error') setStatus(['连接失败', s.message].filter(Boolean).join(' · '));
    else setStatus(labels[s.state] || '状态未知');
    controls();
  };
  const refresh = async () => {
    if (!visible() || !hid() || polling || acting || h.paused()) return;
    const path = target, version = generation;
    const view = viewGeneration;
    const canRender = () => visible() && view === viewGeneration && current(path, version);
    polling = true;
    try {
      const result = await request(path, { op: 'wifi.status' }) as WifiStatus;
      if (canRender()) { statusUnavailable = false; snapshot = result; render(result); }
    } catch (error) {
      if (canRender()) {
        statusUnavailable = true;
        setStatus(notice || errorText(error));
        controls();
      }
    } finally {
      polling = false;
      if (generation !== version || viewGeneration !== view) void refresh();
    }
  };
  const schedulePoll = () => {
    const needed = visible() && hid();
    if (needed && pollTimer === undefined) pollTimer = window.setInterval(() => void refresh(), 2000);
    if (!needed && pollTimer !== undefined) {
      window.clearInterval(pollTimer);
      pollTimer = undefined;
    }
  };
  const updateTarget = () => {
    const next = h.path();
    if (target !== next) {
      target = next; generation++; snapshot = undefined; notice = '';
      statusUnavailable = false;
      shownNetworks = '';
      diagnostics.hidden = true;
      diagnostics.textContent = '';
      password.value = ''; ssid.value = ''; networks.replaceChildren(new Option('选择网络或手动输入', ''));
      setStatus(hid() ? '正在读取设备状态。' : '请先连接 USB 设备。');
      controls();
      schedulePoll();
      void refresh();
    } else controls();
  };
  const action = async (op: string, fields: Record<string, unknown> = {}) => {
    if (!visible() || !hid() || acting || h.paused()) return;
    const path = target, version = ++generation;
    acting = true; notice = ''; controls();
    let accepted = false;
    try {
      await h.work(async () => {
        if (!visible() || !current(path, version)) return;
        try {
          const result = await request(path, { op, ...fields });
          if (!result?.accepted) throw new Error('request not accepted');
          accepted = true;
          if (op === 'wifi.connect' && current(path, version) && password.value === fields.password) password.value = '';
        } catch (error) {
          if (current(path, version)) notice = errorText(error);
        }
      });
    } finally {
      acting = false;
      if (visible() && current(path, version)) {
        if (accepted) {
          if (snapshot && op === 'wifi.connect') snapshot = { ...snapshot, connect_pending: true };
          if (snapshot && op === 'wifi.scan') snapshot = { ...snapshot, scan_state: 'queued' };
          statusUnavailable = false;
          if (op === 'wifi.connect') setStatus(`正在连接 · ${fields.ssid}`);
          else if (op === 'wifi.scan') setStatus('正在扫描网络');
          else setStatus('正在读取操作结果。');
        }
        else if (snapshot) render(snapshot);
        else if (notice) setStatus(notice);
      }
      controls();
      void refresh();
    }
  };
  networks.onchange = () => { if (networks.value) ssid.value = networks.value; };
  scan.onclick = () => { void action('wifi.scan'); };
  connect.onclick = () => {
    if (!ssid.value) { setStatus('请输入或选择 Wi-Fi 名称。'); return; }
    if (!password.value && snapshot?.networks.some(network => network.ssid === ssid.value && network.secured)) {
      setStatus('该网络已加密，请输入 Wi-Fi 密码后重试。');
      password.focus();
      return;
    }
    void action('wifi.connect', { ssid: ssid.value, password: password.value });
  };
  cancel.onclick = () => { void action('wifi.cancel'); };
  save.onclick = () => { void action('wifi.save'); };
  const updateVisibility = () => {
    if (!activePanel()) password.value = '';
    const next = visible();
    if (panelVisible === next) return;
    panelVisible = next;
    viewGeneration++;
    schedulePoll();
    if (panelVisible) { updateTarget(); void refresh(); }
  };
  document.addEventListener('aqm-route-changed', updateVisibility);
  document.addEventListener('visibilitychange', updateVisibility);
  document.addEventListener('aqm-config', updateTarget);
  window.addEventListener('aqm-ota-active', () => { controls(); void refresh(); });
  setStatus(hid() ? '正在读取设备状态。' : '请先连接 USB 设备。');
  controls();
  schedulePoll();
  void refresh();
}
