import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { createTestServer } from './test-server.mjs';

// Mount the actual OTA component in a browser and exercise its real controls.
// Only the Tauri transport is synthetic; no device or account is accessed.
const server=await createTestServer();
const browser=await chromium.launch({channel:process.env.AQM_BROWSER??'msedge',headless:true});
const identity = {
  board_id: 'esp32s3-monitor', target: 'esp32s3', baseline_id: 'aqm-s3-flex-v2',
  layout_id: 'aqm-app4x2-res7-cfgflex-v2', config_schema: 1, resource_sha256: 'b'.repeat(64),
};
try {
  const page=await browser.newPage();
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/ota-recovery-test',route=>route.fulfill({contentType:'text/html',body:'<section data-page-view="devices"><div data-device-panel="maintenance"><div data-firmware-mount></div></div></section>'}));
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/ota-recovery-test`);
  await page.clock.install();
  await page.evaluate(async identity=>{
    window.otaTest={loseBegin:true,loseActivate:false,heartbeatFails:false,releases:0,calls:[],hello:{device_id:'original',ota:{
      ...identity,ota_protocol:2,product:'manapool',
      signature_algorithm:'ecdsa-p256-sha256',signing_key_sha256:'c'.repeat(64),
      desktop_confirmation:true,ota_signed_release:true,boot_id:'old',boot_state:'confirmed',busy:false,pending:false,state:'idle',running_sha256:'old-image',
    }}};
    window.__TAURI_INTERNALS__={invoke:async(command,args)=>{
      const t=window.otaTest;t.calls.push({command,...args});
      if(command==='device_request'||command==='lan_request'){
        const reply = {ok:true,result:structuredClone(t.hello)};
        if(t.holdRecoveryHello){
          t.holdRecoveryHello=false;
          await new Promise(resolve=>{t.releaseHello=resolve;});
        }
        return reply;
      }
      if(command==='devices')return [{path:'usb-replugged'}];
      if(command==='lan_discover')return [];
      if(command==='firmware_prepare'){
        t.finalized=false;t.aborted=false;t.pending=false;
        t.size=args.image.length-313;
        return {lease:'retained-lease',image_sha256:'expected',manifest:{
          ...identity,ota_protocol:2,product:'manapool',size:t.size,version:'test',signature_algorithm:'ecdsa-p256-sha256',signing_key_sha256:'c'.repeat(64),signature:'d'.repeat(128),
        }};
      }
      if(command==='firmware_release'){t.releases++;return;}
      if(command==='firmware_chunk'){if(t.heartbeatFails)throw Error('OTA_LEASE');return {offset:args.offset,length:4096,sha256:'a'.repeat(64),data:'ab'.repeat(4096)};}
      if(command==='firmware_usb_block'){
        if(args.session!=='session'||args.offset!==0)throw Error('Wrong session or offset');
        return {ok:false,error:'OTA_USB_BLOCK_CRC32'};
      }
      if(t.lan && (command==='firmware_lan_block'||command==='firmware_request')){
        const op=args.request?.op;
        if(op==='hello')return {ok:true,result:structuredClone(t.hello)};
        if(op==='ota.begin'){
          if(!args.request.lan_binary)throw Error('Expected binary transfer');
          Object.assign(t.hello.ota,{busy:true,state:'receiving'});
          t.offset=0;
        }else if(command==='firmware_lan_block'){
          if(args.session!=='session'||args.offset!==t.offset)throw Error('Wrong LAN block');
          t.offset+=16384;
        }else if(op==='ota.abort'){
          t.aborted=true;
          t.hello.ota.state='aborting';
        }else if(op==='ota.status'){
          if(t.aborted)Object.assign(t.hello.ota,{busy:false,state:'failed'});
        }else throw Error('Unexpected LAN operation '+op);
        const state=t.hello.ota.state;
        return {ok:true,result:{state,session:'session',boot_id:t.hello.ota.boot_id,total:t.size,next_offset:t.offset,
          accepted_bytes:t.offset,chunk_size:16384,write_window:2,pending:state==='aborting',can_cancel:state==='receiving',
          error:state==='failed'?'WRITE:ESP_FAIL':''}};
      }
      if(command==='firmware_request'){
        if(args.request.op==='hello')return {ok:true,result:structuredClone(t.hello)};
        if(args.request.op==='ota.begin'){
          Object.assign(t.hello.ota,{busy:true,state:'receiving'});
          if(t.loseBegin){
            t.holdRecoveryHello=t.testExit===true;
            throw Error('lost begin ACK');
          }
        }
        if(args.request.op==='ota.status' && t.deviceError) {
          Object.assign(t.hello.ota,{busy:false,state:'failed'});
          return {ok:true,result:{state:'failed',error:t.deviceError,session:'session',boot_id:'old',total:5000,next_offset:0,chunk_size:4096,pending:false,can_cancel:false}};
        }
        if(args.request.op==='ota.write')t.pending=true;
        if(args.request.op==='ota.abort'){
          if(args.request.session!=='session')throw Error('Wrong cancel session');
          t.aborted=true;
          if(t.hello.ota.usb_stream_v2)Object.assign(t.hello.ota,{busy:false,state:'aborted'});
        }
        if(args.request.op==='ota.finalize')t.finalized=true;
        if(args.request.op==='ota.activate'&&t.rejectActivate){
          Object.assign(t.hello.ota,{busy:true,state:'ready'});
          return {ok:false,error:'OTA_BUSY'};
        }
        if(args.request.op==='ota.activate'&&t.loseActivate)throw Error('lost activation ACK');
        const state=t.aborted?'aborted':t.finalized?'ready':'receiving';
        return {ok:true,result:{state,session:'session',boot_id:'old',total:5000,next_offset:t.waiting?0:5000,chunk_size:4096,pending:t.pending,can_cancel:!t.pending}};
      }
      throw Error('Unexpected IPC '+command);
    }};
    const {mountFirmwareUpdate}=await import('/src/firmware-update.ts');
    mountFirmwareUpdate(()=>window.otaTest.lan?'lan://original@192.168.1.23':'usb-original');
  }, identity);
  const prepare=async(size=5000)=>{
    const bin=Buffer.alloc(size+313);
    bin.write('MNPOTA2\0');
    bin.writeUInt32LE(size,8);
    await page.locator('#ota-image').setInputFiles({name:'app.bin',mimeType:'application/octet-stream',buffer:bin});
    await page.waitForFunction(()=>!document.querySelector('#ota-start').disabled);
  };
  await prepare();
  await page.evaluate(()=>{window.otaTest.heartbeatFails=true;});
  await page.clock.runFor(60000);
  assert.equal(await page.evaluate(()=>window.otaTest.releases),1,'automatic preflight must release its backend package');
  assert.equal(await page.evaluate(()=>window.otaTest.calls.some(c=>c.command==='firmware_chunk')),false,'file selection must not retain an upgrade lease');
  assert(await page.locator('#ota-start').isEnabled());
  await page.evaluate(()=>{window.otaTest.heartbeatFails=false;});
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>!document.querySelector('#ota-recheck').hidden);
  await page.clock.runFor(1600);
  assert(await page.locator('#ota-image').isDisabled());
  assert.equal(await page.evaluate(()=>window.otaTest.releases),1,'lost begin ACK must keep the lock');
  await page.evaluate(()=>{window.otaTest.hello.device_id='replacement';window.otaTest.hello.ota.busy=false;window.otaTest.hello.ota.state='aborted';});
  await page.clock.runFor(1600);
  assert(await page.locator('#ota-image').isDisabled(),'a replacement on the same USB path cannot unlock');
  await page.evaluate(()=>{window.otaTest.hello.device_id='original';});
  await page.clock.runFor(1600);
  await page.waitForFunction(()=>!document.querySelector('#ota-image').disabled);
  assert.match(await page.locator('#ota-state').textContent(),/^升级失败：/);
  await page.evaluate(()=>{
    const t=window.otaTest;
    t.loseBegin=false;
    t.deviceError='QUIESCE_POWER:ESP_ERR_INVALID_STATE';
    Object.assign(t.hello.ota,{busy:false,state:'idle'});
  });
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>!document.querySelector('#ota-start').disabled && window.otaTest.hello.ota.state==='failed');
  const powerFailure = '升级失败：设备电压过低或无法读取电压，请充电或检查供电。\n错误码：QUIESCE_POWER:ESP_ERR_INVALID_STATE';
  assert.equal(await page.locator('#ota-state').textContent(), powerFailure);
  assert.equal(await page.locator('#ota-state').getAttribute('data-result'), 'error');
  assert.equal(await page.locator('#ota-progress').getAttribute('value'),'0');
  await page.clock.runFor(4500);
  assert.equal(await page.locator('#ota-state').textContent(), powerFailure);
  assert.equal(await page.evaluate(()=>window.otaTest.calls.some(c=>c.request?.op==='ota.write')),false);
  await page.evaluate(()=>{window.otaTest.deviceError=undefined;});

  await page.evaluate(()=>{const t=window.otaTest;t.loseBegin=false;t.waiting=true;Object.assign(t.hello.ota,{busy:false,state:'idle'});});
  await prepare();await page.locator('#ota-start').click();
  await page.waitForFunction(()=>window.otaTest.pending);
  await page.locator('#ota-abort').click();
  await page.evaluate(()=>{window.otaTest.pending=false;});
  await page.clock.runFor(1000);
  await page.waitForFunction(()=>!document.querySelector('#ota-image').disabled);
  assert.match(await page.locator('#ota-state').textContent(),/^升级已取消。$/,'the transfer catch must not overwrite successful cancellation');

  await page.evaluate(()=>{
    const t=window.otaTest;
    Object.assign(t.hello.ota,{busy:false,state:'idle',usb_stream_v2:true});
  });
  await prepare();await page.locator('#ota-start').click();
  await page.clock.runFor(1500);
  await page.waitForFunction(()=>!document.querySelector('#ota-recheck').hidden);
  await page.clock.runFor(2500);
  assert.match(await page.locator('#ota-state').textContent(),/^升级失败：USB 数据校验失败.*\n错误码：OTA_USB_BLOCK_CRC32$/);
  assert(await page.locator('#ota-abort').isEnabled());
  assert.equal(await page.evaluate(()=>window.otaTest.calls.filter(c=>c.command==='firmware_usb_block').length),3);

  const abortsBefore=await page.evaluate(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.abort').length);
  await page.evaluate(()=>{window.otaTest.hello.device_id='replacement';});
  await page.locator('#ota-abort').click();
  await page.waitForFunction(()=>!document.querySelector('#ota-recheck').hidden);
  assert.equal(await page.evaluate(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.abort').length),abortsBefore,'never cancel a replacement on the same path');
  await page.evaluate(()=>{window.otaTest.hello.device_id='original';});
  await page.locator('#ota-abort').click();
  await page.waitForFunction(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.abort').length===2);
  await page.clock.runFor(500);
  await page.waitForFunction(()=>!document.querySelector('#ota-start').disabled);
  assert.match(await page.locator('#ota-state').textContent(),/^升级失败：USB 数据校验失败.*\n错误码：OTA_USB_BLOCK_CRC32$/);
  assert.equal(await page.locator('#ota-image').evaluate(el=>el.files[0]?.name),'app.bin');
  const startsBeforeRetry=await page.evaluate(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.begin').length);
  await page.locator('#ota-start').click();
  await page.waitForFunction(count=>window.otaTest.calls.filter(c=>c.request?.op==='ota.begin').length===count+1,startsBeforeRetry);
  await page.clock.runFor(1500);
  await page.waitForFunction(()=>!document.querySelector('#ota-recheck').hidden);
  await page.locator('#ota-abort').click();
  await page.waitForFunction(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.abort').length===3);
  await page.clock.runFor(500);
  await page.waitForFunction(()=>!document.querySelector('#ota-start').disabled);

  await page.evaluate(()=>{const t=window.otaTest;t.waiting=false;t.loseActivate=true;Object.assign(t.hello.ota,{busy:false,state:'idle',usb_stream_v2:false});});
  await prepare();await page.locator('#ota-start').click();
  await page.waitForFunction(()=>window.otaTest.calls.some(c=>c.request?.op==='ota.activate'));
  await page.evaluate(()=>{window.otaTest.heartbeatFails=true;});
  await page.clock.runFor(60000);
  assert(await page.locator('#ota-image').isDisabled());
  assert.equal(await page.evaluate(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.activate').length),1,'the app must not activate twice after a lost ACK');
  await page.evaluate(()=>{Object.assign(window.otaTest.hello.ota,{boot_id:'new',busy:false,state:'idle',boot_state:'pending_verify',running_sha256:'expected'});});
  await page.clock.runFor(1600);
  assert(await page.locator('#ota-image').isDisabled(),'self-test has not completed');
  await page.evaluate(()=>{window.otaTest.hello.ota.boot_state='confirmed';});
  await page.clock.runFor(1600);
  await page.waitForFunction(()=>!document.querySelector('#ota-image').disabled);
  assert.match(await page.locator('#ota-state').textContent(),/升级成功/);
  assert.equal(await page.evaluate(()=>window.otaTest.calls.some(c=>c.command==='firmware_request'&&!c.lease)),false);

  await page.evaluate(()=>{
    const t=window.otaTest;
    t.loseBegin=true;
    t.testExit=true;
    t.heartbeatFails=false;
    window.addEventListener('aqm-ota-active',event=>{t.active=event.detail;});
  });
  await prepare();
  const releasesBeforeExit=await page.evaluate(()=>window.otaTest.releases);
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>!!window.otaTest.releaseHello);
  assert(await page.locator('#ota-recheck').isDisabled(),'a device query is in flight');
  await page.locator('#ota-exit').click();
  await page.waitForFunction(()=>window.otaTest.active===false);
  assert(await page.locator('#ota-image').isEnabled());
  assert.equal(await page.evaluate(()=>window.otaTest.releases),releasesBeforeExit+1);
  await page.evaluate(()=>{
    const t=window.otaTest;
    Object.assign(t.hello.ota,{busy:false,state:'idle'});
    t.releaseHello();
  });
  await page.clock.runFor(2500);
  assert.match(await page.locator('#ota-state').textContent(),/已退出升级，设备端结果未确认/);
  assert(await page.locator('#ota-image').isEnabled());

  // A failure reported while automatically cancelling the three-block test is
  // the result of the test, even though all three block acknowledgements arrived.
  await page.evaluate(()=>{
    const t=window.otaTest;
    Object.assign(t,{lan:true,loseBegin:false,loseActivate:false,testExit:false,calls:[]});
    Object.assign(t.hello.ota,{lan_binary_v1:true,boot_id:'old',state:'idle',busy:false});
  });
  await prepare(4*16384);
  await page.locator('#ota-trace-panel summary').click();
  page.once('dialog',dialog=>dialog.accept());
  await page.locator('#ota-test').click();
  await page.waitForFunction(()=>window.otaTest.aborted);
  await page.clock.runFor(4500);
  await page.waitForFunction(()=>!document.querySelector('#ota-image').disabled);
  assert.deepEqual(await page.evaluate(()=>window.otaTest.calls.filter(c=>c.command==='firmware_lan_block').map(c=>c.offset)),[0,16384,32768]);
  assert.deepEqual(await page.evaluate(()=>window.otaTest.calls.filter(c=>['ota.abort','ota.finalize','ota.activate'].includes(c.request?.op)).map(c=>c.request.op)),['ota.abort']);
  assert.equal(await page.locator('#ota-state').textContent(),'Wi-Fi 传输测试失败：设备写入固件失败，请检查供电和设备存储。\n错误码：WRITE:ESP_FAIL');

  // A negative activation reply is distinct from losing the ACK during reboot.
  await page.evaluate(()=>{
    const t=window.otaTest;
    Object.assign(t,{lan:false,rejectActivate:true,calls:[]});
    Object.assign(t.hello.ota,{lan_binary_v1:false,state:'idle',busy:false});
  });
  await prepare();
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>window.otaTest.calls.some(c=>c.request?.op==='ota.activate'));
  await page.clock.runFor(6000);
  assert.equal(await page.locator('#ota-state').textContent(),'升级失败：设备正忙，请稍后重试。\n错误码：OTA_BUSY');
  assert.equal(await page.evaluate(()=>window.otaTest.calls.filter(c=>c.request?.op==='ota.activate').length),1,'never retry a rejected activation');
  assert.deepEqual(errors,[]);
  console.log('OTA browser recovery PASS: unknown begin, USB replacement, specific USB block error, confirmed cancel and immediate retry, heartbeat lease loss, new-boot self-test, exit while a recovery request is pending, LAN test cancellation failure and explicit activation rejection.');
} finally {await browser.close();await server.close();}
