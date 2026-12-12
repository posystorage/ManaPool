import test from 'node:test';
import assert from 'node:assert/strict';
import { otaErrorMessage, otaFailure, otaReasons } from '../src/firmware-update-errors.ts';
import { OtaRejected, FirmwareTransfer, checkCompatibility, firmwareDeviceState, recoveryResult, supportsUsbOtaStreaming, type OtaIO, type OtaManifest, type OtaStatus } from '../src/firmware-update-model.ts';
const manifest:OtaManifest={schema:2,product:'manapool',board_id:'esp32s3-monitor',target:'esp32s3',version:'1.0.0',size:5000,sha256:'a'.repeat(64),baseline_id:'aqm-s3-flex-v2',layout_id:'aqm-app4x2-res7-cfgflex-v2',config_schema:1,ota_protocol:2,resource_sha256:'b'.repeat(64),signature_algorithm:'ecdsa-p256-sha256',signing_key_sha256:'c'.repeat(64),signature:'d'.repeat(128)};
test('recovery requires the original device, explicit idle state and a completed boot self-test',()=>{
  const h={device_id:'original',ota:{boot_id:'old',busy:false,pending:false,state:'aborted',boot_state:'confirmed',running_sha256:'expected'}};
  const result=(v:any)=>recoveryResult(v,'original','old','expected');
  assert.equal(result(h),'升级已取消。');
  assert.match(result({...h,ota:{...h.ota,state:'failed'}})!, /^升级失败：/);
  assert.equal(result({...h,device_id:'replacement'}),undefined);
  for(const change of [{busy:true},{pending:true},{busy:undefined},{state:'receiving'},{state:'ready'},{boot_id:''}])assert.equal(result({...h,ota:{...h.ota,...change}}),undefined);
  assert.equal(result({...h,ota:{...h.ota,boot_id:'new',boot_state:'pending_verify'}}),undefined);
  assert.match(result({...h,ota:{...h.ota,boot_id:'new',state:'idle'}})!,/升级成功/);
  const rebootBeforeActivation = {...h,ota:{...h.ota,boot_id:'new',state:'idle'}};
  assert.match(recoveryResult(rebootBeforeActivation,'original','old',undefined)!,/^升级失败：设备在切换固件前重启/);
  assert.match(result({...h,ota:{...h.ota,boot_id:'new',state:'idle',running_sha256:'other'}})!,/^升级失败：设备重启后运行的固件与所选升级包不一致/);
  assert.match(result({...h,ota:{...h.ota,boot_id:'new',state:'idle',boot_state:'rolled_back',boot_failed_checks:['resources','settings']}})!,/已回滚.*共享资源、配置/);
  assert.match(result({...h,ota:{...h.ota,boot_id:'new',state:'idle',boot_state:'failed'}})!,/启动自检失败/);
});
function fixture(mode='normal') {
  let now=0, pendingTicks=0, writes=0, begin=0;
  const calls:Record<string,unknown>[]=[];
  const s:OtaStatus={state:'receiving',session:'secret',boot_id:'boot1',next_offset:0,total:5000,chunk_size:4096,can_cancel:true,pending:false};
  const transfer=new FirmwareTransfer({now:()=>now,sleep:async ms=>{now+=ms;},status:()=>{},
    chunk:async offset=>({offset,length:Math.min(4096,5000-offset),sha256:'c'.repeat(64),data:'ab'.repeat(Math.min(4096,5000-offset))}),
    request:async b=>{
      calls.push(b);
      if(b.op==='ota.begin' && mode==='begin-rejected')throw new OtaRejected('OTA_BUSY');
      if(b.op==='ota.begin') { begin++; assert.equal(b.confirmation,true); if(mode==='begin-ack'&&begin===1)throw Error('timeout'); }
      if(b.op==='ota.write' && mode==='lan-body-timeout') {
        writes++;
        throw 'LAN_REQUEST_BODY_TIMEOUT';
      }
      if(b.op==='ota.write') {writes++;s.pending=true;pendingTicks=3;if(mode==='write-ack'&&writes===1)throw Error('timeout');}
      if(b.op==='ota.status') {
        if(mode==='reboot'){s.boot_id='boot2';}
        if(s.pending&&--pendingTicks===0){s.next_offset=Math.min(5000,s.next_offset+4096);s.pending=false;}
      }
      if(b.op==='ota.finalize'){s.state='ready';s.can_cancel=true;}
      if(b.op==='ota.abort'){s.state='aborted';}
      if(b.op==='ota.activate'&&mode==='activate-ack')throw Error('disconnected');
      return {...s};
    }},5000);
  return {transfer,calls,writes:()=>writes};
}
test('OTA waits for flash commitment, sends one block at a time and finalizes only after full image',async()=>{
  const f=fixture();assert.equal((await f.transfer.transfer(manifest,'request1')).state,'ready');
  assert.equal(f.writes(),2);assert.deepEqual(f.calls.filter(c=>c.op==='ota.write').map(c=>c.offset),[0,4096]);
  assert.equal(f.calls.at(-2)?.op,'ota.finalize');
});
test('lost write ACK uses committed status and does not blindly send another block',async()=>{
  const f=fixture('write-ack');await f.transfer.transfer(manifest,'request1');assert.equal(f.writes(),2);
});
test('LAN OTA reports the stalled block and reads the device offset before retrying', async () => {
  const f = fixture('lan-body-timeout');
  await assert.rejects(f.transfer.transfer(manifest, 'wifi'),
    /区块 1（偏移 0）连续 3 次未提交：局域网传输超时.*\n错误码：LAN_REQUEST_BODY_TIMEOUT/);
  assert.deepEqual(f.calls.slice(2).map(call => call.op),
    ['ota.write', 'ota.status', 'ota.write', 'ota.status', 'ota.write', 'ota.status']);
  assert(f.calls.filter(call => call.op === 'ota.write').every(call => call.offset === 0));
});
test('USB block streaming requires an explicit capability on a USB connection', () => {
  assert.equal(supportsUsbOtaStreaming('hid-device', {ota: {usb_stream_v2: true}}), true);
  assert.equal(supportsUsbOtaStreaming('lan://fixture@192.0.2.1', {ota: {usb_stream_v2: true}}), false);
  assert.equal(supportsUsbOtaStreaming('hid-device', {ota: {}}), false);
  assert.equal(supportsUsbOtaStreaming('hid-device', {ota: {usb_stream_v2: false}}), false);
  assert.equal(supportsUsbOtaStreaming('', {ota: {usb_stream_v2: true}}), false);
});
function streamFixture(block: (offset: number, s: OtaStatus) => Promise<{next_offset: number}>, onStatus?: (s: OtaStatus) => void) {
  let now = 0;
  const calls: string[] = [];
  const committed: number[] = [];
  const s: OtaStatus = {
    state: 'receiving', session: 'stream', boot_id: 'original-boot', next_offset: 0,
    total: manifest.size, chunk_size: 4096, pending: false, can_cancel: true,
  };
  const io: OtaIO = {
    now: () => now, sleep: async ms => { now += ms; }, status: v => committed.push(v.next_offset),
    chunk: async () => { assert.fail('streaming must not retrieve hexadecimal chunks'); },
    usbBlock: (session, offset) => {
      assert.equal(session, s.session);
      assert.equal(s.pending, false);
      calls.push(`block:${offset}`);
      return block(offset, s);
    },
    request: async body => {
      calls.push(String(body.op));
      if (body.op === 'ota.begin') assert.equal(body.usb_stream, true);
      else assert.equal(body.session, s.session);
      if (body.op === 'ota.status') onStatus?.(s);
      if (body.op === 'ota.finalize') {
        assert.equal(s.next_offset, manifest.size);
        assert.equal(s.pending, false);
        s.state = 'ready';
      }
      if (body.op === 'ota.abort') s.state = 'aborted';
      assert.notEqual(body.op, 'ota.write');
      return {...s};
    },
  };
  return {transfer: new FirmwareTransfer(io, manifest.size), calls, committed};
}
test('USB block ACKs advance committed progress and finalize without polling each block', async () => {
  const f = streamFixture(async (offset, s) => {
    s.next_offset = Math.min(offset + 4096, manifest.size);
    return {next_offset: s.next_offset};
  });
  await f.transfer.transfer(manifest, 'usb');
  assert.deepEqual(f.calls, ['ota.begin', 'ota.status', 'block:0', 'block:4096', 'ota.finalize', 'ota.status']);
  assert.deepEqual(f.committed, [0, 0, 4096, 5000, 5000]);
});
test('lost USB block ACK waits for pending flash before advancing or retrying', async () => {
  for (const committedAfterLoss of [true, false]) {
    let first = true;
    let pendingPolls = 0;
    const f = streamFixture(async (offset, s) => {
      if (first) {
        first = false;
        s.pending = true;
        throw Error('lost USB response');
      }
      s.next_offset = Math.min(offset + 4096, manifest.size);
      return {next_offset: s.next_offset};
    }, s => {
      if (!s.pending || ++pendingPolls !== 2) return;
      s.pending = false;
      if (committedAfterLoss) s.next_offset = 4096;
    });
    await f.transfer.transfer(manifest, 'usb');
    const nextBlock = committedAfterLoss ? ['block:4096'] : ['block:0', 'block:4096'];
    assert.deepEqual(f.calls, ['ota.begin', 'ota.status', 'block:0', 'ota.status', 'ota.status', ...nextBlock, 'ota.finalize', 'ota.status']);
  }
});
test('a changed boot invalidates USB block recovery before any resend', async () => {
  const f = streamFixture(async (_offset, s) => {
    s.boot_id = 'new-boot';
    throw Error('disconnected');
  });
  await assert.rejects(f.transfer.transfer(manifest, 'usb'), /重启/);
  assert.deepEqual(f.calls, ['ota.begin', 'ota.status', 'block:0', 'ota.status']);
});
test('exhausted USB block retries report the block and reason and allow a confirmed abort', async () => {
  const f = streamFixture(async () => { throw Error('OTA_USB_BLOCK_CRC32'); });
  await assert.rejects(f.transfer.transfer(manifest, 'usb'), /区块 1连续 3 次未提交：USB 数据校验失败.*\n错误码：OTA_USB_BLOCK_CRC32/);
  assert.equal(f.calls.filter(call => call === 'block:0').length, 3);
  assert.equal(f.calls.includes('ota.finalize'), false);
  await f.transfer.abort();
  assert.deepEqual(f.calls.slice(-3), ['ota.status', 'ota.abort', 'ota.status']);
  assert.equal(f.transfer.snapshot?.state, 'aborted');
});
test('USB block failures retain transport context and distinguish terminal Flash errors', async () => {
  const disconnected = streamFixture(async (offset, s) => {
    if (offset === 0) {
      s.next_offset = 4096;
      return {next_offset: s.next_offset};
    }
    throw Error('OTA_USB_RESULT_TIMEOUT');
  }, s => {
    if (s.next_offset === 4096) throw Error('USB_DISCONNECTED');
  });
  await assert.rejects(disconnected.transfer.transfer(manifest, 'usb'), /区块 2：等待 USB 写入确认超时[\s\S]*OTA_USB_RESULT_TIMEOUT[\s\S]*查询设备状态失败：USB 连接已断开[\s\S]*USB_DISCONNECTED/);
  let wrote = false;
  const lostStatus = streamFixture(async () => {
    wrote = true;
    throw Error('OTA_USB_FLASH_TIMEOUT');
  }, () => {
    if (wrote) throw Error('HID_READ_FAILED');
  });
  await assert.rejects(lostStatus.transfer.transfer(manifest, 'usb'), error =>
    otaFailure(error) === otaFailure('OTA_USB_FLASH_TIMEOUT'));
  const terminal = streamFixture(async (_offset, s) => {
    s.state = 'failed';
    s.error = 'WRITE:ESP_ERR_FLASH_OP_FAIL';
    throw Error('OTA_USB_FLASH_WRITE');
  });
  await assert.rejects(terminal.transfer.transfer(manifest, 'usb'), /区块 1：设备写入固件失败.*\n错误码：WRITE:ESP_ERR_FLASH_OP_FAIL/);
});
test('cancellation waits for an in-flight USB block before requesting abort', async () => {
  let start!: () => void;
  let finish!: () => void;
  const blockStarted = new Promise<void>(resolve => { start = resolve; });
  const finishBlock = new Promise<void>(resolve => { finish = resolve; });
  const f = streamFixture(async (_offset, s) => {
    start();
    await finishBlock;
    s.next_offset = 4096;
    return {next_offset: s.next_offset};
  });
  const transferred = assert.rejects(f.transfer.transfer(manifest, 'usb'), /取消/);
  await blockStarted;
  const aborted = f.transfer.abort();
  await Promise.resolve();
  assert.deepEqual(f.calls, ['ota.begin', 'ota.status', 'block:0']);
  finish();
  await Promise.all([transferred, aborted]);
  assert.deepEqual(f.calls, ['ota.begin', 'ota.status', 'block:0', 'ota.status', 'ota.abort', 'ota.status']);
});
test('pipelined HID sends the second block before the first commits and waits before finalizing', async () => {
  let now = 0;
  let accepted = 0;
  let committed = 0;
  const offsets: number[] = [];
  const transfer = new FirmwareTransfer({
    now: () => now, sleep: async ms => { now += ms; }, status: () => {},
    chunk: async offset => {
      const length = Math.min(4096, 5000 - offset);
      return { offset, length, sha256: 'c'.repeat(64), data: 'ab'.repeat(length) };
    },
    request: async body => {
      if (body.op === 'ota.write') {
        assert.equal(committed, 0);
        offsets.push(Number(body.offset));
        accepted += Number(body.length);
        if (accepted === 5000) throw Error('lost ACK');
      }
      if (body.op === 'ota.status' && accepted === 5000 && now > 0) committed = accepted;
      if (body.op === 'ota.finalize') assert.equal(committed, 5000);
      return { state: body.op === 'ota.finalize' || committed === 5000 ? 'ready' : 'receiving',
        session: 's', boot_id: 'b', next_offset: committed, accepted_bytes: accepted,
        total: 5000, chunk_size: 4096, pending: accepted > committed, write_window: 2 };
    },
  }, 5000);
  assert.equal((await transfer.transfer(manifest, 'pipeline')).state, 'ready');
  assert.deepEqual(offsets, [0, 4096]);
});
test('binary LAN OTA sends raw 16 KiB blocks and reconciles a lost acknowledgement', async () => {
  const size = 16 * 1024 + 300;
  let accepted = 0;
  let committed = 0;
  let ready = false;
  const writes: number[] = [];
  const status = (): OtaStatus => ({ session: 'binary', boot_id: 'boot', state: ready ? 'ready' : 'receiving',
    total: size, chunk_size: 16 * 1024, next_offset: committed, accepted_bytes: accepted,
    write_window: 2, pending: accepted > committed });
  const transfer = new FirmwareTransfer({
    now: () => 0, sleep: async () => {}, status: () => {},
    chunk: async () => assert.fail('binary LAN must not round-trip hex through the UI'),
    lanBlock: async (session, offset) => {
      assert.equal(session, 'binary');
      assert.equal(offset, accepted);
      writes.push(offset);
      if (offset === 0) {
        accepted = 16 * 1024;
        return status();
      }
      assert.equal(committed, 0);
      accepted = size;
      throw 'LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY';
    },
    request: async body => {
      if (body.op === 'ota.begin') assert.equal(body.lan_binary, true);
      else if (body.op === 'ota.status' && accepted === size) committed = size;
      else if (body.op === 'ota.finalize') {
        assert.equal(committed, size);
        ready = true;
      } else assert.equal(body.op, 'ota.status');
      return status();
    },
  }, size);
  assert.equal((await transfer.transfer({ ...manifest, size }, 'binary-request')).state, 'ready');
  assert.deepEqual(writes, [0, 16 * 1024]);
});
test('short LAN OTA waits for three committed blocks and can abort without finishing the image', async () => {
  const blockSize = 16 * 1024;
  const size = 8 * blockSize;
  const writes: number[] = [];
  const actions: unknown[] = [];
  let offset = 0;
  let committed = 0;
  let aborted = false;
  const status = (): OtaStatus => ({
    state: aborted ? 'aborted' : 'receiving', session: 'short-lan', boot_id: 'boot',
    next_offset: committed, accepted_bytes: offset, total: size, chunk_size: blockSize,
    pending: committed !== offset, can_cancel: committed === offset && !aborted, write_window: 2,
  });
  const transfer = new FirmwareTransfer({
    now: () => 0, sleep: async () => {}, status: () => {},
    chunk: async () => assert.fail('short LAN test must use binary blocks'),
    lanBlock: async (_session, next) => {
      assert.equal(next, offset);
      writes.push(next);
      offset += blockSize;
      return status();
    },
    request: async body => {
      actions.push(body.op);
      if (body.op === 'ota.status') committed = offset;
      if (body.op === 'ota.abort') {
        assert.equal(committed, 3 * blockSize);
        aborted = true;
      }
      return status();
    },
  }, size);
  assert.equal((await transfer.transfer({ ...manifest, size }, 'test-3', 3)).next_offset, 3 * blockSize);
  assert.deepEqual(writes, [0, blockSize, 2 * blockSize]);
  await transfer.abort();
  assert.equal(transfer.snapshot?.state, 'aborted');
  assert(!actions.includes('ota.finalize'));
  assert(!actions.includes('ota.activate'));
});
test('a rejected begin is not retried as a lost ACK',async()=>{
  const f=fixture('begin-rejected');
  await assert.rejects(f.transfer.transfer(manifest,'request1'), /OTA_BUSY/);
  assert.deepEqual(f.calls.map(c=>c.op), ['ota.begin']);
});
test('lost begin ACK retries the same client id',async()=>{
  const f=fixture('begin-ack');await f.transfer.transfer(manifest,'request1');assert.deepEqual(f.calls.slice(0,2).map(c=>c.client_request_id),['request1','request1']);
});
test('a new boot invalidates an in-memory transfer instead of attempting cross-reboot resume',async()=>{
  const f=fixture('reboot');await assert.rejects(f.transfer.transfer(manifest,'request1'),/重启/);assert.equal(f.writes(),0);
});
test('activation lost ACK is treated as unknown and sent only once',async()=>{
  const f=fixture('activate-ack');await f.transfer.transfer(manifest,'request1');await f.transfer.activate();assert.equal(f.calls.filter(c=>c.op==='ota.activate').length,1);
});
test('compatibility requires matching resources and a signed release trusted by the device',()=>{
  const hello={device_id:'fixture',ota:{...manifest,ota_signed_release:true,desktop_confirmation:true,boot_state:'confirmed',boot_id:'boot',busy:false,pending:false}};
  assert.doesNotThrow(()=>checkCompatibility(manifest,hello));
  assert.match(firmwareDeviceState({...hello,ota:{...hello.ota,layout_id:'old-layout'}}).blocker!,/整片擦除/);
  assert.throws(()=>checkCompatibility(manifest,{...hello,ota:{...hello.ota,resource_sha256:'c'.repeat(64)}}),/不匹配/);
  assert.throws(()=>checkCompatibility(manifest,{...hello,ota:{...hello.ota,ota_signed_release:false}}),/签名公钥/);
  assert.throws(()=>checkCompatibility({...manifest, signing_key_sha256:'e'.repeat(64)}, hello), /不匹配/);
  assert.throws(()=>checkCompatibility({...manifest, signature:''}, hello), /签名信息/);
  assert.throws(()=>checkCompatibility(manifest,{...hello,ota:{...hello.ota,boot_id:undefined}}),/启动身份/);
  assert.throws(()=>checkCompatibility(manifest,{...hello,ota:{...hello.ota,desktop_confirmation:undefined}}),/旧版上位机/);
  assert.match(firmwareDeviceState({device_id:'old'}).blocker!,/USB BOOT.*备份配置.*取回续期凭据.*整片擦除/);
  assert.match(firmwareDeviceState({...hello,ota:{...hello.ota,busy:true}}).label,/忙碌/);
  assert.match(firmwareDeviceState({...hello,ota:{...hello.ota,boot_state:'pending_verify'}}).label,/启动自检/);
  assert.match(firmwareDeviceState({...hello,ota:{...hello.ota,boot_state:'local_check'}}).blocker!,/等待/);
  assert.match(firmwareDeviceState({...hello,ota:{...hello.ota,boot_state:'failed',boot_failed_checks:['fonts','heap']}}).label,/字体、可用内存/);
  assert.equal(firmwareDeviceState({...hello,ota:{...hello.ota,boot_state:'rolled_back'}}).blocker,undefined);
});
test('cancel is single-flight and waits for worker cleanup before resolving',async()=>{
  let now=0,aborts=0,polls=0;
  const s:OtaStatus={state:'receiving',session:'s',boot_id:'b',next_offset:0,total:5000,chunk_size:4096,pending:true,can_cancel:false};
  const t=new FirmwareTransfer({now:()=>now,sleep:async ms=>{now+=ms;},status:()=>{},chunk:async()=>{throw Error('must not send');},request:async b=>{
    if(b.op==='ota.status'){
      polls++;if(polls===2){s.pending=false;s.can_cancel=true;}
      if(s.state==='aborting'&&polls>=5){s.state='aborted';s.pending=false;}
    }
    if(b.op==='ota.abort'){aborts++;s.state='aborting';s.pending=true;s.can_cancel=false;}
    return {...s};
  }},5000);t.session='s';t.boot='b';
  const a=t.abort(),b=t.abort();assert.equal(a,b);await a;assert.equal(aborts,1);assert.ok(polls>=5);assert.equal(t.snapshot?.state,'aborted');
});

