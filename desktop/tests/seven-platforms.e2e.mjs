import {chromium} from 'playwright-core';
import assert from 'node:assert/strict';
import {createTestServer} from './test-server.mjs';
const server=await createTestServer();
const browser=await chromium.launch({channel:process.env.AQM_BROWSER??'msedge',headless:true});
try {
 const page=await browser.newPage({viewport:{width:1400,height:1050}}), errors=[];
 page.on('pageerror',e=>errors.push(e.message));
 await page.route('**/*',r=>new URL(r.request().url()).hostname==='127.0.0.1'?r.continue():r.abort());
 await page.clock.install();
 await page.addInitScript(()=>{
  window.calls=[]; window.fakeAccounts=[]; window.sessions={};
  window.__TAURI_INTERNALS__={invoke:async(command,args={})=>{
   window.calls.push({command,args:structuredClone(args)});
   if(command==='desktop_auto_refresh_allowed')return true;
   if(command==='account_list')return window.fakeAccounts;
   if(['templates_migrate_v3','templates_read','devices','oauth_profiles','credential_import_pending'].includes(command))return [];
   if(command==='credential_status')return {owner:'desktop',has_credentials:true,state:'ready',auth_type:'oauth'};
   if(['credential_import_cancel','provider_login_cancel'].includes(command))return true;
   if(command==='account_save'){window.fakeAccounts=window.fakeAccounts.filter(a=>a.id!==args.account.id);window.fakeAccounts.push(args.account);return args.account;}
   if(command==='render_card')return {width:args.layout.width,height:args.layout.height,encoding:'mono1-msb-black-hex',pixels:'00'.repeat(Math.ceil(args.layout.width*args.layout.height/8))};
   if(command==='provider_login_start'){const session='synthetic-'+args.draft.provider;window.sessions[session]=args.draft;return {session,provider:args.draft.provider,verification_uri:'https://example.invalid/device',user_code:'TEST-1234'};}
   if(command==='provider_login_status')return {state:'complete',account:window.sessions[args.session].id};
   const data={metrics:[{tag:'credits',label:'Credits',value:42,unit:'credits'}]};
   if(command==='run_query')return {ok:true,data,queried_at:Math.floor(Date.now()/1000)};
   if(['credential_import_probe','provider_login_probe'].includes(command)){
    if(args.commit){window.fakeAccounts=window.fakeAccounts.filter(a=>a.id!==args.account.id);window.fakeAccounts.push(args.account);}
    return {account:args.account,report:{ok:true,data,queried_at:Math.floor(Date.now()/1000)}};
   }
   throw Error('Unexpected synthetic IPC '+command);
  }};
 });
 await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
 await page.locator('#app:not([inert])').waitFor();
 const imports={
  copilot:{credentials:{githubAccessToken:'synthetic-root'}},
  kiro:{kiro_auth_token_raw:JSON.stringify({accessToken:'synthetic',refreshToken:'synthetic-refresh',authMethod:'idc',runtimeRegion:'eu-central-1',idcRegion:'ap-southeast-1',profileArn:'synthetic-profile',clientId:'synthetic-client',clientSecret:'synthetic-secret'})},
  grok:{credentials:{access_token:'synthetic',refresh_token:'synthetic-refresh',client_id:'synthetic-client',client_version:'1.2'}},
  codebuddy:{auth_raw:{access_token:'synthetic',refresh_token:'synthetic-refresh',uid:'synthetic-user',enterprise_id:'synthetic-org',domain:'synthetic-domain'}},
  'codebuddy-cn':{access_token:'synthetic',uid:'synthetic-cn'}, workbuddy:{access_token:'synthetic',uid:'synthetic-work'},
  zcode:{provider:'zai',credentials:{access_token:'synthetic',zcodeJwtToken:'synthetic-jwt',appVersion:'1.2'}},
 };
 for(const provider of ['trae','trae-solo','trae-cn','trae-solo-cn'])imports[provider]={trae_auth_raw:JSON.stringify({Token:'synthetic',clientId:'synthetic-client',loginHost:provider.includes('cn')?'api.trae.cn':'grow-normal.trae.ai',loginRegion:provider.includes('cn')?'CN':'SG',storeRegion:'SG',AIRegion:'SG',region:provider.includes('cn')?'CN':'SG'})};
 async function open(provider){if(!await page.locator('#add-account').isVisible())await page.locator('[data-page="accounts"]').click();await page.locator('#add-account').click();await page.locator('#wizard-provider').selectOption(provider);await page.locator('#wizard-next').click();}
 async function save(){await page.locator('#wizard-next').click();await page.getByRole('button',{name:'确认保存',exact:true}).waitFor();await page.locator('#wizard-next').click();await page.locator('#wizard-next').waitFor({state:'hidden'});}
 for(const [provider,credentials] of Object.entries(imports)){
  await open(provider);
  if(['grok','codebuddy','codebuddy-cn','workbuddy'].includes(provider))await page.getByRole('tab',{name:'导入认证资料',exact:true}).click();
  else assert.equal(await page.locator('#wizard-oauth-start').count(),0);
  await page.locator('#wizard-input').fill(JSON.stringify(credentials)); await save();
  const calls=await page.evaluate(()=>window.calls.filter(c=>c.command==='credential_import_probe'));
  const own=calls.filter(c=>c.args.account.provider===provider); assert.equal(own.length,2);assert.deepEqual(own.map(c=>c.args.commit),[false,true]);
  assert.equal(own[1].args.account.deploy_enabled,false);
  assert.ok(own[0].args.query.script.includes('function')||own[0].args.query.script.includes('local'));
  const c=own[0].args.credentials;
  if(provider==='copilot')assert.equal(c.access_token,'synthetic-root');
  if(provider==='kiro'){assert.equal(c.idc_region,'ap-southeast-1');assert.equal(c.profile_arn,'synthetic-profile');assert.ok(own[0].args.query.hosts.includes('oidc.ap-southeast-1.amazonaws.com'));}
  if(provider==='grok')assert.equal(c.client_version,'1.2');
  if(provider==='zcode'){assert.equal(c.provider,'zai');assert.equal(c.zcode_jwt_token,'synthetic-jwt');assert.equal(c.app_version,'1.2');}
  if(provider.startsWith('trae')){assert.equal(c.ai_region,'SG');assert.equal(c.client_id,'synthetic-client');assert.ok(c.login_host);}
  await page.locator('[data-account-tab="settings"]').click();assert.equal(await page.locator('#account-deploy-enabled').isDisabled(),true);assert.equal(await page.locator('#account-deploy-enabled').isChecked(),false);
  for(const id of ['transfer','stage','device','activate'])assert.equal(await page.locator('#v-'+id).isDisabled(),true);
  const prior=await page.evaluate(()=>window.calls.length);
  await page.evaluate(()=>{for(const id of ['transfer','stage','device','activate'])document.querySelector('#v-'+id).onclick();});
  await page.waitForTimeout(50);
  assert.equal((await page.evaluate(n=>window.calls.slice(n).filter(c=>['device_request','credential_transfer'].includes(c.command)),prior)).length,0);
 }
 assert.equal(await page.evaluate(()=>window.fakeAccounts.length),11);
 assert.equal(await page.evaluate(()=>window.calls.filter(c=>c.command.startsWith('oauth_')&&c.command!=='oauth_profiles').length),0);
 for(const provider of ['grok','codebuddy','codebuddy-cn','workbuddy']){
  await open(provider);await page.locator('#wizard-oauth-start').click();
  await page.getByRole('link',{name:/设备码：TEST-1234/}).waitFor();
   await page.clock.runFor(2000); await save();
  const own=await page.evaluate(p=>window.calls.filter(c=>c.command==='provider_login_probe'&&c.args.account.provider===p),provider);assert.deepEqual(own.map(c=>c.args.commit),[false,true]);
   await open(provider);await page.locator('#wizard-oauth-start').click();await page.locator('#wizard-oauth-cancel').waitFor();await page.locator('#wizard-close').click();
 }
 assert.equal(await page.evaluate(()=>window.calls.filter(c=>c.command==='provider_login_cancel').length),4);
 await page.locator('[data-page="settings"]').click();await page.locator('#desktop-refresh-enabled').check();await page.locator('#desktop-refresh-seconds').fill('30');await page.locator('#desktop-refresh-save').click();
 await page.clock.runFor(32000);await page.waitForFunction(()=>window.calls.filter(c=>c.command==='run_query').length>=15);
 const queried=await page.evaluate(()=>window.calls.filter(c=>c.command==='run_query').map(c=>c.args.account));assert.equal(new Set(queried).size,15);
 const drafts=await page.evaluate(()=>JSON.parse(localStorage.getItem('aqm.account-drafts')));for(const a of await page.evaluate(()=>window.fakeAccounts)){assert.equal(drafts[a.id].source,'desktop_live');assert.equal(drafts[a.id].metrics[0].value,42);}
 const batch=await page.evaluate(async()=>{
  const {mountSync}=await import('/src/sync.ts'), {defaultLayout}=await import('/src/model.ts');
  const calls=[],reports=[];
  const previous=window.__TAURI_INTERNALS__.invoke;
  window.__TAURI_INTERNALS__.invoke=async(command,args)=>{
   calls.push({command,args});
   if(command==='device_request'){
     if(args.request.op==='hello')return {ok:true,result:{protocol:3,device_id:'synthetic-device',max_accounts:32,capabilities:{account_registry:true,query_runtime:true,dual_card_layout:true,account_display_privacy:true,deferred_bundle_activation:true}}};
    if(args.request.op==='account.list')return {ok:true,result:{accounts:[]}};
   }
   throw Error('Unexpected write in excluded batch '+command);
  };
  document.addEventListener('aqm-sync-report',e=>reports.push(e.detail),{once:true});
  const snapshots=window.fakeAccounts.map(a=>({metadata:{...a,deploy_enabled:true},bundle:{runtime_abi:2,script:'synthetic',layout:defaultLayout(),hosts:[],interval_seconds:300}}));
  const sync=mountSync({path:()=> 'synthetic-path',snapshots:()=>snapshots,merge:async()=>{},work:async f=>f(),message:()=>{},resolveConflict:async()=> 'skip'});
  await sync.pushAll();window.__TAURI_INTERNALS__.invoke=previous;return {calls,reports};
 });
 assert.ok(batch.reports.length);assert.equal(batch.reports[0].items.length,15);assert.ok(batch.reports[0].items.every(i=>i.status==='skipped'));
 assert.ok(batch.calls.every(c=>c.command==='device_request'&&['hello','account.list'].includes(c.args.request.op)));
 assert.deepEqual(errors,[]);console.log('PASS seven platforms / eleven IDs: real UI imports, exact probe fields, confirmed save, device-only guards, provider logins and refresh; all external traffic blocked');
}finally{await browser.close();await server.close();}
