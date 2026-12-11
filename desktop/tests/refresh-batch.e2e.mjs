import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { createTestServer } from './test-server.mjs';
const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 1365, height: 1000 } });
  const errors = []; page.on('pageerror', e => errors.push(e.message));
  // No real native bridge, account store, keyring, device, or supplier is used.
  await page.route('**/*', route => new URL(route.request().url()).hostname === '127.0.0.1' ? route.continue() : route.abort());
  await page.clock.install();
  await page.addInitScript(() => {
    window.fakeAccounts = [{ id:'acc_a',provider:'deepseek',account_name:'甲',remark:'',enabled:true },{ id:'acc_b',provider:'deepseek',account_name:'乙',remark:'',enabled:true }];
    window.queryCalls=[]; window.probeCalls=[];
    window.resumeCalls=[];
    window.__TAURI_INTERNALS__={invoke:async(command,args)=>{
      if(command==='desktop_auto_refresh_allowed')return true;
      if(command==='account_list')return window.fakeAccounts;
      if(['templates_migrate_v3','templates_read','devices','oauth_profiles'].includes(command))return [];
      if(command==='credential_status')return {owner:'desktop',has_credentials:true,auth_type:'api_key'};
      if(command==='credential_import_cancel')return true;
      if(command==='credential_import_pending')return [{key:'a'.repeat(64),account:{id:'acc_recovered',provider:'codex',account_name:'重启恢复账号',remark:'',enabled:true},hosts:['chatgpt.com']}];
      if(command==='credential_import_discard')return true;
      if(command==='account_save'){const i=window.fakeAccounts.findIndex(a=>a.id===args.account.id); if(i>=0)window.fakeAccounts[i]=args.account;else window.fakeAccounts.push(args.account);return args.account;}
      if(command==='render_card')return {width:args.layout.width,height:args.layout.height,encoding:'mono1-msb-black-hex',pixels:'00'.repeat(Math.ceil(args.layout.width*args.layout.height/8))};
      const data={metrics:[{tag:'balance.CNY.total_balance',label:'余额',value:12,unit:'CNY'}]};
      if(command==='credential_import_resume') { window.resumeCalls.push({commit:args.commit,account:args.account.id}); if(args.commit)window.fakeAccounts.push(args.account);return {account:args.account,report:{ok:true,data}}; }
      if(command==='run_query'){window.queryCalls.push(args.account);return {ok:true,data,queried_at:Math.floor(Date.now()/1000)};}
      if(command==='credential_import_probe'){
        window.probeCalls.push({id:args.account.id,commit:args.commit});
        if(args.credentials.api_key==='fixture-bad')throw Error('HTTP_UNAUTHORIZED fixture-secret-must-not-display');
        if(args.commit)window.fakeAccounts.push(args.account);
        return {account:args.account,report:{ok:true,data}};
      }
      throw Error('Unexpected synthetic IPC '+command);
    }};
  });
  const url=`http://127.0.0.1:${server.httpServer.address().port}`;
  await page.goto(url); await page.locator('#app:not([inert])').waitFor();
  assert.deepEqual(await page.evaluate(()=>window.queryCalls),[]);
  await page.locator('[data-page="settings"]').click();
  await page.locator('#desktop-refresh-seconds').fill('30'); await page.locator('#desktop-refresh-save').click();
  await page.clock.runFor(29000); assert.deepEqual(await page.evaluate(()=>window.queryCalls),[]);
  await page.clock.runFor(2000); await page.waitForFunction(()=>window.queryCalls.length===2);
  assert.deepEqual((await page.evaluate(()=>window.queryCalls)).sort(),['acc_a','acc_b']);
  await page.locator('#account-refresh-mode').selectOption('custom'); await page.locator('#account-refresh-seconds').fill('60'); await page.locator('#account-refresh-save').click();
  await page.locator('#account-refresh-seconds').fill('29');
  await page.locator('#account-refresh-mode').selectOption('off');
  assert.equal(await page.locator('#account-refresh-seconds').isDisabled(),true);
  await page.locator('#account-refresh-save').click();
  assert.equal(await page.evaluate(()=>JSON.parse(localStorage.getItem('aqm.desktop-refresh')).accounts.acc_a.seconds),60);
  await page.locator('#account-refresh-mode').selectOption('follow'); await page.locator('#account-refresh-save').click();
  assert.match(await page.locator('#account-refresh-effective').textContent(),/继承桌面默认/);
  await page.locator('#account-refresh-mode').selectOption('custom'); await page.locator('#account-refresh-save').click();
  await page.locator('#desktop-refresh-enabled').uncheck(); await page.locator('#desktop-refresh-save').click();
  const settings=await page.evaluate(()=>JSON.parse(localStorage.getItem('aqm.desktop-refresh')));
  assert.equal(settings.enabled,false); assert.equal(settings.accounts.acc_a.seconds,60);
  const before=(await page.evaluate(()=>window.queryCalls)).length; await page.clock.runFor(65000); assert.equal((await page.evaluate(()=>window.queryCalls)).length,before);
  await page.locator('[data-page="accounts"]').click();
  await page.locator('[data-account="acc_a"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  const local = page.locator('#profile-desktop-refresh');
  assert(await local.locator('#account-refresh-mode').isVisible());
  assert.equal(await local.locator('#account-refresh-seconds').inputValue(), '60');
  await local.locator('#account-refresh-seconds').fill('90');
  await local.locator('#account-refresh-save').click();
  assert.equal(await page.evaluate(()=>JSON.parse(localStorage.getItem('aqm.desktop-refresh')).accounts.acc_a.seconds),90);
  assert.equal(await page.locator('[data-page-view="settings"]').isVisible(),false);
  await page.locator('[data-page="accounts"]').click();
  await page.locator('#add-account').click(); await page.locator('#wizard-next').click();
  await page.getByRole('tab',{name:'导入认证资料',exact:true}).click();
  await page.locator('#wizard-input').fill(JSON.stringify([{api_key:'fixture-one',name:'批量一'},{api_key:'fixture-bad',name:'批量错误'},{api_key:'fixture-three',name:'批量三'},{api_key:'fixture-one',name:'批量一'}]));
  await page.locator('#wizard-batch').click();
  await page.locator('#batch-verify').click(); await page.waitForFunction(()=>!document.querySelector('#batch-close').disabled);
  assert.match(await page.locator('#batch-status').textContent(),/2已验证/);
  assert.equal((await page.locator('#batch-items').textContent()).includes('fixture-secret'),false);
  await page.locator('#batch-save').click(); await page.waitForFunction(()=>document.querySelector('#batch-status').textContent.includes('2已保存'));
  assert.equal(await page.evaluate(()=>window.fakeAccounts.length),4);
  assert.deepEqual(await page.evaluate(()=>window.probeCalls.filter(c=>c.commit).length),2);
  await page.locator('#batch-close').click(); await page.locator('#wizard-close').click();
  await page.reload(); await page.locator('#app:not([inert])').waitFor();
  assert.equal(await page.locator('#desktop-refresh-enabled').isChecked(),false);
  await page.locator('[data-page="accounts"]').click();
  await page.locator('#restore-imports').click(); await page.locator('#batch-verify').click();
  await page.waitForFunction(()=>document.querySelector('#batch-status').textContent.includes('1已验证'));
  await page.locator('#batch-save').click(); await page.waitForFunction(()=>document.querySelector('#batch-status').textContent.includes('1已保存'));
  assert.deepEqual(await page.evaluate(()=>window.resumeCalls),[{commit:false,account:'acc_recovered'},{commit:true,account:'acc_recovered'}]);
  await page.locator('#batch-close').click();
  assert.deepEqual(errors,[]); console.log('PASS synthetic refresh settings, delayed scheduling, global stop, batch partial failure and confirmed save');
} finally { await browser.close(); await server.close(); }
