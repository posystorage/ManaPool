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
  if(o.boot_id===oldBoot) {
    if(['idle','aborted','failed'].includes(o.state??'')) return o.state==='failed' ? '设备已结束失败的升级，配置操作已恢复；请重新选择升级包' : '设备已确认升级未运行，配置操作已恢复；请重新选择升级包';
    return;
  }
  if(!['idle','aborted','failed'].includes(o.state??''))return;
  if(o.boot_state==='rolled_back') return `新固件未通过启动自检，设备已回滚；配置操作已恢复${bootChecks(hello)}`;
  if(o.boot_state==='failed') return `新固件启动自检失败，请通过 USB BOOT 恢复${bootChecks(hello)}`;
  if(o.boot_state!=='confirmed') return;
  if(!expectedHash) return '设备已重新启动并通过自检，升级在请求激活前中断。请重新选择升级包。';
  return o.running_sha256===expectedHash ? `升级成功 · ${o.running_version??''}` : '设备已重启并完成自检，仍运行其他镜像；未判定升级成功，配置操作已恢复';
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
  return labels.length ? ` · 自检失败项 ${labels.join('、')}` : '';
}
export function firmwareDeviceState(hello: OtaHello): { label: string; blocker?: string; retry?: boolean } {
  const o = hello?.ota;
  if (!o || o.ota_protocol !== 2)
    return { label: '已连接 · 旧固件', blocker: '请先备份设备配置，再按 ManaPool 首次初始化说明通过 USB BOOT 整片擦除并安装支持签名升级的固件。' };
  if (o.baseline_id !== 'aqm-s3-flex-v2' || o.layout_id !== 'aqm-app4x2-res7-cfgflex-v2')
    return { label: '已连接 · 分区布局不匹配', blocker: '请先备份设备配置，再按 ManaPool 首次初始化说明通过 USB BOOT 整片擦除并写入对应布局。' };
  if (o.desktop_confirmation !== true)
    return { label: '已连接 · 旧版 OTA', blocker: '此固件仍需设备屏幕确认。可使用与当前固件配套的旧版上位机升级，或通过 USB BOOT 恢复。' };
  if (!hello.device_id || typeof o.boot_id !== 'string' || !o.boot_id)
    return { label: '已连接 · 身份不完整', blocker: '设备或启动身份缺失，请重新连接后检查。', retry: true };
  if (o.boot_state === 'failed')
    return { label: `已连接 · 启动自检失败${bootChecks(hello)}`, blocker: '设备启动自检失败，请通过 USB BOOT 恢复。' };
  if (o.boot_state !== 'confirmed' && o.boot_state !== 'rolled_back')
    return { label: '已连接 · 正在启动自检', blocker: '请等待设备完成启动自检。', retry: true };
  if (o.busy !== false || o.pending !== false)
    return { label: '已连接 · 升级服务忙碌', blocker: '请等待设备完成当前升级或清理。', retry: true };
  if (o.ota_signed_release !== true || o.signature_algorithm !== OTA_SIGNATURE_ALGORITHM ||
      typeof o.signing_key_sha256 !== 'string' || !sha256Pattern.test(o.signing_key_sha256))
    return { label: '已连接 · 无可用签名公钥', blocker: '设备没有可用的 ManaPool 签名公钥，请按首次初始化说明更新固件。' };
  if (o.boot_state === 'rolled_back')
    return { label: `已连接 · 已回滚，可升级${bootChecks(hello)}` };
  return { label: '已连接 · 可升级' };
}
export function checkCompatibility(m: OtaManifest, hello: OtaHello) {
  const state = firmwareDeviceState(hello);
  if (state.blocker) throw Error(state.blocker);
  const o = hello.ota!;
  for (const key of ['product','ota_protocol','board_id','target','baseline_id','layout_id','config_schema','resource_sha256'] as const)
    if (o[key] !== m[key]) throw Error(`升级包与设备不匹配：${key}；需要对应基线的发布包`);
  if (m.signature_algorithm !== OTA_SIGNATURE_ALGORITHM || !/^[0-9a-f]{128}$/.test(m.signature))
    throw Error('升级包缺少有效的签名信息。');
  if (m.signing_key_sha256 !== o.signing_key_sha256)
    throw Error('升级包的签名公钥与设备信任的公钥不匹配。');
}

