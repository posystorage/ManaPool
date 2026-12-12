import { invoke } from '@tauri-apps/api/core';
import { publishOtaActive } from './app-events';
import { desktop, discover, request } from './transport';
import { OtaRejected, OTA_PACKAGE_HEADER_BYTES, checkCompatibility, firmwareDeviceState, FirmwareTransfer, recoveryResult, supportsLanOtaStreaming, supportsUsbOtaStreaming, type OtaHello, type OtaManifest, type OtaStatus } from './firmware-update-model.ts';
import { otaFailure } from './firmware-update-errors.ts';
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
      <p>确认可以清空设备后，从对应版本的发布页下载 <code>ManaPool-initialization-windows-x64.zip</code>。包内已包含合并后的 HEX 镜像，无需另行下载。</p>
      <p>完整解压后，按同版本 README 第五节的说明让设备进入 USB BOOT 模式，双击 <code>Flash-ManaPool.cmd</code>。核对目标设备和端口后，输入 <code>Y</code> 确认整片擦除并初始化。此页面不会执行整片擦除。</p>
      <button type="button" id="ota-project">查看项目说明与发布附件</button>
    </section>
    <div class="firmware-files"><label>升级固件 app.bin<input id="ota-image" type="file" accept=".bin"></label></div>
    <p id="ota-package-info">尚未选择升级包</p>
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
  const state = (message: string) => {
    const node = el('ota-state');
    if (node.textContent === message) return;
    node.dataset.result = /^[^：]*失败：/.test(message) ? 'error' : message.startsWith('升级成功') ? 'success' : '';
    const [sentence, code] = message.split('\n错误码：', 2);
    node.replaceChildren(sentence);
    if (code) {
      const detail = document.createElement('span');
      detail.className = 'ota-error-code';
      detail.textContent = `\n错误码：${code}`;
      node.append(detail);
    }
  };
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
  let operation = '升级';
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
  const recoveryState = (message: string) => state(failureReason || message);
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
    if (file.size > 4 * 1024 * 1024 + OTA_PACKAGE_HEADER_BYTES) throw Error('升级包过大，请选择对应版本的 app.bin。');
    const bytes = new Uint8Array(await file.arrayBuffer().catch(() => {
      throw Error('无法读取升级包，请检查文件是否存在或重新选择。');
    }));
    return invoke<PreparedPackage>('firmware_prepare', { path: target, image: Array.from(bytes) });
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
        } catch (error) {
          if (!selectionMatches()) continue;
          appConnected = false;
          retryDeviceCheck = true;
          showNoApp();
          void scanRom();
          state(otaFailure(error, '设备连接'));
          continue;
        }
        if (!selectionMatches()) continue;
        const device = showDevice(hello, target);
        if (device.blocker) {
          state(device.blocker);
          continue;
        }
        if (!file) continue;
        if (!failureReason) state('正在检查升级包和设备。');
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
        recoveryState('检查通过。确认升级后，设备将自动重启。');
      } catch (error) {
        if (selectionMatches()) state(otaFailure(error, '升级包检查'));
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
    if (!keepPackage) failureReason = '';
    state(message);
    controls();
  };
  const recordTerminalFailure = (status: Pick<OtaStatus, 'state' | 'error'> | undefined) => {
    if (status?.state === 'failed' && (status.error || !failureReason)) {
      failureReason = otaFailure(status.error || '设备未提供失败原因，请重新连接后重试。', operation);
    } else if (status?.state === 'aborted' && status.error && !failureReason) {
      failureReason = otaFailure(status.error, operation);
    }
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
          const sameBoot = hello.ota?.boot_id === target.oldBoot;
          const terminal = hello.ota?.state;
          if (sameBoot && (terminal === 'failed' || terminal === 'aborted') && transfer) {
            const code = await transfer.terminalError().catch(() => undefined);
            if (!current()) return;
            recordTerminalFailure({ state: terminal, error: code });
          }
          // Cleanup and release of the package must never replace a device error.
          const outcome = (!activationRequested || sameBoot) && failureReason ? failureReason : result;
          await finish(outcome, canRetry);
          return;
        }
        if (['pending_verify', 'local_check'].includes(hello.ota?.boot_state ?? '')) {
          recoveryState('已重新连接，新固件正在启动自检。');
        } else if (canCancel() && candidate === target.path && hello.ota?.boot_id === target.oldBoot) {
          recoveryState('升级尚未结束，可取消本次升级。');
        } else {
          recoveryState('正在等待设备返回升级结果。');
        }
        break;
      }
      if (!current()) return;
      if (!originalFound) {
        setText('ota-device-state', '等待原设备重新连接');
        if (inPhase('recovering')) recoveryState('升级结果待确认，请重新连接原设备。');
      }
      if (inPhase('activating') && Date.now() >= rebootDeadline) {
        phase = 'recovering';
        recoveryState('升级结果待确认，请重新连接原设备。');
      }
    } catch (error) {
      if (checked === target && (current() || inPhase('finishing'))) {
        phase = 'recovering';
        recoveryState(otaFailure(error, '升级结果检查'));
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
    operation = test ? 'Wi-Fi 传输测试' : '升级';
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
        if (!response.ok) throw new OtaRejected(response.error || '设备拒绝升级请求。');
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
        throw Error('设备已更换或重启，请重新选择升级包。');
      if (prepared.image_sha256 !== target.imageHash) throw Error('升级包已变化，请重新选择。');
      checkCompatibility(prepared.manifest, hello);
      const useLan = supportsLanOtaStreaming(target.path, hello);
      if (test && !useLan) throw Error('当前固件不支持 Wi-Fi 传输测试。');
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
        if (s.state === 'failed') state(otaFailure(s.error || '设备未提供失败原因，请重新连接后重试。', operation));
        else state(`${stages[s.state] ?? s.state} · ${s.next_offset.toLocaleString()} / ${s.total.toLocaleString()} 字节`);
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
        state('传输测试完成，正在结束测试。');
        controls();
        await currentTransfer.abort();
        recordTerminalFailure(currentTransfer.snapshot);
        await finish(failureReason || 'Wi-Fi 传输测试成功，未切换固件。', true);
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
        failureReason = otaFailure(error, operation);
        await finish(failureReason).catch(() => {
          phase = 'recovering';
          state(failureReason);
          controls();
        });
        return;
      }
      if (error instanceof OtaRejected) activationRequested = false;
      if (transfer) transfer.cancelled = true;
      failureReason = otaFailure(error, operation);
      if (test && inPhase('transferring') && transfer?.session) {
        phase = 'cancelling';
        state(failureReason);
        controls();
        try {
          await transfer.abort();
          recordTerminalFailure(transfer.snapshot);
          await finish(failureReason, true);
          return;
        } catch {
          // Keep the cause of the failed test while polling for completion.
        }
      }
      phase = 'recovering';
      state(failureReason);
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
    state('正在取消升级。');
    controls();
    try {
      let original: OtaHello | undefined;
      if (afterFailure) {
        const hello: OtaHello = await request(target.path, { op: 'hello' });
        if (hello.device_id !== target.deviceId || hello.ota?.boot_id !== target.oldBoot)
          throw Error('设备已更换或重启，请检查原设备的升级状态。');
        original = hello;
      }
      await currentTransfer.abort(afterFailure ? 12_000 : undefined);
      if (original && path() === target.path) {
        showDevice({ ...original, ota: { ...original.ota, busy: false, pending: false,
          state: currentTransfer.snapshot?.state } }, target.path);
      }
      recordTerminalFailure(currentTransfer.snapshot);
      await finish(failureReason || '升级已取消。', afterFailure || !!failureReason);
    } catch (error) {
      phase = 'recovering';
      state(otaFailure(error, '取消升级'));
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
      await finish('已退出升级，设备端结果未确认。');
    } catch (error) {
      phase = 'recovering';
      state(otaFailure(error, '退出升级'));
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
    if (!isActive()) failureReason = '';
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
