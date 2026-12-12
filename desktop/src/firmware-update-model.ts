import { compatibilityFields, otaErrorMessage } from './firmware-update-errors.ts';

export const OTA_PACKAGE_HEADER_BYTES = 184 + 65 + 64;
const OTA_SIGNATURE_ALGORITHM = 'ecdsa-p256-sha256';
const sha256Pattern = /^[0-9a-f]{64}$/;

export type OtaManifest = {
  schema: number; product: string; board_id: string; target: string; version: string;
  size: number; sha256: string; baseline_id: string; layout_id: string;
  config_schema: number; ota_protocol: number; resource_sha256: string;
  signature_algorithm: string; signing_key_sha256: string; signature: string;
};
export type OtaStatus = {
  state: string; session: string; boot_id: string; next_offset: number; total: number;
  chunk_size: number; error?: string; can_cancel?: boolean; pending?: boolean;
  accepted_bytes?: number; write_window?: number;
  timing?: { offset: number; length: number; recv_us: number; auth_us: number; queue_us: number };
  completed_blocks?: Array<{ offset: number; length: number; wait_us: number; flash_us: number; hash_us: number }>;
};
export type OtaHello = {
  device_id?: string;
  firmware?: string;
  ota?: Partial<OtaManifest> & {
    desktop_confirmation?: boolean;
    boot_id?: string;
    boot_state?: string;
    boot_failed_checks?: string[];
    busy?: boolean;
    pending?: boolean;
    state?: string;
    running_version?: string;
    running_sha256?: string;
    ota_signed_release?: boolean;
    usb_stream_v2?: boolean;
    lan_binary_v1?: boolean;
  };
};
export type OtaIO = {
  request: (body: Record<string, unknown>) => Promise<any>;
  chunk: (offset: number) => Promise<{offset:number;length:number;sha256:string;data:string}>;
  usbBlock?: (session: string, offset: number) => Promise<{next_offset: number}>;
  lanBlock?: (session: string, offset: number) => Promise<OtaStatus>;
  status: (value: OtaStatus) => void;
  sleep: (ms: number) => Promise<void>;
  now: () => number;
};
export function supportsUsbOtaStreaming(path: string, hello: OtaHello) {
  return path !== '' && !path.startsWith('lan://') && hello.ota?.usb_stream_v2 === true;
}
export function supportsLanOtaStreaming(path: string, hello: OtaHello) {
  return path.startsWith('lan://') && hello.ota?.lan_binary_v1 === true;
}
// A connection path can be reused by another device. Release the desktop lock
// only from explicit, idle evidence belonging to the original device and boot.
export function recoveryResult(hello: OtaHello, deviceId: string, oldBoot: string, expectedHash: string | undefined): string | undefined {
  const o=hello?.ota;
  if(!deviceId || !oldBoot || hello?.device_id!==deviceId || !o || typeof o.boot_id!=='string' || !o.boot_id || o.busy!==false || o.pending!==false) return;
  if (!['idle', 'aborted', 'failed'].includes(o.state ?? '')) return;
  if (o.boot_id === oldBoot) {
    if (o.state === 'aborted') return '升级已取消。';
    return o.state === 'failed' ? '升级失败：设备未提供失败原因，请重新连接后重试。' : '升级失败：设备未启动新固件。';
  }
  if (o.boot_state === 'rolled_back') return `升级失败：新固件未通过启动自检，已回滚到原版本${bootChecks(hello)}。`;
  if (o.boot_state === 'failed') return `升级失败：新固件启动自检失败${bootChecks(hello)}。`;
  if (o.boot_state !== 'confirmed') return;
  if (!expectedHash) return '升级失败：设备在切换固件前重启，请重新升级。';
  if (!o.running_sha256) return;
  return o.running_sha256 === expectedHash
    ? (o.running_version ? `升级成功 · ${o.running_version}` : '升级成功')
    : '升级失败：设备重启后运行的固件与所选升级包不一致。';
}
function bootChecks(hello: OtaHello) {
  const checks = hello.ota?.boot_failed_checks;
  if (!Array.isArray(checks)) return '';
  const names = new Map([
    ['ui', '界面'], ['fonts', '字体'], ['resources', '共享资源'], ['settings', '配置'],
    ['management', '管理服务'], ['heap', '可用内存'],
  ]);
  const labels = checks.filter(check => typeof check === 'string' && check.length > 0)
    .map(check => names.get(check) ?? check);
  return labels.length ? `（${labels.join('、')}）` : '';
}
export function firmwareDeviceState(hello: OtaHello): { label: string; blocker?: string; retry?: boolean } {
  const o = hello?.ota;
  const initialize = '如需 USB BOOT 初始化，请先备份配置并取回续期凭据。初始化会整片擦除设备。';
  if (!o || o.ota_protocol !== 2)
    return { label: '已连接 · 旧固件', blocker: '当前固件不支持本版在线升级。' + initialize };
  if (o.baseline_id !== 'aqm-s3-flex-v2' || o.layout_id !== 'aqm-app4x2-res7-cfgflex-v2')
    return { label: '已连接 · 分区布局不匹配', blocker: '固件分区与设备不匹配，请核对发布版本。' + initialize };
  if (o.desktop_confirmation !== true)
    return { label: '已连接 · 旧版 OTA', blocker: '此固件仍需设备屏幕确认。请使用与当前固件配套的旧版上位机升级。' };
  if (!hello.device_id || typeof o.boot_id !== 'string' || !o.boot_id)
    return { label: '已连接 · 身份不完整', blocker: '设备或启动身份缺失，请重新连接后检查。', retry: true };
  if (o.boot_state === 'failed')
    return { label: `已连接 · 启动自检失败${bootChecks(hello)}`, blocker: '设备启动自检失败，请检查设备状态。' };
  if (o.boot_state !== 'confirmed' && o.boot_state !== 'rolled_back')
    return { label: '已连接 · 正在启动自检', blocker: '请等待设备完成启动自检。', retry: true };
  if (o.busy !== false || o.pending !== false)
    return { label: '已连接 · 升级服务忙碌', blocker: '设备正忙，请稍后重试。', retry: true };
  if (o.ota_signed_release !== true || o.signature_algorithm !== OTA_SIGNATURE_ALGORITHM ||
      typeof o.signing_key_sha256 !== 'string' || !sha256Pattern.test(o.signing_key_sha256))
    return { label: '已连接 · 无可用签名公钥', blocker: '设备没有可用的 ManaPool 签名公钥。' + initialize };
  if (o.boot_state === 'rolled_back')
    return { label: `已连接 · 已回滚，可升级${bootChecks(hello)}` };
  return { label: '已连接 · 可升级' };
}
export function checkCompatibility(m: OtaManifest, hello: OtaHello) {
  const state = firmwareDeviceState(hello);
  if (state.blocker) throw Error(state.blocker);
  const o = hello.ota!;
  for (const key of Object.keys(compatibilityFields) as Array<keyof typeof compatibilityFields>)
    if (o[key] !== m[key]) throw Error(`升级包的${compatibilityFields[key]}与设备不匹配，请核对发布版本。`);
  if (m.signature_algorithm !== OTA_SIGNATURE_ALGORITHM || !/^[0-9a-f]{128}$/.test(m.signature))
    throw Error('升级包缺少有效的签名信息。');
  if (m.signing_key_sha256 !== o.signing_key_sha256)
    throw Error('升级包的签名公钥与设备信任的公钥不匹配。');
}