const otaFailures: Record<string, string> = {
  SIGNED_RELEASE_REQUIRED: '设备仅接受带发行者签名的 ManaPool 升级包',
  OTA_SIGNING_KEY_UNCONFIGURED: '设备没有可用的 ManaPool 签名公钥',
  OTA_SIGNING_KEY_MISMATCH: '升级包的签名公钥与设备信任的公钥不匹配',
  OTA_SIGNATURE_INVALID: '升级包签名校验失败，请重新获取 ManaPool OTA 发布包',
  OTA_USB_BLOCK_REJECTED: '设备拒绝了区块，固件未返回详细原因',
  OTA_USB_SESSION_OR_OWNER: '设备拒绝了当前 USB 升级会话',
  OTA_USB_BLOCK_POSITION: '区块编号、偏移或接收状态不匹配',
  OTA_USB_BLOCK_SEQUENCE: '区块数据帧不完整或顺序错误',
  OTA_USB_BLOCK_CRC32: '设备检测到区块 CRC32 校验失败',
  OTA_USB_BLOCK_BUSY: '设备写入队列忙，未接受当前区块',
  OTA_USB_FLASH_WRITE: '设备写入 Flash 失败',
  OTA_USB_FLASH_TIMEOUT: '设备等待 Flash 写入完成超时',
  OTA_USB_BLOCK_END_FORMAT: '设备收到格式错误的区块结束帧',
  OTA_USB_WRITE: 'USB HID 写入失败',
  OTA_USB_SHORT_WRITE: 'USB HID 报告未完整写入',
  OTA_USB_READ: 'USB HID 读取区块确认失败',
  OTA_USB_RESULT_TIMEOUT: '等待设备的区块确认超时',
  OTA_USB_RESULT_FORMAT: '设备返回的区块确认格式或编号错误',
  OTA_USB_RESULT_OFFSET: '设备返回的区块提交偏移不符',
  OTA_LAN_BINARY_UNAVAILABLE: '设备当前固件不支持 Wi-Fi 二进制升级',
  CHUNK_CRC32_MISMATCH: '设备检测到 Wi-Fi 区块 CRC32 校验失败',
  OTA_USB_TASK: '上位机 USB 传输任务异常中止',
  OTA_UNEXPECTED_COMMIT: '设备报告了意外的区块提交偏移',
  OTA_SESSION_OR_SOURCE: '设备已更换 USB 连接或升级会话',
  USB_DISCONNECTED: '原 USB 升级连接已断开',
  LAN_OFFLINE: '无法连接局域网设备',
  LAN_REQUEST_BODY_TIMEOUT: '设备未收齐本区块的请求，未执行写入',
  LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY: '局域网请求中断，设备结果未确认',
};

export function otaErrorMessage(error: unknown) {
  const message = error instanceof Error ? error.message : String(error);
  const resultCodePrefix = 'OTA_USB_RESULT_CODE:';
  if (message.startsWith('WRITE:')) return `设备写入 Flash 失败（${message.slice(6)}）`;
  if (message.startsWith(resultCodePrefix)) return `设备返回未知的 USB 区块结果码（${message.slice(resultCodePrefix.length)}）`;
  return Object.hasOwn(otaFailures, message) ? otaFailures[message] : message;
}

