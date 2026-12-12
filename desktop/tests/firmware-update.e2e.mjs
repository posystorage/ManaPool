import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { mkdir } from 'node:fs/promises';
import { resolve } from 'node:path';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
const out = resolve('test-results/firmware-update'); await mkdir(out, { recursive: true });
const manifest = { schema:2,product:'manapool',board_id:'esp32s3-monitor',target:'esp32s3',version:'0.13.0',size:5000,sha256:'a'.repeat(64),baseline_id:'aqm-s3-flex-v2',layout_id:'aqm-app4x2-res7-cfgflex-v2',config_schema:1,ota_protocol:2,resource_sha256:'b'.repeat(64),signature_algorithm:'ecdsa-p256-sha256',signing_key_sha256:'c'.repeat(64),signature:'d'.repeat(128) };
try {
  const page = await browser.newPage({ viewport: { width:1365,height:1100 } });
  const errors=[]; page.on('pageerror',e=>errors.push(e.message));
  const dialogs=[]; page.on('dialog',d=>{
    dialogs.push(d.message());
    return d.message().includes('前 3 块') ? d.accept() : d.dismiss();
  });
  await page.route('**/*',r=>new URL(r.request().url()).hostname==='127.0.0.1'?r.continue():r.abort());
  await page.addInitScript(m=>{
    window.otaMock={calls:[],state:'idle',offset:0,pending:false,abortDone:false,booted:false,
      bootState:'confirmed',oldBoot:'boot-old',reboots:0,connected:false,ports:['COM7'],desktopConfirmation:false,
      holdWrites:false,committed:[],releases:[],lease:'',prepared:0,usbStream:false,blockOffsets:[],
      lan:false,lanSize:16*1024*8,lanOffsets:[],lanCompleted:[]};
    const x=window.otaMock;
    const hello=()=>({protocol:3,device_id:'AQM-MOCK-OTA',firmware:'0.12.0',capabilities:{records:true,desktop_session:true,query_runtime:false},ota:{...m,ota_protocol:2,desktop_confirmation:x.desktopConfirmation,boot_id:x.oldBoot,boot_state:x.bootState,busy:!x.booted&&!['idle','aborted','failed'].includes(x.state),pending:!x.booted&&x.pending,state:x.booted?'idle':x.state,running_version:x.booted?m.version:'0.12.0',running_sha256:x.booted?'c'.repeat(64):'d'.repeat(64),ota_signed_release:true,usb_stream_v2:x.usbStream,lan_binary_v1:x.lan}});
    const status=()=>({state:x.state,session:'fixture-session',boot_id:x.oldBoot,next_offset:x.offset,total:x.lan?x.lanSize:m.size,chunk_size:x.lan?16*1024:4096,pending:x.pending,can_cancel:['preparing','receiving','ready'].includes(x.state),
      ...(x.lan?{accepted_bytes:x.offset,write_window:2,completed_blocks:x.lanCompleted.slice(-2)}:{})});
    window.__TAURI_INTERNALS__={invoke:async(command,args={})=>{
      x.calls.push([command,args.request?.op]);
      if(command==='desktop_auto_refresh_allowed')return false;
      if(command==='account_list')return [{id:'fixture-a',provider:'deepseek',account_name:'模拟账号',remark:'',enabled:true}];
      if(command==='devices')return x.connected?[{path:'fixture-hid',serial:'MOCK',name:'模拟设备'}]:[];
      if(command==='lan_discover')return x.lan?[{device_id:'AQM-MOCK-OTA',host:'192.168.1.23'}]:[];
      if(command==='lan_request')return {ok:true,result:args.request.op==='hello'?hello():{}};
      if(command==='rom_boot_devices'){
        const ports=x.ports;
        if(x.holdRom){
          x.holdRom=false;
          await new Promise(resolve=>{ x.releaseRom=resolve; });
        }
        return ports;
      }
      if(['templates_migrate_v3','templates_read','oauth_profiles','credential_import_pending'].includes(command))return [];
      if(command==='credential_status')return {state:'missing'};
      if(command==='render_card')return {width:args.layout.width,height:args.layout.height,encoding:'mono1-msb-black-hex',pixels:'00'.repeat(Math.ceil(args.layout.width*args.layout.height/8))};
      if(command==='device_request'){
        if(!x.connected)throw Error('Device disconnected');
        return {ok:true,result:args.request.op==='hello'?hello():{}};
      }
      if(command==='firmware_prepare'){
        if(String.fromCharCode(...args.image.slice(0,8))!=='MNPOTA2\0')throw Error('OTA_PACKAGE_HEADER');
        const size=x.lan?x.lanSize:m.size;
        if(args.manifest!==undefined||args.image.length!==size+313)throw Error('Expected one packaged image');
        const resource_sha256=args.image.slice(76,108).map(b=>b.toString(16).padStart(2,'0')).join('');
        if(x.lease)throw Error('Overlapping package leases');
        x.lease='fixture-lease-'+(++x.prepared);
        return {lease:x.lease,image_sha256:'c'.repeat(64),manifest:{...m,size,resource_sha256}};
      }
      if(command==='firmware_chunk'){const length=Math.min(4096,m.size-args.offset);return {offset:args.offset,length,sha256:'e'.repeat(64),data:'00'.repeat(length)};}
      if(command==='firmware_usb_block'){
        assertWrite();
        if(!x.usbStream||args.lease!==x.lease||args.session!=='fixture-session'||args.offset!==x.offset)throw Error('Unexpected USB block');
        x.blockOffsets.push(args.offset);
        x.offset=Math.min(x.offset+4096,m.size);
        x.committed.push(x.offset);
        if(args.offset===0)throw Error('synthetic USB block ACK loss');
        return {ok:true,result:{next_offset:x.offset}};
      }
      if(command==='firmware_lan_block'){
        assertWrite();
        if(!x.lan||args.lease!==x.lease||args.session!=='fixture-session'||args.offset!==x.offset)throw Error('Unexpected LAN block');
        const offset=x.offset;
        const length=16*1024;
        x.lanOffsets.push(offset);
        x.offset+=length;
        x.lanCompleted.push({offset,length,wait_us:4400,flash_us:82000,hash_us:1000});
        return {ok:true,result:{...status(),timing:{offset,length,recv_us:319000,auth_us:6666,queue_us:400}},
          desktop_timing:{offset,length,dispatch_us:700,transport:{lock_us:3,encode_us:500,total_us:356000,
            attempts:[{paced:false,status:200,request_to_headers_us:333000,response_validation_us:22000}]}}};
      }
      if(command==='firmware_release'){
        if(args.lease!==x.lease)throw Error('Unknown package lease');
        x.releases.push(x.state);x.lease='';return;
      }
      if(command==='firmware_request'){
        const r=args.request;
        if(r.op==='hello')return {ok:true,result:hello()};
        if(r.op==='ota.begin'){
          if(!x.desktopConfirmation||r.confirmation!==true)throw Error('Desktop confirmation is required');
          if(r.usb_stream!==(x.usbStream?true:undefined))throw Error('Unexpected USB OTA mode');
          if(r.lan_binary!==(x.lan?true:undefined))throw Error('Unexpected LAN OTA mode');
          x.state='preparing';x.offset=0;x.pending=false;x.abortDone=false;x.committed=[];
          x.booted=false;
        }
        if(r.op==='ota.status'){
          if(x.state==='preparing')x.state='receiving';
          if(x.pending&&!x.holdWrites){if(x.pendingReads++>0){x.pending=false;x.offset=x.commitTo;x.committed.push(x.offset);}}
          if(x.state==='verifying')x.state='ready';
          if(x.state==='aborting'&&x.abortDone)x.state='aborted';
        }
        if(r.op==='ota.write'){if(x.usbStream)throw Error('Legacy write during USB streaming');assertWrite();x.pending=true;x.pendingReads=0;x.commitTo=r.offset+r.length;}
        if(r.op==='ota.finalize')x.state='verifying';
        if(r.op==='ota.abort')x.state=x.lan?'aborted':'aborting';
        if(r.op==='ota.activate'){
          if(x.state!=='ready'||x.offset!==m.size||r.confirmation!==true)throw Error('Activation before verification');
          x.state='rebooting';x.booted=true;x.oldBoot=`boot-new-${++x.reboots}`;x.bootState='pending_verify';
          throw Error('synthetic disconnect after activation');
        }
        return {ok:true,result:status()};
      }
      throw Error('Unexpected synthetic IPC '+command);
    }};
    function assertWrite(){if(x.state!=='receiving'||x.pending)throw Error('write before confirmation or while pending');}
  },manifest);
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  await page.locator('[data-page="devices"]').click();
  assert(await page.locator('[data-device-panel="connection"]').isVisible());
  await page.waitForTimeout(2200);
  assert.equal(await page.evaluate(() => window.otaMock.calls.filter(call => call[0] === 'rom_boot_devices').length), 0);
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.getByText('检测到 ESP32 USB 下载接口（COM7）', {exact:true}).waitFor({ timeout: 1500 });
  assert.equal(await page.locator('.firmware-development').count(), 0);
  const help = page.locator('#ota-rom-help');
  await help.waitFor();
  const guidance = await help.innerText();
  assert.match(guidance, /先恢复连接[\s\S]+整片擦除[\s\S]+清除设备账号[\s\S]+备份配置并取回续期凭据/);
  assert.match(guidance, /ManaPool-initialization-windows-x64\.zip.*HEX 镜像.*无需另行下载/);
  assert.match(guidance, /完整解压.*USB BOOT.*双击 Flash-ManaPool\.cmd.*核对目标设备和端口.*输入 Y 确认整片擦除/);
  assert.match(guidance, /此页面不会执行整片擦除/);
  assert.doesNotMatch(guidance, /Flash-ESP32-recovery|Flash-ManaPool-initialize\.cmd|ManaPool-initialization\.hex/);
  assert(await help.locator('#ota-project').isVisible());
  assert.equal(await page.locator('#project-link').getAttribute('href'), 'https://github.com/posystorage/ManaPool');
  assert.equal(await page.locator('#ota-start').isDisabled(),true);
  await page.locator('[data-device-tab="home"]').click();
  await page.evaluate(()=>{ const x=window.otaMock; x.ports=['COM8']; x.holdRom=true; });
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.waitForFunction(()=>window.otaMock.releaseRom);
  await page.locator('[data-device-tab="home"]').click();
  await page.evaluate(()=>{
    const x=window.otaMock;
    x.ports=['COM9'];
    x.romCount=x.calls.filter(call=>call[0]==='rom_boot_devices').length;
    window.staleRomDisplayed=false;
    new MutationObserver(records=>{
      if(records.some(record=>[...record.addedNodes].some(node=>node.textContent.includes('COM8'))))
        window.staleRomDisplayed=true;
    }).observe(document.querySelector('#ota-device-state'),{childList:true});
  });
  await page.locator('[data-device-tab="maintenance"]').click();
  assert(await page.evaluate(()=>window.otaMock.calls.filter(call=>call[0]==='rom_boot_devices').length===window.otaMock.romCount));
  await page.evaluate(()=>window.otaMock.releaseRom());
  await page.getByText('检测到 ESP32 USB 下载接口（COM9）', {exact:true}).waitFor({ timeout: 1500 });
  assert.equal(await page.evaluate(()=>window.staleRomDisplayed),false);
  const choose = async m => {
    const bin=Buffer.alloc(313+m.size);
    bin.write('MNPOTA2\0');
    bin.writeUInt32LE(m.size,8);
    Buffer.from(m.resource_sha256,'hex').copy(bin,76);
    await page.locator('#ota-image').setInputFiles({name:'app.bin',mimeType:'application/octet-stream',buffer:bin});
  };
  await choose(manifest);
  await page.getByText('已选升级包，等待连接设备后自动检查。').waitFor();
  await page.evaluate(()=>{window.otaMock.connected=true;window.otaMock.ports=[];});
  await page.locator('#ota-device-state').getByText(/旧版 OTA/).waitFor();
  assert.equal(await page.locator('#ota-start').isDisabled(),true);
  assert.equal(await page.locator('#devices').inputValue(), 'fixture-hid');
  assert.equal(await page.locator('.firmware-files input[type="file"]').count(),1);
  await page.evaluate(()=>{window.otaMock.desktopConfirmation=true;});
  await page.locator('[data-page="settings"]').click();
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.locator('#ota-start:not([disabled])').waitFor();
  assert.equal(await page.evaluate(()=>window.otaMock.lease),'');
  assert.deepEqual(await page.evaluate(()=>window.otaMock.calls.filter(c=>c[0]==='firmware_request')),[]);
  await page.locator('#ota-image').setInputFiles({name:'raw.bin',mimeType:'application/octet-stream',buffer:Buffer.alloc(manifest.size)});
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('缺少升级包头'));
  await page.locator('#ota-image:not([disabled])').waitFor();
  await choose({...manifest,resource_sha256:'0'.repeat(64)});
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('升级包检查失败：升级包的共享资源与设备不匹配'));
  assert.equal(await page.locator('#ota-start').isDisabled(),true);
  await page.locator('#ota-image:not([disabled])').waitFor();
  assert.equal(await page.evaluate(()=>window.otaMock.prepared),2);
  assert.deepEqual(await page.evaluate(()=>window.otaMock.releases.splice(0)),['idle','idle']);
  await choose(manifest); await page.locator('#ota-start:not([disabled])').waitFor();
  await page.evaluate(()=>window.otaMock.oldBoot='boot-changed');
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('升级失败：设备已更换或重启'));
  assert.equal(await page.evaluate(()=>window.otaMock.calls.some(c=>c[1]==='ota.begin')),false);
  await choose(manifest); await page.locator('#ota-start:not([disabled])').waitFor();
  await page.evaluate(()=>window.otaMock.holdWrites=true);
  await page.locator('.firmware-update').screenshot({path:resolve(out,'desktop-preflight.png')});
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>window.otaMock.pending);
  assert.deepEqual(await page.evaluate(()=>window.otaMock.committed),[]);
  await page.locator('[data-page="settings"]').click();
  assert.match(await page.locator('#settings-runtime').textContent(),/固件升级进行中/);
  await page.screenshot({path:resolve(out,'independent-settings.png'),fullPage:true});
  await page.locator('[data-page="devices"]').click();
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.evaluate(()=>window.otaMock.holdWrites=false);
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('新固件正在启动自检'));
  assert.equal(await page.evaluate(()=>Boolean(window.otaMock.lease)),true);
  assert.deepEqual(await page.evaluate(()=>window.otaMock.committed),[4096,5000]);
  assert.equal(await page.locator('#ota-progress').getAttribute('value'),'100');
  await page.locator('[data-device-tab="home"]').click();
  await page.evaluate(()=>window.otaMock.bootState='confirmed');
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('升级成功') && !window.otaMock.lease);
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.locator('#ota-image:not([disabled])').waitFor();
  assert.deepEqual(await page.evaluate(()=>window.otaMock.calls.filter(c=>c[1]==='ota.activate').length),1);
  assert.equal(await page.evaluate(()=>window.otaMock.releases.at(-1)),'rebooting');
  await page.screenshot({path:resolve(out,'device-confirmed.png'),fullPage:true});
  await choose(manifest); await page.locator('#ota-start:not([disabled])').waitFor();
  const releasesBeforeCancel = await page.evaluate(()=>window.otaMock.releases.length);
  await page.locator('#ota-start').click();
  await page.locator('#ota-abort:not([disabled])').waitFor();await page.locator('#ota-abort').click();
  await page.waitForFunction(()=>window.otaMock.state==='aborting');
  await page.waitForTimeout(650);
  assert.equal(await page.locator('#ota-image').isDisabled(),true);
  assert.equal(await page.evaluate(()=>window.otaMock.releases.length),releasesBeforeCancel);
  await page.evaluate(()=>window.otaMock.abortDone=true);
  await page.locator('#ota-image:not([disabled])').waitFor();
  assert.equal(await page.evaluate(()=>window.otaMock.releases.at(-1)),'aborted');
  assert.doesNotMatch(await page.locator('#ota-state').textContent(),/升级成功/);
  await choose(manifest); await page.locator('#ota-start:not([disabled])').waitFor();
  await page.evaluate(()=>{window.otaMock.usbStream=true;window.otaMock.calls.length=0;});
  await page.locator('#ota-start').click();
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('新固件正在启动自检'));
  assert.deepEqual(await page.evaluate(()=>window.otaMock.blockOffsets),[0,4096]);
  assert.equal(await page.evaluate(()=>window.otaMock.calls.some(c=>c[0]==='firmware_chunk'||c[1]==='ota.write')),false);
  assert.equal(await page.locator('#ota-progress').getAttribute('value'),'100');
  await page.evaluate(()=>window.otaMock.bootState='confirmed');
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('升级成功'));
  await page.evaluate(()=>{const x=window.otaMock; x.lan=true; x.usbStream=false; x.calls.length=0;});
  await page.locator('[data-device-tab="connection"]').click();
  await page.locator('#v-lan-list').locator('option[value="AQM-MOCK-OTA"]').waitFor({state:'attached'});
  await page.locator('#v-connect').click();
  await page.locator('[data-device-tab="maintenance"]').click();
  await page.locator('#ota-device-state').getByText(/Wi-Fi/).waitFor();
  await choose({...manifest,size:16*1024*8});
  await page.locator('#ota-test:not([disabled])').waitFor({state:'attached'});
  await page.locator('#ota-trace-panel summary').click();
  await page.locator('#ota-test').click();
  await page.waitForFunction(()=>document.querySelector('#ota-state').textContent.includes('Wi-Fi 传输测试成功，未切换固件。'));
  assert.deepEqual(await page.evaluate(()=>window.otaMock.lanOffsets),[0,16384,32768]);
  assert.equal(await page.evaluate(()=>window.otaMock.calls.some(c=>c[1]==='ota.finalize'||c[1]==='ota.activate')),false);
  assert.equal(await page.evaluate(()=>window.otaMock.releases.at(-1)),'aborted');
  assert.match(await page.locator('#ota-log').textContent(),/200\/333\.00\/22\.00\s+319\.00\s+6\.67\s+0\.40\s+4\.40\s+82\.00/);
  await page.setViewportSize({width:780,height:1000});await page.locator('[data-page="settings"]').click();
  await page.screenshot({path:resolve(out,'settings-narrow.png'),fullPage:true});
  assert.deepEqual(errors,[]);
  assert.equal(dialogs.length,1);
  assert.match(dialogs[0],/备用应用槽的前 3 块/);
  console.log('PASS synthetic OTA: ROM candidate, legacy guidance, automatic preflight, boot identity change, single desktop confirmation, legacy and USB streaming activation, lost USB block ACK, verified reboot, confirmed cancel, and three-block LAN timing test; screenshots '+out);
} finally {await browser.close();await server.close();}
