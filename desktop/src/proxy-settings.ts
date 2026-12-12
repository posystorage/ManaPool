import { invoke } from '@tauri-apps/api/core';
import { emitAppEvent } from './app-events';
import { desktop, request } from './transport';

type DeviceProtocol = 'http' | 'socks5';
type DesktopProtocol = DeviceProtocol | 'https';
type ProxyAddress = { host: string; port: number; username: string };
type DesktopProxy = ProxyAddress & {
  protocol: DesktopProtocol;
  revision: string;
  enabled: boolean;
  otherHttp: boolean;
  hasPassword: boolean;
};
type DesktopState = { saved: DesktopProxy | undefined; editing: boolean; needsReload: boolean };
type DeviceProxy = ProxyAddress & {
  revision: number;
  scheme: DeviceProtocol | null;
  enabled: boolean;
  other_http: boolean;
  has_credentials: boolean;
};
type DeviceTarget = { path: string; id: string; generation: number; supportsProxy: boolean };
type Hooks = {
  target: () => DeviceTarget;
  upgrading: () => boolean;
  work: (fn: () => Promise<void>) => Promise<void>;
};
type DeviceWrite = {
  op: 'proxy.put';
  expected_revision: number;
  enabled?: boolean;
  other_http?: boolean;
  scheme: DeviceProtocol;
  host: string;
  port: number;
} & (
  | { credential_action: 'keep' | 'clear' }
  | { credential_action: 'replace'; username: string; password?: string }
);
type DeviceReply = { ok: boolean; error?: string; result?: unknown };

const proxyErrors: Record<string, string> = {
  INVALID_PROXY: '代理配置无效，请核对协议、地址、端口和凭据。',
  PROXY_STORAGE_ERROR: '无法读写已保存的代理设置。',
  PROXY_STORAGE_RECOVERY_REQUIRED: '设备代理设置缺失或损坏，设备已暂停额度查询及续期。请重新读取，或确认后重置设备代理。',
  PROXY_RECOVERY_NOT_REQUIRED: '设备代理已恢复可读，请重新读取。',
  PROXY_DESKTOP_REVISION_CONFLICT: '上位机代理已在别处修改。请重新读取设置再编辑。',
  PROXY_SOURCE_CHANGED: '上位机代理设置已变化，请重新读取上位机代理后再复制。',
  PROXY_LOOPBACK: '设备需要能访问的代理地址。请改用上位机的局域网地址或其他可达地址。',
  PROXY_COPY_HTTPS: '设备支持 HTTP 和 SOCKS5。请在设备侧手动填写其支持的代理地址。',
  DEVICE_ID_MISMATCH: '连接的目标设备已变化，请重新读取设置。',
  REVISION_CONFLICT: '设备代理已在别处修改。请重新读取设备设置再编辑。',
  PROXY_SECURE_TRANSPORT_REQUIRED: '请通过 USB 或已配对的 LAN 连接管理设备代理。',
};
const errorCode = (error: unknown) => error instanceof Error ? error.message : typeof error === 'string' ? error : '';
const proxyError = (code: string, fallback: string) => Object.hasOwn(proxyErrors, code) ? proxyErrors[code] : fallback;

function formFields(scope: 'desktop' | 'device') {
  return `<label><input data-enabled type="checkbox">启用${scope === 'desktop' ? '上位机' : '设备'}代理</label>
    <div class="proxy-address-fields">
      <label>协议<select data-protocol>
        <option value="http">HTTP</option>
        ${scope === 'desktop' ? '<option value="https">HTTPS</option>' : ''}
        <option value="socks5">SOCKS5</option>
      </select></label>
      <label>代理主机<input data-host type="text" autocomplete="off" spellcheck="false" maxlength="253" placeholder="主机名或 IP 地址"${scope === 'device' ? ' aria-describedby="device-proxy-address-note"' : ''}></label>
      <label>端口<input data-port type="number" min="1" max="65535" step="1"></label>
    </div>
    <div class="proxy-credential-fields">
      <label>用户名<input data-username type="text" autocomplete="off" spellcheck="false" maxlength="255"></label>
      <label>新密码<input data-password type="password" autocomplete="new-password" maxlength="255" aria-describedby="${scope}-proxy-credential-note"></label>
    </div>
    <label><input data-clear type="checkbox">清除已保存的代理凭据</label>
    <p id="${scope}-proxy-credential-note" data-credential-note></p>`;
}