// A negative response is conclusive. Losing the connection during restart is not.
export class OtaRejected extends Error {}

export class FirmwareTransfer {
  session = ''; boot = ''; cancelled = false; snapshot: OtaStatus | undefined;
  private io: OtaIO; private size: number; private inProgress = false; private aborting: Promise<void> | undefined;
  private usbBlockInFlight: ReturnType<NonNullable<OtaIO['usbBlock']>> | undefined;
  private lanBlockInFlight: ReturnType<NonNullable<OtaIO['lanBlock']>> | undefined;
  constructor(io: OtaIO, size: number) { this.io = io; this.size = size; }
  private accept(s: OtaStatus, allowTerminal=false) {
    if (!s || typeof s.session !== 'string' || !s.session || typeof s.boot_id !== 'string' || !s.boot_id)
      throw Error('OTA_STATUS_INVALID');
    if (this.session && (s.session !== this.session || s.boot_id !== this.boot)) throw Error('设备已重启或升级会话已变更，请重新开始。');
    if (!Number.isSafeInteger(s.next_offset) || s.next_offset < 0 || s.next_offset > this.size || s.total !== this.size)
      throw Error('OTA_OFFSET_INVALID');
    if(this.snapshot && s.next_offset<this.snapshot.next_offset) throw Error('OTA_OFFSET_REGRESSION');
    this.session=s.session; this.boot=s.boot_id; this.snapshot=s; this.io.status(s);
    if (!allowTerminal && (s.state === 'failed' || s.state === 'aborted')) throw Error(s.error || (s.state === 'aborted' ? '升级已取消' : '设备未提供失败原因，请重新连接后重试。'));
    return s;
  }
  private async read() {
    let last:unknown;
    for(let i=0;i<3;i++) {
      let result:OtaStatus;
      try { result=await this.io.request({op:'ota.status',session:this.session}); }
      catch(e) { last=e; await this.io.sleep(500); continue; }
      this.checkCancelled();
      return this.accept(result);
    }
    throw last;
  }
  private async waitFor(predicate: (s: OtaStatus) => boolean, ms = 150_000, pollMs = 300) {
    const deadline=this.io.now()+ms;
    while(this.io.now()<deadline) {
      if (this.cancelled) throw Error('升级已请求取消');
      const s=await this.read(); if(predicate(s)) return s;
      await this.io.sleep(pollMs);
    }
    throw Error('等待设备响应超时，请检查设备连接。');
  }
  private checkCancelled() {
    if (this.cancelled) throw Error('升级已请求取消');
  }
  private async writeUsbBlock(s: OtaStatus, block: NonNullable<OtaIO['usbBlock']>) {
    const offset = s.next_offset;
    const end = Math.min(offset + 4096, this.size);
    const label = `USB 固件区块 ${Math.floor(offset / 4096) + 1}`;
    let reason: unknown;
    for (let attempt = 0; attempt < 3; attempt++) {
      this.checkCancelled();
      let ack: {next_offset: number} | undefined;
      try {
        this.usbBlockInFlight = block(this.session, offset);
        ack = await this.usbBlockInFlight;
      } catch (error) {
        // An interrupted block can still commit after the native call fails.
        reason = error;
      } finally {
        this.usbBlockInFlight = undefined;
      }
      this.checkCancelled();
      if (ack) {
        if (ack.next_offset !== end) throw Error('OTA_UNEXPECTED_COMMIT');
        return this.accept({ ...s, next_offset: end, accepted_bytes: end, pending: false });
      }
      try {
        s = await this.waitFor(v => v.state === 'receiving' && v.pending === false, 30_000, 40);
      } catch (error) {
        this.checkCancelled();
        const statusError = otaErrorMessage(error);
        if (this.snapshot?.state === 'failed' || this.snapshot?.state === 'aborted') throw Error(`${label}：${statusError}`, { cause: error });
        throw Error(`${label}：${otaErrorMessage(reason)}\n查询设备状态失败：${statusError}`, { cause: reason ?? error });
      }
      if (s.next_offset === end) return s;
      if (s.next_offset !== offset) throw Error('OTA_UNEXPECTED_COMMIT');
      await this.io.sleep(350);
    }
    throw Error(`${label}连续 3 次未提交：${otaErrorMessage(reason)}`, { cause: reason });
  }
  async transfer(manifest: OtaManifest, requestId: string, testBlocks?: number) {
    if(this.inProgress) throw Error('升级任务已在运行');
    this.inProgress=true;
    try {
      // Retrying the SAME begin id must never erase the slot a second time.
      let first: OtaStatus;
      const usbBlock = this.io.usbBlock;
      const lanBlock = this.io.lanBlock;
      const blockSize = lanBlock ? 16 * 1024 : 4096;
      if (testBlocks !== undefined) {
        if (!lanBlock) throw Error('请通过 Wi-Fi 连接支持传输测试的设备。');
        if (!Number.isSafeInteger(testBlocks) || testBlocks < 1 || testBlocks * blockSize >= this.size)
          throw Error('测试数据量无效，请检查固件大小。');
      }
      const end = testBlocks === undefined ? this.size : testBlocks * blockSize;
      const begin = {op:'ota.begin',client_request_id:requestId,manifest,confirmation:true,
        ...(usbBlock ? {usb_stream:true} : {}), ...(lanBlock ? {lan_binary:true} : {})};
      try { first=await this.io.request(begin); }
      catch (error) {
        if (error instanceof OtaRejected) throw error;
        first=await this.io.request(begin);
      }
      this.accept(first);
      let s=await this.waitFor(s=>s.state==='receiving' && (!usbBlock || s.pending===false));
      if(s.chunk_size!==blockSize || (lanBlock && s.write_window !== 2)) throw Error('OTA_CHUNK_SIZE');
      let accepted = s.next_offset;
      const pipelined = !usbBlock && s.write_window === 2;
      while (accepted < end) {
        this.checkCancelled();
        if (pipelined && accepted - s.next_offset >= 2 * blockSize) {
          s = await this.waitFor(v => accepted - v.next_offset < 2 * blockSize, 30_000, 40);
        }
        const offset = accepted;
        if(offset%blockSize!==0) throw Error('OTA_OFFSET_ALIGNMENT');
        if (usbBlock) {
          s = await this.writeUsbBlock(s, usbBlock);
          accepted = s.next_offset;
          continue;
        }
        const length = Math.min(blockSize, this.size - offset);
        const c = lanBlock ? undefined : await this.io.chunk(offset);
        if (c && (c.offset !== offset || c.length !== length || c.data.length !== length * 2)) throw Error('OTA_CHUNK_INVALID');
        const label = `区块 ${Math.floor(offset / blockSize) + 1}（偏移 ${offset}）`;
        let reason: unknown;
        let committed=false;
        for(let attempt=0;attempt<3&&!committed;attempt++) {
          this.checkCancelled();
          let ack: OtaStatus | undefined;
          try {
            if (lanBlock) {
              this.lanBlockInFlight = lanBlock(this.session, offset);
              ack = await this.lanBlockInFlight;
            } else {
              ack = await this.io.request({op:'ota.write',session:this.session,...c});
            }
          } catch (error) { reason = error; }
          finally { this.lanBlockInFlight = undefined; }
          this.checkCancelled();
          try {
            s = pipelined
              ? (ack ? this.accept(ack) : await this.read())
              : await this.waitFor(v => !v.pending && (v.next_offset > offset || v.state === 'receiving'), 30_000, 40);
          } catch (error) {
            this.checkCancelled();
            const statusError = otaErrorMessage(error);
            if (this.snapshot?.state === 'failed' || this.snapshot?.state === 'aborted') throw Error(`${label}：${statusError}`, { cause: error });
            throw Error(`${label}：${otaErrorMessage(reason)}\n查询设备状态失败：${statusError}`, { cause: reason ?? error });
          }
          if (pipelined) {
            if (!Number.isSafeInteger(s.accepted_bytes) || s.accepted_bytes! < s.next_offset)
              throw Error('OTA_ACCEPTED_OFFSET_INVALID');
          }
          const acceptedOffset = pipelined ? s.accepted_bytes : s.next_offset;
          if (acceptedOffset === offset + length) committed = true;
          else if (acceptedOffset !== offset) throw Error('OTA_UNEXPECTED_COMMIT');
          if (!committed) await this.io.sleep(pipelined ? 40 : 350);
        }
        if (!committed) {
          reason ??= '设备未能写入固件，请检查设备连接。';
          throw Error(`${label}连续 3 次未提交：${otaErrorMessage(reason)}`, { cause: reason });
        }
        accepted = offset + length;
      }
      if (pipelined) s = await this.waitFor(v => v.next_offset === end && !v.pending, 30_000, 40);
      this.checkCancelled();
      if (testBlocks !== undefined) return s;
      try { await this.io.request({op:'ota.finalize',session:this.session}); }
      catch (error) {
        const current = await this.read().catch(statusError => {
          if (this.cancelled || this.snapshot?.state === 'failed' || this.snapshot?.state === 'aborted') throw statusError;
          throw error;
        });
        if (!['verifying', 'ready'].includes(current.state)) throw error;
      }
      return await this.waitFor(s=>s.state==='ready');
    } finally { this.inProgress=false; }
  }
  abort(timeoutMs = 150_000): Promise<void> {
    this.cancelled=true;
    if(this.aborting)return this.aborting;
    this.aborting=this.finishAbort(timeoutMs).finally(()=>{this.aborting=undefined;});return this.aborting;
  }
  private async finishAbort(timeoutMs: number) {
    if(!this.session)throw Error('设备尚未确认升级，请稍后再试。');
    await this.usbBlockInFlight?.catch(() => {});
    await this.lanBlockInFlight?.catch(() => {});
    const deadline=this.io.now()+timeoutMs;let sent=false;
    while(this.io.now()<deadline){
      let raw:OtaStatus;
      try { raw=await this.io.request({op:'ota.status',session:this.session}); }
      catch { await this.io.sleep(500);continue; }
      const s=this.accept(raw,true);
      if(['aborted','failed'].includes(s.state)&&s.pending===false)return;
      if(['activating','rebooting'].includes(s.state))throw Error('设备已进入重启阶段，不能取消');
      if(s.can_cancel&&!s.pending&&!sent){
        try { await this.io.request({op:'ota.abort',session:this.session});sent=true; }
        catch (error) {
          const message = error instanceof Error ? error.message : String(error);
          if (message === 'OTA_SESSION_OR_SOURCE' || message === 'USB_DISCONNECTED') throw Error(otaErrorMessage(error));
          /* Read status before another cancel attempt. */
        }
      }
      await this.io.sleep(300);
    }
    throw Error('取消结果待确认，请重新连接设备。');
  }
  // hello reports the terminal state but not its reason. Read only this
  // session's status if an activation ACK or the last status response was lost.
  async terminalError(): Promise<string | undefined> {
    if (this.snapshot && ['failed', 'aborted'].includes(this.snapshot.state) && this.snapshot.error) return this.snapshot.error;
    if (!this.session) return;
    const s: OtaStatus = await this.io.request({op: 'ota.status', session: this.session});
    if (s?.session === this.session && s.boot_id === this.boot && ['failed', 'aborted'].includes(s.state)) return s.error;
  }
  async activate(onRequest?: () => void) {
    const s=await this.read(); if(s.state!=='ready') throw Error('固件尚未完成校验');
    this.checkCancelled();
    // Once sent, transport loss means unknown outcome; the caller must verify the running image.
    onRequest?.();
    try {
      await this.io.request({op:'ota.activate',session:this.session,confirmation:true});
    } catch (error) {
      if (error instanceof OtaRejected) throw error;
      // Reconnect and verify the boot even when the activation ACK is lost.
    }
  }
}
