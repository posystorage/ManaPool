import type { OtaStatus } from './firmware-update-model.ts';

export type DesktopBlockTiming = {
  offset: number;
  length: number;
  dispatch_us: number;
  transport: {
    lock_us: number;
    hello_us: number | null;
    encode_us: number;
    total_us: number;
    attempts: Array<{
      paced: boolean;
      status: number | null;
      request_to_headers_us: number;
      last_body_read_us: number | null;
      response_validation_us: number | null;
    }>;
  };
};

type BlockTrace = {
  offset: number;
  started: number;
  hostMs: number;
  desktop?: DesktopBlockTiming;
  ok: boolean;
};

const ms = (value: number | undefined) => Number.isFinite(value) ? value!.toFixed(2) : '—';
const us = (value: number | null | undefined) => ms(typeof value === 'number' ? value / 1000 : undefined);

export class OtaTrace {
  readonly started = performance.now();
  readonly timestamp = new Date().toISOString();
  private blocks: BlockTrace[] = [];
  private receives = new Map<number, NonNullable<OtaStatus['timing']>>();
  private writes = new Map<number, NonNullable<OtaStatus['completed_blocks']>[number]>();
  private statusCalls = 0;
  private longestStatusMs = 0;
  private statusMs = 0;

  constructor(readonly version: string, readonly test: boolean) {}

  block(offset: number, started: number, desktop: DesktopBlockTiming | undefined, ok: boolean) {
    this.blocks.push({ offset, started, hostMs: performance.now() - started, desktop, ok });
  }

  status(value: OtaStatus) {
    if (value.timing) this.receives.set(value.timing.offset, value.timing);
    for (const entry of value.completed_blocks ?? []) this.writes.set(entry.offset, entry);
  }

  statusCall(started: number) {
    const elapsed = performance.now() - started;
    this.statusMs += elapsed;
    this.statusCalls++;
    this.longestStatusMs = Math.max(this.longestStatusMs, elapsed);
  }

  get available() { return this.blocks.length > 0; }

  text() {
    const rows = this.blocks.map((entry, index) => {
      const previous = this.blocks[index - 1];
      const transport = entry.desktop?.transport;
      const request = entry.ok ? this.receives.get(entry.offset) : undefined;
      const flash = entry.ok ? this.writes.get(entry.offset) : undefined;
      const attempts = transport?.attempts.map(attempt =>
        `${attempt.status ?? '超时或连接错误'}/${us(attempt.request_to_headers_us)}/${us(attempt.response_validation_us)}${attempt.paced ? ' 限速' : ''}`).join(', ') ?? '—';
      const queued = transport?.attempts.map(attempt => us(attempt.last_body_read_us)).join(', ') ?? '—';
      return [
        entry.offset, entry.ok ? '收到回执' : '失败', ms(entry.started - this.started), ms(entry.hostMs),
        previous ? ms(entry.started - previous.started - previous.hostMs) : '—',
        us(entry.desktop?.dispatch_us), us(transport?.lock_us), us(transport?.hello_us), us(transport?.encode_us), us(transport?.total_us),
        attempts, us(request?.recv_us), us(request?.auth_us), us(request?.queue_us),
        us(flash?.wait_us), us(flash?.flash_us), us(flash?.hash_us), queued,
      ].join('\t');
    });
    return [
      `Wi-Fi OTA ${this.test ? '三块测试' : '升级'} · ${this.version} · ${this.timestamp}`,
      '单位 ms。POST 到响应头含发送、设备处理和网络往返。响应体含读取及认证。末段交给 HTTP 客户端仅计量限速发送的交接时间。设备擦写与收包可能重叠。',
      `状态查询 ${this.statusCalls} 次 · 合计 ${ms(this.statusMs)} ms · 最长 ${ms(this.longestStatusMs)} ms`,
      '偏移\t结果\t开始\t上位机总耗时\t上次完成到本次开始\t区块准备和调度\t锁等待\tHello 和凭据读取\t封包\t传输总耗时\tHTTP 状态/POST 到响应头/响应体\t设备收齐\t设备认证\t设备校验入队\t设备写入排队\tFlash 擦写\t写后哈希\t末段交给 HTTP 客户端',
      ...rows,
    ].join('\n');
  }
}