function bindFields(box: HTMLElement) {
  const field = <T extends HTMLElement>(name: string) => box.querySelector<T>(`[data-${name}]`)!;
  const enabled = field<HTMLInputElement>('enabled');
  const protocol = field<HTMLSelectElement>('protocol');
  const host = field<HTMLInputElement>('host');
  const port = field<HTMLInputElement>('port');
  const username = field<HTMLInputElement>('username');
  const password = field<HTMLInputElement>('password');
  const clear = field<HTMLInputElement>('clear');
  const credentialNote = field<HTMLElement>('credential-note');
  function fill(value?: ProxyAddress & { protocol: DesktopProtocol; enabled: boolean }) {
    enabled.checked = value?.enabled ?? false;
    protocol.value = value?.protocol ?? 'http';
    host.value = value?.host ?? '';
    port.value = value?.port ? String(value.port) : '';
    username.value = value?.username ?? '';
    password.value = '';
    clear.checked = false;
  }
  function address(): ProxyAddress {
    return { host: host.value.trim(), port: port.valueAsNumber, username: username.value };
  }
  function credentials(hasPassword: boolean, copied = false) {
    username.disabled = clear.checked;
    password.disabled = clear.checked;
    credentialNote.textContent = clear.checked ? '保存时移除用户名和密码。'
      : copied ? '留空使用复制的凭据，也可输入新密码。'
      : hasPassword ? '已保存密码。留空保留。' : '代理要求认证时填写用户名和密码。';
  }
  return { enabled, protocol, host, port, username, password, clear, fill, address, credentials };
}

function validAddress(address: ProxyAddress) {
  return !!address.host && Number.isInteger(address.port) && address.port >= 1 && address.port <= 65535;
}