test('OTA failures put the cause first and retain exactly one original code', () => {
  const power = 'QUIESCE_POWER:ESP_ERR_INVALID_STATE';
  assert.equal(otaFailure(new Error(power)), '升级失败：设备电压过低或无法读取电压，请充电或检查供电。\n错误码：' + power);
  assert.equal(otaFailure('OTA_USB_READ'), '升级失败：USB 读取确认信息失败，请检查数据线和接口。\n错误码：OTA_USB_READ');
  assert.equal(otaFailure('LAN_OFFLINE'), '升级失败：局域网连接失败，请检查设备 Wi-Fi 和电脑网络。\n错误码：LAN_OFFLINE');
  assert.match(otaFailure('QUIESCE_CONFIG:ESP_ERR_TIMEOUT'), /^升级失败：设备配置存储正忙/);
  assert.match(otaFailure('QUIESCE_QUERY:ESP_FAIL'), /^升级失败：设备未能保存额度缓存/);
  assert.match(otaFailure('SET_BOOT:ESP_FAIL'), /无法切换到新固件.*\n错误码：SET_BOOT:ESP_FAIL$/);
  assert.match(otaFailure('OTA_MANIFEST_board_id', '升级包检查'), /^升级包检查失败：升级包的主板型号无效/);
  assert.match(otaFailure('FUTURE_FAILURE:ESP_FAIL'), /^升级失败：设备返回了未知错误.*\n错误码：FUTURE_FAILURE:ESP_FAIL$/);
  for (const code of Object.keys(otaReasons)) {
    const full = otaFailure(code);
    assert.equal(full, '升级失败：' + otaReasons[code] + '。\n错误码：' + code);
    assert.doesNotMatch(full, /配置操作已恢复|重新确认升级|已确认结束|升级失败：升级失败/);
    assert.equal(otaErrorMessage(otaErrorMessage(code)), otaErrorMessage(code));
  }
  assert.equal(otaFailure('升级已取消'), '升级已取消。');
  assert.equal(otaFailure('取消结果待确认，请重新连接设备。', '取消升级'), '取消结果待确认，请重新连接设备。');
  assert.match(otaFailure('VAULT_NOT_FOUND_OR_LOCKED'), /本机配对信息/);
  assert.equal(otaFailure(Error('internal block detail', {cause: Error(power)})), otaFailure(power));
  assert.doesNotMatch(otaFailure(Error('lost begin ACK')), /lost begin ACK/);
});

test('only the failed status from this boot and transfer can explain a lost activation response', async () => {
  const f = fixture();
  await f.transfer.transfer(manifest, 'request1');
  const status = f.transfer.snapshot!;
  Object.assign(status, {state:'failed',error:'SET_BOOT:ESP_FAIL'});
  assert.equal(await f.transfer.terminalError(), 'SET_BOOT:ESP_FAIL');
  Object.assign(status, {state:'aborted',error:'INACTIVITY_TIMEOUT'});
  assert.equal(await f.transfer.terminalError(), 'INACTIVITY_TIMEOUT');
  const transfer = new FirmwareTransfer({now:Date.now,sleep:async()=>{},status:()=>{},
    chunk:async()=>{throw Error('unexpected chunk')},
    request:async()=>({...status,session:'other-session'})},manifest.size);
  transfer.session='old-session';
  transfer.boot=status.boot_id;
  assert.equal(await transfer.terminalError(), undefined);
});