export class FirmwareTransfer {
  session = ''; boot = ''; cancelled = false; snapshot: OtaStatus | undefined;
  private io: OtaIO; private size: number; private inProgress = false; private aborting: Promise<void> | undefined;
  private usbBlockInFlight: ReturnType<NonNullable<OtaIO['usbBlock']>> | undefined;
  private lanBlockInFlight: ReturnType<NonNullable<OtaIO['lanBlock']>> | undefined;
  constructor(io: OtaIO, size: number) { this.io = io; this.size = size; }
  private accept(s: OtaStatus, allowTerminal=false) {
    if (!s || typeof s.session !== 'string' || !s.session || typeof s.boot_id !== 'string' || !s.boot_id)
      throw Error('OTA_STATUS_INVALID');
    if (this.session && (s.session !== this.session || s.boot_id !== this.boot)) throw Error('设备或升级会话已重启，请重新开始');
    if (!Number.isSafeInteger(s.next_offset) || s.next_offset < 0 || s.next_offset > this.size || s.total !== this.size)
      throw Error('OTA_OFFSET_INVALID');
    if(this.snapshot && s.next_offset<this.snapshot.next_offset) throw Error('OTA_OFFSET_REGRESSION');
    this.session=s.session; this.boot=s.boot_id; this.snapshot=s; this.io.status(s);
    if (!allowTerminal && (s.state === 'failed' || s.state === 'aborted')) throw Error(s.error || (s.state === 'aborted' ? '升级已取消' : '设备升级失败'));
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
    throw Error('设备未在限定时间完成当前阶段；请检查设备状态');
  }
  private checkCancelled() {
    if (this.cancelled) throw Error('升级已请求取消');
  }
  private async writeUsbBlock(s: OtaStatus, block: NonNullable<OtaIO['usbBlock']>) {
    const offset = s.next_offset;
    const end = Math.min(offset + 4096, this.size);
    const label = `USB 固件区块 ${Math.floor(offset / 4096) + 1}`;
    let reason = '';
    for (let attempt = 0; attempt < 3; attempt++) {
      this.checkCancelled();
      let ack: {next_offset: number} | undefined;
      try {
        this.usbBlockInFlight = block(this.session, offset);
        ack = await this.usbBlockInFlight;
      } catch (error) {
        // An interrupted block can still commit after the native call fails.
        reason = otaErrorMessage(error);
      } finally {
        this.usbBlockInFlight = undefined;
      }
      this.checkCancelled();
      if (ack) {
        if (ack.next_offset !== end) throw Error(`${label}：${otaErrorMessage('OTA_UNEXPECTED_COMMIT')}`);
        return this.accept({ ...s, next_offset: end, accepted_bytes: end, pending: false });
      }
      try {
        s = await this.waitFor(v => v.state === 'receiving' && v.pending === false, 30_000, 40);
      } catch (error) {
        this.checkCancelled();
        const statusError = otaErrorMessage(error);
        if (this.snapshot?.state === 'failed' || this.snapshot?.state === 'aborted') throw Error(`${label}：${statusError}`);
        throw Error(`${label}：${reason}。查询设备状态失败：${statusError}`);
      }
      if (s.next_offset === end) return s;
      if (s.next_offset !== offset) throw Error(`${label}：${otaErrorMessage('OTA_UNEXPECTED_COMMIT')}`);
      await this.io.sleep(350);
    }
    throw Error(`${label}连续 3 次未提交：${reason}`);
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
      if (testBlocks !== undefined && (!lanBlock || !Number.isSafeInteger(testBlocks) || testBlocks < 1 ||
          testBlocks * blockSize >= this.size)) {
        throw Error('临时测试需要 Wi-Fi 二进制升级，并且测试区块不能覆盖整个镜像。');
      }
      const end = testBlocks === undefined ? this.size : testBlocks * blockSize;
      const begin = {op:'ota.begin',client_request_id:requestId,manifest,confirmation:true,
        ...(usbBlock ? {usb_stream:true} : {}), ...(lanBlock ? {lan_binary:true} : {})};
      try { first=await this.io.request(begin); }
      catch { first=await this.io.request(begin); }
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
        let reason = '设备尚未提交当前区块';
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
          } catch (error) { reason = otaErrorMessage(error); }
          finally { this.lanBlockInFlight = undefined; }
          this.checkCancelled();
          try {
            s = pipelined
              ? (ack ? this.accept(ack) : await this.read())
              : await this.waitFor(v => !v.pending && (v.next_offset > offset || v.state === 'receiving'), 30_000, 40);
          } catch (error) {
            this.checkCancelled();
            const statusError = otaErrorMessage(error);
            if (this.snapshot?.state === 'failed' || this.snapshot?.state === 'aborted') throw Error(`${label}：${statusError}`);
            throw Error(`${label}：${reason}。查询设备状态失败：${statusError}`);
          }
          if (pipelined) {
            if (!Number.isSafeInteger(s.accepted_bytes) || s.accepted_bytes! < s.next_offset)
              throw Error('OTA_ACCEPTED_OFFSET_INVALID');
          }
          const acceptedOffset = pipelined ? s.accepted_bytes : s.next_offset;
          if (acceptedOffset === offset + length) committed = true;
          else if (acceptedOffset !== offset) throw Error(`${label}：${otaErrorMessage('OTA_UNEXPECTED_COMMIT')}`);
          if (!committed) await this.io.sleep(pipelined ? 40 : 350);
        }
        if (!committed) throw Error(`${label}连续 3 次未提交：${reason}`);
        accepted = offset + length;
      }
      if (pipelined) s = await this.waitFor(v => v.next_offset === end && !v.pending, 30_000, 40);
      this.checkCancelled();
      if (testBlocks !== undefined) return s;
      try { await this.io.request({op:'ota.finalize',session:this.session}); }
      catch { const current=await this.read(); if(!['verifying','ready'].includes(current.state)) throw Error('未能启动固件校验'); }
      return await this.waitFor(s=>s.state==='ready');
    } finally { this.inProgress=false; }
  }
  abort(timeoutMs = 150_000): Promise<void> {
    this.cancelled=true;
    if(this.aborting)return this.aborting;
    this.aborting=this.finishAbort(timeoutMs).finally(()=>{this.aborting=undefined;});return this.aborting;
  }
  private async finishAbort(timeoutMs: number) {
    if(!this.session)throw Error('尚未取得升级会话，无法确认取消；请等待设备接收窗口超时');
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
    throw Error('取消结果尚未确认；设备操作仍锁定，请恢复连接后重试取消');
  }
  async activate(onRequest?: () => void) {
    const s=await this.read(); if(s.state!=='ready') throw Error('固件尚未完成校验');
    this.checkCancelled();
    // Once sent, transport loss means unknown outcome; the caller must verify the running image.
    onRequest?.();
    try { await this.io.request({op:'ota.activate',session:this.session,confirmation:true}); } catch { /* Reconnect, never blindly activate twice. */ }
  }
}