function unreachableDeviceAddress(host: string) {
  const name = host.toLowerCase().replace(/\.$/, '');
  if (name === 'localhost' || name.endsWith('.localhost')) return true;
  const bare = name.replace(/^\[|\]$/g, '');
  try {
    const ip = new URL(`http://${bare.includes(':') ? `[${bare}]` : bare}`).hostname;
    return ip.startsWith('127.') || ip === '0.0.0.0' || ip === '[::]' || ip === '[::1]' || /^\[::ffff:7f[0-9a-f]{2}:/.test(ip);
  } catch {
    return false;
  }
}

function readDeviceProxy(result: unknown): DeviceProxy {
  const value = (result as { proxy?: Partial<DeviceProxy> } | undefined)?.proxy;
  if (!value) throw Error('PROXY_RESPONSE_INVALID');
  const { revision, enabled, scheme, host, port, username, has_credentials, other_http } = value;
  if (typeof revision !== 'number' || !Number.isSafeInteger(revision) || revision < 0 ||
      typeof enabled !== 'boolean' || typeof host !== 'string' || typeof port !== 'number' ||
      typeof username !== 'string' || typeof has_credentials !== 'boolean' || typeof other_http !== 'boolean' ||
      (scheme !== null && scheme !== 'http' && scheme !== 'socks5')) throw Error('PROXY_RESPONSE_INVALID');
  const address = { host, port, username };
  if (scheme === null ? enabled || host || port !== 0 || username || has_credentials : !validAddress(address)) {
    throw Error('PROXY_RESPONSE_INVALID');
  }
  return { ...address, revision, enabled, scheme, has_credentials, other_http };
}

export function mountProxySettings(root: HTMLElement, h: Hooks) {
  const desktopBox = root.querySelector<HTMLElement>('[data-proxy-desktop]')!;
  const deviceBox = root.querySelector<HTMLElement>('[data-proxy-device]')!;
  const desktopSettings = mountDesktopProxy(desktopBox, () => refreshDeviceControls());
  const { refresh: refreshDevice, controls: refreshDeviceControls } = mountDeviceProxy(deviceBox, h, desktopSettings.state, desktopSettings.requireReload);
  document.addEventListener('aqm-config', () => refreshDevice());
  document.addEventListener('aqm-route-changed', event => {
    if (event.detail.page !== 'settings') return;
    void desktopSettings.load();
    refreshDevice();
  });
  window.addEventListener('aqm-ota-active', () => refreshDevice(true));
  if (!root.hidden) void desktopSettings.load();
  refreshDevice();
  return refreshDevice;
}

function mountDesktopProxy(box: HTMLElement, onChange: () => void) {
  box.setAttribute('aria-labelledby', 'desktop-proxy-heading');
  box.innerHTML = `<h2 id="desktop-proxy-heading">网络代理 · 上位机</h2>
    <p>额度查询与应用内的凭据续期通过此代理。浏览器授权页面使用浏览器自身的网络设置。</p>
    <fieldset data-fields>${formFields('desktop')}
      <label><input data-other type="checkbox">应用内其他 HTTP 请求也使用代理</label>
    </fieldset>
    <div class="toolbar">
      <button type="button" class="primary" data-save>保存上位机代理</button>
      <button type="button" data-cancel>取消编辑</button>
      <button type="button" data-retry hidden>重新读取上位机代理</button>
    </div>
    <p data-status role="status"></p>`;
  const fields = box.querySelector<HTMLFieldSetElement>('[data-fields]')!;
  const other = box.querySelector<HTMLInputElement>('[data-other]')!;
  const save = box.querySelector<HTMLButtonElement>('[data-save]')!;
  const cancel = box.querySelector<HTMLButtonElement>('[data-cancel]')!;
  const retry = box.querySelector<HTMLButtonElement>('[data-retry]')!;
  const status = box.querySelector<HTMLElement>('[data-status]')!;
  const f = bindFields(box);
  let saved: DesktopProxy | undefined;
  let busy = false;
  let dirty = false;
  let needsReload = false;
  function controls() {
    fields.disabled = !saved || busy || needsReload;
    save.disabled = !saved || !dirty || busy || needsReload;
    cancel.disabled = !dirty || busy || needsReload;
    retry.hidden = !desktop || busy || (!!saved && !needsReload);
    retry.textContent = dirty ? '重新读取并放弃编辑' : '重新读取上位机代理';
    f.clear.disabled = !saved?.hasPassword;
    f.credentials(!!saved?.hasPassword);
    onChange();
  }
  function setForm() {
    f.fill(saved);
    other.checked = !!saved?.otherHttp;
    dirty = false;
  }
  async function load(reload = false) {
    if (!desktop || busy || (saved && !reload)) return;
    busy = true;
    status.textContent = '正在读取上位机代理…';
    controls();
    try {
      saved = await invoke<DesktopProxy>('desktop_proxy_get');
      needsReload = false;
      setForm();
      status.textContent = saved.enabled ? '上位机代理已启用。' : '上位机代理已关闭。';
    } catch (error) {
      status.textContent = proxyError(errorCode(error), '无法读取上位机代理设置。');
    } finally {
      busy = false;
      controls();
    }
  }
  function requireReload() {
    needsReload = true;
    status.textContent = proxyErrors.PROXY_DESKTOP_REVISION_CONFLICT;
    controls();
  }
  function edited() {
    dirty = true;
    status.textContent = '有未保存的上位机代理设置。';
    controls();
  }
  save.onclick = async () => {
    if (!saved || save.disabled) return;
    const address = f.address();
    const hasAddress = !!address.host || f.port.value !== '' || f.enabled.checked;
    if ((hasAddress && !validAddress(address)) || f.port.validity.badInput) {
      status.textContent = '请填写代理主机和 1–65535 之间的整数端口。';
      return;
    }
    const username = f.clear.checked ? '' : address.username;
    const password = f.clear.checked ? '' : f.password.value || undefined;
    const hasPassword = password === undefined ? saved.hasPassword : !!password;
    if (!!username !== hasPassword || (!hasAddress && hasPassword)) {
      status.textContent = '请同时填写代理地址、用户名和密码，或选择清除已保存的代理凭据。';
      return;
    }
    busy = true;
    status.textContent = '正在保存上位机代理…';
    controls();
    try {
      saved = await invoke<DesktopProxy>('desktop_proxy_set', {
        expectedRevision: saved.revision,
        config: {
          ...address, port: hasAddress ? address.port : 0, username, ...(password === undefined ? {} : { password }),
          protocol: f.protocol.value, enabled: f.enabled.checked, otherHttp: other.checked,
        },
      });
      setForm();
      status.textContent = saved.enabled ? '上位机代理已保存并启用。' : '上位机代理已保存，当前关闭。';
    } catch (error) {
      const code = errorCode(error);
      if (code === 'PROXY_DESKTOP_REVISION_CONFLICT') requireReload();
      else status.textContent = proxyError(code, '无法保存上位机代理设置。');
    } finally {
      busy = false;
      controls();
    }
  };
  cancel.onclick = () => {
    setForm();
    status.textContent = '已取消上位机代理编辑。';
    controls();
  };
  retry.onclick = () => void load(true);
  fields.addEventListener('input', edited);
  fields.disabled = save.disabled = cancel.disabled = true;
  status.textContent = desktop ? '等待载入上位机代理。' : '请在上位机应用中配置代理。';
  return { load, requireReload, state: (): DesktopState => ({ saved, editing: dirty || busy, needsReload }) };
}

function mountDeviceProxy(box: HTMLElement, h: Hooks, desktopState: () => DesktopState, invalidateDesktopSource: () => void) {
  box.setAttribute('aria-labelledby', 'device-proxy-heading');
  box.innerHTML = `<h2 id="device-proxy-heading">网络代理 · 设备</h2>
    <p>设备额度查询和查询过程中发起的凭据续期使用此代理。管理连接、校时和固件传输保持直连。</p>
    <p data-target></p>
    <fieldset data-fields>${formFields('device')}
      <label><input data-other type="checkbox">其他 HTTP 请求使用代理（预留配置）</label>
      <p class="proxy-scope-note">当前固件只保存此偏好。</p>
      <p id="device-proxy-address-note" data-address-note class="proxy-warning" hidden></p>
    </fieldset>
    <div class="toolbar">
      <button type="button" class="primary" data-save>保存到设备</button>
      <button type="button" data-cancel>取消编辑</button>
      <button type="button" data-copy aria-describedby="device-proxy-copy-note">复制已保存的上位机代理</button>
      <button type="button" data-reload>读取设备代理</button>
      <button type="button" data-connect>打开设备管理</button>
    </div>
    <div data-recovery hidden>
      <p class="proxy-warning">重置会清空设备代理地址和凭据，设备将恢复直连。</p>
      <div class="toolbar">
        <button type="button" data-reset-proxy>重置设备代理</button>
        <button type="button" data-cancel-reset hidden>取消重置</button>
      </div>
    </div>
    <p id="device-proxy-copy-note" data-copy-note></p>
    <p data-status role="status"></p>`;
  const fields = box.querySelector<HTMLFieldSetElement>('[data-fields]')!;
  const other = box.querySelector<HTMLInputElement>('[data-other]')!;
  const save = box.querySelector<HTMLButtonElement>('[data-save]')!;
  const cancel = box.querySelector<HTMLButtonElement>('[data-cancel]')!;
  const copy = box.querySelector<HTMLButtonElement>('[data-copy]')!;
  const reload = box.querySelector<HTMLButtonElement>('[data-reload]')!;
  const connect = box.querySelector<HTMLButtonElement>('[data-connect]')!;
  const recovery = box.querySelector<HTMLElement>('[data-recovery]')!;
  const reset = box.querySelector<HTMLButtonElement>('[data-reset-proxy]')!;
  const cancelReset = box.querySelector<HTMLButtonElement>('[data-cancel-reset]')!;
  const targetText = box.querySelector<HTMLElement>('[data-target]')!;
  const copyNote = box.querySelector<HTMLElement>('[data-copy-note]')!;
  const addressNote = box.querySelector<HTMLElement>('[data-address-note]')!;
  const status = box.querySelector<HTMLElement>('[data-status]')!;
  const f = bindFields(box);
  const page = box.closest<HTMLElement>('[data-page-view]')!;
  let generation = -1;
  let saved: DeviceProxy | undefined;
  let source: DesktopProxy | undefined;
  let busy = false;
  let dirty = false;
  let requireReadback = false;
  let readAttempted = false;
  let readGeneration = 0;
  let recoveryRequired = false;
  let confirmingReset = false;
  const available = (target: DeviceTarget) => desktop && !!target.path && !!target.id && target.supportsProxy && !h.upgrading();
  const current = (target: DeviceTarget) => available(target) && target.generation === h.target().generation;
  const usesDesktopPassword = () => !!source?.hasPassword && !f.clear.checked && !f.password.value;

  function controls() {
    const target = h.target();
    const editing = available(target) && !!saved && !recoveryRequired && !busy;
    const { saved: local, editing: desktopEditing, needsReload: desktopNeedsReload } = desktopState();
    const loopback = unreachableDeviceAddress(f.host.value.trim());
    const hasDesktopPassword = usesDesktopPassword();
    const copyNeedsRefresh = hasDesktopPassword && source?.revision !== local?.revision;
    fields.disabled = !editing;
    save.disabled = !editing || !dirty || loopback || requireReadback || copyNeedsRefresh ||
      (hasDesktopPassword && (desktopEditing || desktopNeedsReload));
    cancel.disabled = !editing || !dirty;
    copy.disabled = !editing || requireReadback || desktopEditing || desktopNeedsReload ||
      !local || !validAddress(local) || local.protocol === 'https';
    reload.disabled = !available(target) || busy;
    reload.textContent = dirty ? '重新读取并放弃编辑' : '读取设备代理';
    recovery.hidden = !available(target) || !recoveryRequired;
    reset.disabled = recovery.hidden || busy;
    reset.textContent = confirmingReset ? '确认清空并关闭代理' : '重置设备代理';
    cancelReset.hidden = !confirmingReset;
    cancelReset.disabled = busy;
    connect.hidden = !!target.path;
    f.clear.disabled = !saved?.has_credentials && !source?.hasPassword;
    f.credentials(!!saved?.has_credentials, !!source?.hasPassword);
    addressNote.hidden = !loopback;
    addressNote.textContent = loopback ? proxyErrors.PROXY_LOOPBACK : '';
    if (desktopNeedsReload) {
      copyNote.textContent = '复制前请重新读取上位机代理。';
    } else if (desktopEditing && local) {
      copyNote.textContent = hasDesktopPassword
        ? '设备草稿引用了上位机保存的密码，请先保存或取消上位机编辑。'
        : '复制前请保存或取消上位机代理编辑。';
    } else if (copyNeedsRefresh) {
      copyNote.textContent = '上位机代理设置已变化。请重新复制、填写新密码，或清除设备代理凭据。';
    } else if (local?.protocol === 'https' && validAddress(local)) {
      copyNote.textContent = '上位机保存的是 HTTPS 代理，设备支持 HTTP 和 SOCKS5。';
    } else if (source) {
      copyNote.textContent = '已复制到设备草稿。选择「保存到设备」后生效。';
    } else {
      copyNote.textContent = editing && !copy.disabled ? '复制到设备草稿后可继续编辑。设备开关和使用范围分别设置。' : '';
    }
    targetText.textContent = !desktop ? '请在上位机应用中配置设备代理。' : !target.id ? '请先连接目标设备。'
      : `${target.id} · ${target.path.startsWith('lan://') ? 'LAN' : 'USB'}${!target.supportsProxy ? ' · 当前固件不支持代理设置' : ''}`;
  }
  function setForm() {
    f.fill(saved && { ...saved, protocol: saved.scheme ?? 'http' });
    other.checked = !!saved?.other_http;
    source = undefined;
    dirty = false;
  }
  async function onDevice(action: (target: DeviceTarget) => Promise<void>) {
    const target = h.target();
    if (!available(target) || busy) return;
    busy = true;
    controls();
    try {
      await h.work(async () => {
        if (current(target)) await action(target);
      });
    } finally {
      busy = false;
      controls();
    }
  }
  const get = async (target: DeviceTarget) => readDeviceProxy(await request(target.path, { op: 'proxy.get' }, target.id));
  const found = (value: DeviceProxy) => value.enabled ? '设备代理已启用。' : '设备代理已关闭。';
  function accept(value: DeviceProxy) {
    saved = value;
    recoveryRequired = false;
    confirmingReset = false;
    requireReadback = false;
    setForm();
  }
  function readFailed(code: string) {
    confirmingReset = false;
    recoveryRequired = code === 'PROXY_STORAGE_RECOVERY_REQUIRED';
    requireReadback = true;
    if (recoveryRequired) {
      saved = undefined;
      setForm();
    }
  }
  async function load() {
    const target = h.target();
    if (!available(target) || busy) return;
    // A slow settings read only locks this form. Writes still use h.work.
    const generationAtRead = readGeneration;
    busy = true;
    readAttempted = true;
    controls();
    status.textContent = '正在读取设备代理…';
    try {
      const value = await get(target);
      if (!current(target) || generationAtRead !== readGeneration) return;
      accept(value);
      status.textContent = found(value);
    } catch (error) {
      if (!current(target) || generationAtRead !== readGeneration) return;
      const code = errorCode(error);
      readFailed(code);
      status.textContent = proxyError(code, '无法读取设备代理，可重新读取。');
    } finally {
      busy = false;
      refresh();
    }
  }
  function refresh(read = false) {
    const target = h.target();
    if (target.generation !== generation) {
      generation = target.generation;
      saved = undefined;
      requireReadback = false;
      readAttempted = false;
      recoveryRequired = false;
      confirmingReset = false;
      setForm();
      status.textContent = '';
    }
    controls();
    if (h.upgrading()) {
      if (readAttempted) ++readGeneration;
      readAttempted = false;
      status.textContent = '设备固件升级期间无法管理代理。';
    } else if (!page.hidden && available(target) && !dirty && (read || !readAttempted)) {
      void load();
    }
  }
  function edited() {
    dirty = true;
    status.textContent = requireReadback ? '请重新读取设备代理后再保存。' : '有待保存到设备的代理设置。';
    controls();
  }
  copy.onclick = () => {
    const { saved: local } = desktopState();
    if (copy.disabled || !saved || !local || local.protocol === 'https') return;
    f.protocol.value = local.protocol;
    f.host.value = local.host;
    f.port.value = String(local.port);
    f.username.value = local.username;
    f.password.value = '';
    f.clear.checked = !local.hasPassword && saved.has_credentials;
    source = local;
    edited();
  };
  cancel.onclick = () => {
    setForm();
    status.textContent = requireReadback ? '请重新读取设备代理。' : '已取消设备代理编辑。';
    controls();
  };
  save.onclick = async () => {
    if (!saved || save.disabled) return;
    const address = f.address();
    if (!validAddress(address)) {
      status.textContent = '请填写代理主机和 1–65535 之间的整数端口。';
      return;
    }
    const base = {
      op: 'proxy.put' as const,
      expected_revision: saved.revision,
      ...(f.enabled.checked === saved.enabled ? {} : { enabled: f.enabled.checked }),
      ...(other.checked === saved.other_http ? {} : { other_http: other.checked }),
      scheme: f.protocol.value as DeviceProtocol,
      host: address.host,
      port: address.port,
    };
    const password = f.password.value;
    const replacing = !f.clear.checked && (!!password || usesDesktopPassword());
    const fromDesktop = usesDesktopPassword() ? source : undefined;
    if (!f.clear.checked) {
      const username = address.username;
      if ((replacing && !username) || (fromDesktop && username !== fromDesktop.username) ||
          (!replacing && username !== saved.username)) {
        status.textContent = '要更改用户名，请一起填写新密码。要移除凭据，请勾选清除。';
        return;
      }
      const invalidCredential = (value: string) => /[\u0000-\u001f\u007f]/.test(value) || new TextEncoder().encode(value).length > 255;
      if ((base.scheme === 'http' && username.includes(':')) || invalidCredential(username) || invalidCredential(password)) {
        status.textContent = '用户名和密码各限 255 字节，不可含控制字符。HTTP 用户名也不能含冒号。';
        return;
      }
    }
    const body: DeviceWrite = f.clear.checked ? { ...base, credential_action: 'clear' }
      : replacing ? { ...base, credential_action: 'replace', username: address.username, ...(password ? { password } : {}) }
      : { ...base, credential_action: 'keep' };
    await onDevice(async target => {
      status.textContent = '正在保存设备代理…';
      const send = async () => {
        if (!fromDesktop) return request(target.path, body, target.id);
        const { host, port, protocol, username } = fromDesktop;
        const reply = await invoke<DeviceReply>('device_proxy_copy_desktop', {
          path: target.path, expectedDeviceId: target.id, body,
          source: { host, port, protocol, username }, sourceRevision: fromDesktop.revision,
        });
        if (!reply.ok) throw Error(reply.error ?? 'PROXY_RESPONSE_INVALID');
        return reply.result;
      };
      try {
        const written = readDeviceProxy(await send());
        if (!current(target)) return;
        const readback = await get(target);
        if (!current(target)) return;
        if ((Object.keys(written) as (keyof DeviceProxy)[]).some(key => written[key] !== readback[key])) {
          throw Error('PROXY_READBACK_MISMATCH');
        }
        accept(readback);
        status.textContent = `已保存并回读核验。${found(readback)}`;
      } catch (error) {
        if (!current(target)) return;
        const code = errorCode(error);
        if (code === 'PROXY_SOURCE_CHANGED') invalidateDesktopSource();
        requireReadback = !['INVALID_PROXY', 'PROXY_SOURCE_CHANGED', 'PROXY_LOOPBACK', 'PROXY_COPY_HTTPS', 'PROXY_SECURE_TRANSPORT_REQUIRED'].includes(code);
        if (code === 'PROXY_STORAGE_RECOVERY_REQUIRED') readFailed(code);
        status.textContent = proxyError(code, '设备写入结果未确认。请重新读取设备代理。');
      }
    });
  };
  reset.onclick = () => {
    if (reset.disabled) return;
    if (!confirmingReset) {
      confirmingReset = true;
      controls();
      return;
    }
    void onDevice(async target => {
      confirmingReset = false;
      controls();
      status.textContent = '正在重置设备代理…';
      let written: DeviceProxy | undefined;
      let resetError = '';
      try {
        written = readDeviceProxy(await request(target.path, {
          op: 'proxy.reset', device_id: target.id, confirm: true,
        }, target.id));
      } catch (error) {
        resetError = errorCode(error);
      }
      if (!current(target)) return;
      try {
        const readback = await get(target);
        if (!current(target)) return;
        accept(readback);
        status.textContent = written && written.scheme === null && readback.scheme === null &&
          written.revision === readback.revision ? '设备代理已清空并关闭。' : `已重新读取设备代理。${found(readback)}`;
      } catch (error) {
        if (!current(target)) return;
        const code = errorCode(error);
        readFailed(code);
        status.textContent = proxyError(resetError || code, '设备重置结果未确认。请重新读取设备代理。');
      }
    });
  };
  cancelReset.onclick = () => {
    confirmingReset = false;
    controls();
  };
  reload.onclick = () => void load();
  connect.onclick = () => emitAppEvent('aqm-navigate', { page: 'devices', tab: 'connection' });
  fields.addEventListener('input', edited);
  return { refresh, controls };
}
