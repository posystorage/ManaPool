import { invoke } from '@tauri-apps/api/core';
import { publishOtaActive } from './app-events';
import { desktop, discover, request } from './transport';
import { OTA_PACKAGE_HEADER_BYTES, checkCompatibility, firmwareDeviceState, FirmwareTransfer, otaErrorMessage, recoveryResult, supportsLanOtaStreaming, supportsUsbOtaStreaming, type OtaHello, type OtaManifest, type OtaStatus } from './firmware-update-model.ts';
import './firmware-update.css';
import { OtaTrace, type DesktopBlockTiming } from './firmware-update-trace.ts';

const stages: Record<string, string> = {
  preparing: '准备写入', receiving: '传输固件', verifying: '设备正在校验',
  ready: '校验完成，即将重启', activating: '正在切换启动槽', rebooting: '设备正在重启',
  pending_verify: '新固件启动自检', failed: '升级失败', aborted: '已取消',
};
const sleep = (ms: number) => new Promise<void>(resolve => setTimeout(resolve, ms));
type PreparedPackage = { lease: string; image_sha256: string; manifest: OtaManifest };
type CheckedPackage = {
  path: string; file: File; deviceId: string; oldBoot: string; imageHash: string; lanTest: boolean;
};
type Phase = 'idle' | 'inspecting' | 'transferring' | 'cancelling' | 'activating' | 'recovering' | 'finishing';

