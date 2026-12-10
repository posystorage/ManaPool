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
      if(command==='device_request'){
        const reply = {ok:true,result:structuredClone(t.hello)};
        if(t.holdRecoveryHello){
          t.holdRecoveryHello=false;
          await new Promise(resolve=>{t.releaseHello=resolve;});
        }
        return reply;
      }
      if(command==='devices')return [{path:'usb-replugged'}];
      if(command==='firmware_prepare'){
        t.finalized=false;t.aborted=false;t.pending=false;
        return {lease:'retained-lease',image_sha256:'expected',manifest:{
          ...identity,ota_protocol:2,product:'manapool',size:5000,version:'test',signature_algorithm:'ecdsa-p256-sha256',signing_key_sha256:'c'.repeat(64),signature:'d'.repeat(128),
        }};
      }
      if(command==='firmware_release'){t.releases++;return;}
      if(command==='firmware_chunk'){if(t.heartbeatFails)throw Error('OTA_LEASE');return {offset:args.offset,length:4096,sha256:'a'.repeat(64),data:'ab'.repeat(4096)};}
      if(command==='firmware_usb_block'){
        if(args.session!=='session'||args.offset!==0)throw Error('Wrong session or offset');
        return {ok:false,error:'OTA_USB_BLOCK_CRC32'};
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
        if(args.request.op==='ota.write')t.pending=true;
        if(args.request.op==='ota.abort'){
          if(args.request.session!=='session')throw Error('Wrong cancel session');
          t.aborted=true;
          if(t.hello.ota.usb_stream_v2)Object.assign(t.hello.ota,{busy:false,state:'aborted'});
        }
        if(args.request.op==='ota.finalize')t.finalized=true;
        if(args.request.op==='ota.activate'&&t.loseActivate)throw Error('lost activation ACK');
        const state=t.aborted?'aborted':t.finalized?'ready':'receiving';
        return {ok:true,result:{state,session:'session',boot_id:'old',total:5000,next_offset:t.waiting?0:5000,chunk_size:4096,pending:t.pending,can_cancel:!t.pending}};
      }
      throw Error('Unexpected IPC '+command);
    }};
    const {mountFirmwareUpdate}=await import('/src/firmware-update.ts');
    mountFirmwareUpdate(()=> 'usb-original');
  }, identity);
  const prepare=async()=>{
    const bin=Buffer.alloc(5313);
    bin.write('MNPOTA2\0');
    bin.writeUInt32LE(5000,8);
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
  assert.match(await page.locator('#ota-state').textContent(),/已恢复/);

  await page.evaluate(()=>{const t=window.otaTest;t.loseBegin=false;t.waiting=true;Object.assign(t.hello.ota,{busy:false,state:'idle'});});
  await prepare();await page.locator('#ota-start').click();
  await page.waitForFunction(()=>window.otaTest.pending);
  await page.locator('#ota-abort').click();
  await page.evaluate(()=>{window.otaTest.pending=false;});
  await page.clock.runFor(1000);
  await page.waitForFunction(()=>!document.querySelector('#ota-image').disabled);
  assert.match(await page.locator('#ota-state').textContent(),/设备已确认取消/,'the transfer catch must not overwrite successful cancellation');

  await page.evaluate(()=>{
    const t=window.otaTest;
    Object.assign(t.hello.ota,{busy:false,state:'idle',usb_stream_v2:true});
  });
  await prepare();await page.locator('#ota-start').click();
  await page.clock.runFor(1500);
  await page.waitForFunction(()=>!document.querySelector('#ota-recheck').hidden);
  await page.clock.runFor(2500);
  assert.match(await page.locator('#ota-state').textContent(),/USB 固件区块 1.*CRC32 校验失败/);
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
  assert.match(await page.locator('#ota-state').textContent(),/CRC32 校验失败.*设备已确认取消.*可直接重新确认升级/);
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
  assert.deepEqual(errors,[]);
  console.log('OTA browser recovery PASS: unknown begin, USB replacement, specific USB block error, confirmed cancel and immediate retry, heartbeat lease loss, new-boot self-test, and exit while a recovery request is pending.');
} finally {await browser.close();await server.close();}