let updating = false;
export const firmwareUpdateActive = () => updating;
export function mountFirmwareUpdate(path: () => string, romBoot?: () => Promise<string[]>) {
  const page = document.querySelector<HTMLElement>('[data-page-view="devices"]');
  const panel = page?.querySelector<HTMLElement>('[data-device-panel="maintenance"]');
  const mount = panel?.querySelector<HTMLElement>('[data-firmware-mount]');
  if (!page || !panel || !mount) return;
  const visible = () => !document.hidden && !page.hidden && !panel.hidden;
  const box = document.createElement('section');
  box.className = 'studio-box firmware-update';
  box.innerHTML = `<h2>固件升级 · 在线升级</h2>
    <p>连接 USB 或已配对的 Wi-Fi 设备，选择发布包 app.bin。确认后，设备会自动传输、校验、重启并回报自检结果。</p>
    <p id="ota-device-state" role="status">设备未连接</p>
    <section id="ota-rom-help" hidden>
      <h3>保留数据，先恢复连接</h3>
      <p>检测到 USB 下载接口时，先松开 BOOT，按 EN 重启。如果原固件能正常运行，请重新连接，使用兼容的签名包在线升级。若无法启动，请停止写入，核对本版本说明。当前未提供保留数据的有线恢复脚本。</p>
      <h3>整片擦除并初始化</h3>
      <p class="error">初始化会清除设备账号、凭据、网络与配对信息。请先备份配置并取回续期凭据。无法取回时，先确认各账号可以重新授权。</p>
      <p>确认接受数据丢失后，按同版本 README 第五节的说明，使用 <code>Flash-ManaPool-initialize.cmd</code> 和配套的 <code>ManaPool-initialization.hex</code>。此页面不会执行整片擦除。</p>
      <button type="button" id="ota-project">查看项目说明与发布附件</button>
    </section>
    <div class="firmware-files"><label>升级固件 app.bin<input id="ota-image" type="file" accept=".bin"></label></div>
    <p id="ota-package-info">尚未选择升级包</p>
    <p class="firmware-development">请选择带签名的 ManaPool OTA 发布包。分区或共享资源不匹配时，请先查阅同版本初始化说明，切勿直接擦除。</p>
    <div class="toolbar">
      <button id="ota-start" class="primary" disabled>确认升级</button>
      <button id="ota-abort" disabled>取消升级</button>
      <button id="ota-recheck" hidden>重新检查升级结果</button>
      <button id="ota-exit" hidden>退出升级</button>
    </div>
    <progress id="ota-progress" max="100" value="0" aria-label="固件传输进度"></progress>
    <p id="ota-state" role="status" aria-live="polite">请选择升级包。</p>`;
  box.insertAdjacentHTML('beforeend', `<details id="ota-trace-panel" hidden><summary>Wi-Fi 传输诊断</summary>
    <div class="toolbar"><button id="ota-test" disabled>测试 Wi-Fi 传输（3 块）</button><button id="ota-log-copy" disabled>复制耗时日志</button></div>
    <p id="ota-log-state" role="status"></p><pre id="ota-log" tabindex="0"></pre></details>`);
  mount.append(box);
  const el = <T extends HTMLElement>(id: string) => box.querySelector<T>(`#${id}`)!;
  el("ota-project").onclick = () => document.getElementById("project-link")?.click();
  const image = el<HTMLInputElement>('ota-image');
  const progress = el<HTMLProgressElement>('ota-progress');
  const setText = (id: string, text: string) => {
    const node = el(id);
    if (node.textContent !== text) node.textContent = text;
  };
  const state = (message: string) => setText('ota-state', message);
  const packageInfo = (message: string) => setText('ota-package-info', message);
  const setHidden = (id: string, hidden: boolean) => {
    const node = el(id);
    if (node.hidden !== hidden) node.hidden = hidden;
  };
  const setDisabled = (node: HTMLInputElement | HTMLButtonElement, disabled: boolean) => {
    if (node.disabled !== disabled) node.disabled = disabled;
  };
  let phase: Phase = 'idle';
  const inPhase = (value: Phase) => phase === value;
  const isActive = () => !inPhase('idle') && !inPhase('inspecting');
  let checked: CheckedPackage | undefined;
  let transfer: FirmwareTransfer | undefined;
  let lease = '';
  let checking: symbol | undefined;
  let rebootDeadline = 0;
  let activationRequested = false;
  let failureReason = '';
  let inspectAgain = false;
  let observedPath = path();
  let panelVisible = visible();
  let viewGeneration = 0;
  let pollTimer: number | undefined;
  let appConnected = false;
  let retryDeviceCheck = false;
  let readingRom = false;
  let knownPorts: string[] = [];
  let trace: OtaTrace | undefined;
  const tracePanel = el<HTMLDetailsElement>('ota-trace-panel');
  const showTrace = () => { if (trace?.available) setText('ota-log', trace.text()); };
  tracePanel.ontoggle = () => { if (tracePanel.open) showTrace(); };
  el('ota-log-copy').onclick = async () => {
    if (!trace?.available) return;
    const log = trace.text();
    setText('ota-log', log);
    try {
      await navigator.clipboard.writeText(log);
      setText('ota-log-state', '已复制耗时日志。');
    } catch {
      setText('ota-log-state', '无法访问剪贴板，可直接选中日志复制。');
    }
  };
  const canCancel = () => !!transfer?.session && !activationRequested &&
    !['activating', 'rebooting'].includes(transfer.snapshot?.state ?? '') &&
    (inPhase('transferring') || inPhase('recovering'));
  const recoveryState = (message: string) => state(failureReason ? `${failureReason}。${message}` : message);
  const awaitsBoot = () => inPhase('recovering') || inPhase('activating');
  const schedulePoll = () => {
    const needed = desktop && (awaitsBoot() || (visible() && !isActive()));
    if (!needed && pollTimer !== undefined) {
      window.clearTimeout(pollTimer);
      pollTimer = undefined;
    }
    if (!needed || pollTimer !== undefined) return;
    pollTimer = window.setTimeout(() => {
      pollTimer = undefined;
      if (awaitsBoot()) void verifyBoot();
      else if (visible() && inPhase('idle')) {
        if (retryDeviceCheck) void inspect();
        else if (!appConnected) void scanRom();
      }
      schedulePoll();
    }, 2000);
  };
  const controls = () => {
    const active = isActive();
    if (updating !== active) {
      updating = active;
      publishOtaActive(active);
    }
    setDisabled(image, !desktop || active || inPhase('inspecting'));
    setDisabled(el<HTMLButtonElement>('ota-start'), !inPhase('idle') || !checked ||
      checked.path !== path() || checked.file !== image.files?.[0]);
    setHidden('ota-trace-panel', !path().startsWith('lan://') && !trace?.available);
    setHidden('ota-test', !path().startsWith('lan://'));
    setDisabled(el<HTMLButtonElement>('ota-test'), !inPhase('idle') || !checked?.lanTest ||
      checked.path !== path() || checked.file !== image.files?.[0]);
    setDisabled(el<HTMLButtonElement>('ota-log-copy'), !trace?.available);
    setDisabled(el<HTMLButtonElement>('ota-abort'), !canCancel());
    setHidden('ota-recheck', !inPhase('recovering'));
    setDisabled(el<HTMLButtonElement>('ota-recheck'), !!checking);
    setHidden('ota-exit', !inPhase('recovering'));
    schedulePoll();
  };
  const showDevice = (hello: OtaHello, target: string) => {
    appConnected = true;
    const device = firmwareDeviceState(hello);
    retryDeviceCheck = device.retry === true;
    const version = hello.ota?.running_version ?? hello.firmware;
    setText('ota-device-state', [device.label, target.startsWith('lan://') ? 'Wi-Fi' : 'USB', hello.device_id, version]
      .filter(Boolean).join(' · '));
    setHidden('ota-rom-help', !device.blocker || retryDeviceCheck);
    return device;
  };
  const showNoApp = () => {
    setText('ota-device-state', knownPorts.length
      ? `检测到 ESP32 USB 下载接口（${knownPorts.join('、')}）`
      : '设备未连接');
    setHidden('ota-rom-help', !desktop);
  };
  const scanRom = async () => {
    if (!romBoot || !visible() || isActive() || appConnected || readingRom) return;
    const generation = viewGeneration;
    readingRom = true;
    try {
      const ports = await romBoot().catch(() => []);
      if (generation === viewGeneration && visible() && !appConnected && !isActive()) {
        knownPorts = ports;
        showNoApp();
      }
    } finally {
      readingRom = false;
      if (generation !== viewGeneration) void scanRom();
    }
  };
  const release = async (token: string) => {
    await invoke('firmware_release', { lease: token }).catch(error => {
      if (!String(error).includes('OTA_LEASE')) throw error;
    });
  };
  const prepare = async (target: string, file: File) => {
    if (file.size > 4 * 1024 * 1024 + OTA_PACKAGE_HEADER_BYTES) throw Error('升级包超过当前大小限制。');
    const bytes = new Uint8Array(await file.arrayBuffer());
    return invoke<PreparedPackage>('firmware_prepare', { path: target, image: Array.from(bytes) });
  };
  const errorText = (error: unknown) => {
    const message = error instanceof Error ? error.message : String(error);
    if (message === 'OTA_PACKAGE_HEADER') return '当前文件缺少升级包头或需要使用签名的 ManaPool OTA 格式，请选择 OTA 发布包中的 app.bin。';
    if (message === 'OTA_IMAGE_SHA256') return '固件校验失败，请重新获取 app.bin。';
    return otaErrorMessage(error);
  };
  const inspect = async () => {
    if (!desktop || !visible() || isActive()) return;
    if (inPhase('inspecting')) {
      inspectAgain = true;
      return;
    }
    phase = 'inspecting';
    checked = undefined;
    controls();
    do {
      inspectAgain = false;
      const target = path(), file = image.files?.[0];
      const generation = viewGeneration;
      const selectionMatches = () => visible() && generation === viewGeneration &&
        target === path() && file === image.files?.[0];
      try {
        if (!target) {
          appConnected = false;
          retryDeviceCheck = false;
          showNoApp();
          void scanRom();
          if (file) state('已选升级包，等待连接设备后自动检查。');
          continue;
        }
        let hello: OtaHello;
        try {
          hello = await request(target, { op: 'hello' });
        } catch {
          if (!selectionMatches()) continue;
          appConnected = false;
          retryDeviceCheck = true;
          showNoApp();
          void scanRom();
          state('未读取到设备应用固件，请恢复连接。');
          continue;
        }
        if (!selectionMatches()) continue;
        const device = showDevice(hello, target);
        if (device.blocker) {
          state(device.blocker);
          continue;
        }
        if (!file) continue;
        state('正在检查升级包和设备。');
        const prepared = await prepare(target, file);
        // Review the validated package without retaining a device configuration lock.
        await release(prepared.lease);
        if (!selectionMatches()) continue;
        checkCompatibility(prepared.manifest, hello);
        checked = {
          path: target, file, deviceId: hello.device_id!, oldBoot: hello.ota!.boot_id!,
          imageHash: prepared.image_sha256,
          lanTest: supportsLanOtaStreaming(target, hello) && prepared.manifest.size > 3 * 16 * 1024,
        };
        const version = hello.ota?.running_version ?? hello.firmware ?? '未知版本';
        packageInfo(`${version} → ${prepared.manifest.version} · ${prepared.manifest.size.toLocaleString()} 字节`);
        state('检查通过。确认升级后，设备将自动重启。');
      } catch (error) {
        if (selectionMatches()) state(errorText(error));
      }
    } while (inspectAgain && visible());
    phase = 'idle';
    controls();
  };
  const finish = async (message: string, canRetry = false) => {
    phase = 'finishing';
    controls();
    if (lease) await release(lease);
    lease = '';
    checking = undefined;
    transfer = undefined;
    const keepPackage = canRetry && checked?.path === path() && checked.file === image.files?.[0];
    if (keepPackage) {
      progress.value = 0;
    } else {
      checked = undefined;
      image.value = '';
      packageInfo('尚未选择升级包');
    }
    phase = 'idle';
    recoveryState(message);
    controls();
  };
  const verifyBoot = async () => {
    const target = checked;
    if (!target || checking || (!inPhase('activating') && !inPhase('recovering'))) return;
    const check = Symbol();
    const current = () => checking === check && checked === target && (inPhase('activating') || inPhase('recovering'));
    checking = check;
    controls();
    try {
      const candidates = [target.path];
      if (!target.path.startsWith('lan://')) {
        const devices = await discover().catch(() => []);
        candidates.push(...devices.filter(device => !device.serial || device.serial === target.deviceId).map(device => device.path));
      } else {
        const devices = await invoke<{device_id: string; host: string}[]>('lan_discover').catch(() => []);
        candidates.push(...devices.filter(device => device.device_id === target.deviceId)
          .map(device => `lan://${device.device_id}@${device.host}`));
      }
      let originalFound = false;
      for (const candidate of new Set(candidates)) {
        if (!current()) return;
        let hello: OtaHello;
        try { hello = await request(candidate, { op: 'hello' }); } catch { continue; }
        if (!current()) return;
        if (hello.device_id !== target.deviceId) continue;
        originalFound = true;
        const result = recoveryResult(hello, target.deviceId, target.oldBoot, activationRequested ? target.imageHash : undefined);
        showDevice(hello, candidate);
        if (result) {
          const canRetry = !activationRequested && candidate === target.path &&
            hello.ota?.boot_id === target.oldBoot && !firmwareDeviceState(hello).blocker;
          const retryMessage = '设备已确认结束本次升级，配置操作已恢复。可直接重新确认升级。';
          await finish(canRetry ? retryMessage : result, canRetry);
          return;
        }
        if (['pending_verify', 'local_check'].includes(hello.ota?.boot_state ?? '')) {
          recoveryState('已重新连接，新固件正在启动自检。');
        } else if (canCancel() && candidate === target.path && hello.ota?.boot_id === target.oldBoot) {
          recoveryState('已连接原设备。可以取消本次升级，设备确认清理后可立即重试。');
        } else {
          recoveryState('已连接原设备，正在等待升级、清理或重启结束。');
        }
        break;
      }
      if (!current()) return;
      if (!originalFound) {
        setText('ota-device-state', '等待原设备重新连接');
        if (inPhase('recovering')) recoveryState('等待原设备重新连接，也可以退出升级。');
      }
      if (inPhase('activating') && Date.now() >= rebootDeadline) {
        phase = 'recovering';
        recoveryState('尚未确认升级结果。重新连接后会自动检查，也可以退出升级。');
      }
    } catch (error) {
      if (checked === target && (current() || inPhase('finishing'))) {
        phase = 'recovering';
        recoveryState(errorText(error));
      }
    } finally {
      if (checking === check) {
        checking = undefined;
        controls();
      }
    }
  };
  image.onchange = () => {
    checked = undefined;
    failureReason = '';
    progress.value = 0;
    packageInfo(image.files?.[0]?.name ?? '尚未选择升级包');
    void inspect();
  };
  const start = async (test: boolean) => {
    const target = checked;
    if (!visible() || !inPhase('idle') || !target || (test && !target.lanTest) || target.path !== path() || target.file !== image.files?.[0]) return;
    if (test && !window.confirm('将写入备用应用槽的前 3 块，然后取消。确认开始 Wi-Fi 传输测试？')) return;
    phase = 'transferring';
    activationRequested = false;
    failureReason = '';
    state('正在重新核对设备与升级包。');
    controls();
    let beginSent = false;
    let autoCancelling = false;
    try {
      const prepared = await prepare(target.path, target.file);
      lease = prepared.lease;
      const firmwareInvoke = async <T>(command: string, args: Record<string, unknown>, onBlock?: (timing: DesktopBlockTiming | undefined, ok: boolean) => void) => {
        const response = await invoke<{ ok: boolean; error?: string; result: T; desktop_timing?: DesktopBlockTiming }>(command, { ...args, lease: prepared.lease });
        onBlock?.(response.desktop_timing, response.ok);
        if (!response.ok) throw Error(response.error ?? '设备拒绝升级请求');
        return response.result;
      };
      let activeTrace: OtaTrace | undefined;
      const wrapped = async (body: Record<string, unknown>) => {
        const started = performance.now();
        try {
          return await firmwareInvoke<any>('firmware_request', { request: body });
        } finally {
          if (body.op === 'ota.status') activeTrace?.statusCall(started);
        }
      };
      const hello: OtaHello = await wrapped({ op: 'hello' });
      if (target.path !== path() || hello.device_id !== target.deviceId || hello.ota?.boot_id !== target.oldBoot)
        throw Error('设备或启动会话已变化，请重新选择升级包。');
      if (prepared.image_sha256 !== target.imageHash) throw Error('升级包已变化，请重新选择。');
      checkCompatibility(prepared.manifest, hello);
      const useLan = supportsLanOtaStreaming(target.path, hello);
      if (test && !useLan) throw Error('设备当前固件不支持 Wi-Fi 二进制升级。');
      activeTrace = useLan ? new OtaTrace(prepared.manifest.version, test) : undefined;
      trace = activeTrace;
      setText('ota-log', '');
      setText('ota-log-state', '');
      if (test) tracePanel.open = true;
      const status = (s: OtaStatus) => {
        activeTrace?.status(s);
        if (tracePanel.open) showTrace();
        if (!inPhase('transferring')) return;
        const percent = Math.floor(s.next_offset / prepared.manifest.size * 100);
        if (progress.value !== percent) progress.value = percent;
        state(`${stages[s.state] ?? s.state} · ${s.next_offset.toLocaleString()} / ${s.total.toLocaleString()} 字节`);
        controls();
      };
      const currentTransfer = new FirmwareTransfer({
        request: wrapped,
        chunk: offset => invoke('firmware_chunk', { lease: prepared.lease, offset }),
        usbBlock: supportsUsbOtaStreaming(target.path, hello)
          ? (session, offset) => firmwareInvoke<{next_offset: number}>('firmware_usb_block', { session, offset })
          : undefined,
        lanBlock: useLan
          ? async (session, offset) => {
            const started = performance.now();
            let recorded = false;
            const record = (timing: DesktopBlockTiming | undefined, ok: boolean) => {
              recorded = true;
              activeTrace?.block(offset, started, timing, ok);
            };
            try {
              return await firmwareInvoke<OtaStatus>('firmware_lan_block', { session, offset }, record);
            } finally {
              if (!recorded) record(undefined, false);
              if (tracePanel.open) showTrace();
              controls();
            }
          }
          : undefined,
        status, sleep, now: () => Date.now(),
      }, prepared.manifest.size);
      transfer = currentTransfer;
      beginSent = true;
      await currentTransfer.transfer(prepared.manifest, crypto.randomUUID(), test ? 3 : undefined);
      if (!inPhase('transferring') || currentTransfer.cancelled) return;
      if (test) {
        autoCancelling = true;
        phase = 'cancelling';
        state('三块写入完成，正在取消并确认设备清理。');
        controls();
        await currentTransfer.abort();
        if (currentTransfer.snapshot?.state !== 'aborted') throw Error('设备未返回取消确认。');
        await finish('三块传输测试完成，设备已确认取消。', true);
        return;
      }
      phase = 'activating';
      rebootDeadline = Date.now() + 150_000;
      state('校验通过，设备正在重启，等待重新连接与启动自检。');
      controls();
      await currentTransfer.activate(() => { activationRequested = true; });
    } catch (error) {
      if (!inPhase('transferring') && !inPhase('activating') && !(autoCancelling && inPhase('cancelling'))) return;
      if (!beginSent) {
        await finish(errorText(error)).catch(e => {
          phase = 'recovering';
          state(errorText(e));
          controls();
        });
        return;
      }
      if (transfer) transfer.cancelled = true;
      failureReason = errorText(error);
      if (test && inPhase('transferring') && transfer?.session) {
        phase = 'cancelling';
        recoveryState('正在取消本次测试并确认设备清理。');
        controls();
        try {
          await transfer.abort();
          await finish('设备已结束本次测试，请查看耗时日志。', true);
          return;
        } catch (abortError) {
          failureReason += `。取消未确认：${errorText(abortError)}`;
        }
      }
      phase = 'recovering';
      recoveryState(canCancel() ? '可取消本次升级或退出。' : '重新连接后会自动检查，也可以退出升级。');
      controls();
    }
    void verifyBoot();
  };
  el('ota-start').onclick = () => void start(false);
  el('ota-test').onclick = () => void start(true);
  el('ota-abort').onclick = async () => {
    const target = checked;
    const currentTransfer = transfer;
    if (!canCancel() || !currentTransfer || !target) return;
    const afterFailure = inPhase('recovering');
    checking = undefined;
    phase = 'cancelling';
    recoveryState('正在取消，等待设备确认清理完成。');
    controls();
    try {
      let original: OtaHello | undefined;
      if (afterFailure) {
        const hello: OtaHello = await request(target.path, { op: 'hello' });
        if (hello.device_id !== target.deviceId || hello.ota?.boot_id !== target.oldBoot)
          throw Error('取消需要原设备和原启动会话。');
        original = hello;
      }
      await currentTransfer.abort(afterFailure ? 12_000 : undefined);
      if (original && path() === target.path) {
        showDevice({ ...original, ota: { ...original.ota, busy: false, pending: false,
          state: currentTransfer.snapshot?.state } }, target.path);
      }
      await finish(afterFailure
        ? '设备已确认取消，配置操作已恢复。可直接重新确认升级。'
        : '设备已确认取消，配置操作已恢复。', afterFailure);
    } catch (error) {
      phase = 'recovering';
      recoveryState(errorText(error));
      controls();
      void verifyBoot();
    }
  };
  el('ota-recheck').onclick = () => {
    if (inPhase('recovering')) void verifyBoot();
  };
  el('ota-exit').onclick = async () => {
    if (!inPhase('recovering')) return;
    checking = undefined;
    retryDeviceCheck = true;
    try {
      await finish('已退出升级，设备端结果未确认。重新选择升级包前，请等待设备结束当前操作。');
    } catch (error) {
      phase = 'recovering';
      state(`无法退出升级。请重试。${errorText(error)}`);
      controls();
    }
  };
  window.addEventListener('beforeunload', event => {
    if (isActive()) { event.preventDefault(); event.returnValue = ''; }
  });
  document.addEventListener('aqm-config', () => {
    const currentPath = path();
    if (observedPath === currentPath) return;
    observedPath = currentPath;
    viewGeneration++;
    appConnected = false;
    knownPorts = [];
    if (awaitsBoot()) void verifyBoot();
    else if (visible()) void inspect();
  });
  const updateVisibility = () => {
    const next = visible();
    if (panelVisible === next) return;
    panelVisible = next;
    if (!isActive()) {
      viewGeneration++;
      if (panelVisible) void inspect();
    } else if (panelVisible && awaitsBoot()) {
      void verifyBoot();
    }
    schedulePoll();
  };
  document.addEventListener('aqm-route-changed', updateVisibility);
  document.addEventListener('visibilitychange', updateVisibility);
  // Retain the package only during an active transfer or recovery wait.
  window.setInterval(() => {
    if (lease && isActive()) void invoke('firmware_chunk', { lease, offset: 0 }).catch(() => {});
  }, 60_000);
  if (!desktop) state('固件升级需要桌面应用。');
  else if (panelVisible) void inspect();
  controls();
}
