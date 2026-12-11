import {chromium} from 'playwright-core';
import assert from 'node:assert/strict';
import {createTestServer} from './test-server.mjs';
const server=await createTestServer();
const browser=await chromium.launch({channel:process.env.AQM_BROWSER??'msedge',headless:true});
try {
 const page=await browser.newPage({viewport:{width:1400,height:1050}}), errors=[];
 page.on('pageerror',e=>errors.push(e.message));
 page.setDefaultTimeout(8000);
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
  kiro:{kiro_auth_token_raw:JSON.stringify({accessToken:'synthetic',refreshToken:'synthetic-refresh',authMethod:'idc',runtimeRegion:'eu-central-1',idcRegion:'ap-southeast-1',profileArn:'synthetic-profile',clientId:'synthetic-client',clientSecret:'synthetic-secret',clientSecretExpiresAt:2000000000000})},
  grok:{credentials:{access_token:'synthetic',refresh_token:'synthetic-refresh',client_id:'synthetic-client',client_version:'1.2'}},
  codebuddy:{auth_raw:{access_token:'synthetic',refresh_token:'synthetic-refresh',uid:'synthetic-user',enterprise_id:'synthetic-org',domain:'synthetic-domain'}},
  'codebuddy-cn':{access_token:'synthetic',refresh_token:'synthetic-rt-cn',uid:'synthetic-cn'}, workbuddy:{access_token:'synthetic',refresh_token:'synthetic-rt-work',uid:'synthetic-work'},
  zcode:{provider:'zai',credentials:{access_token:'synthetic',zcodeJwtToken:'synthetic-jwt',appVersion:'1.2'}},
 };
 for(const provider of ['trae','trae-solo','trae-cn','trae-solo-cn'])imports[provider]={trae_auth_raw:JSON.stringify({Token:'synthetic',TokenExpireAt:2000000000000,routingRegion:provider.includes('cn')?'CN':'SG',RefreshToken:'excluded',privateKeyPEM:'must-not-leave-device',clientId:'synthetic-client',loginHost:provider.includes('cn')?'api.trae.cn':'grow-normal.trae.ai',loginRegion:provider.includes('cn')?'CN':'SG',storeRegion:'SG',AIRegion:'SG',region:provider.includes('cn')?'CN':'SG'})};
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
  if(provider==='kiro'){assert.equal(c.registration_expires_at,2000000000);assert.ok(own[0].args.query.hosts.length <= 3);assert.ok(own[0].args.query.hosts.includes('management.eu-central-1.kiro.dev'));assert.equal(c.idc_region,'ap-southeast-1');assert.equal(c.profile_arn,'synthetic-profile');assert.ok(own[0].args.query.hosts.includes('oidc.ap-southeast-1.amazonaws.com'));}
  if(provider==='grok')assert.equal(c.client_version,'1.2');
  if(provider==='zcode'){assert.equal(c.access_token,undefined);assert.equal(c.provider,'zai');assert.equal(c.zcode_jwt_token,'synthetic-jwt');assert.equal(c.app_version,'1.2');}
  if(provider.startsWith('trae')){assert.equal(c.routing_region,provider.includes('cn')?'CN':'SG');assert.equal(c.expires_at,2000000000);assert.ok(!c.refresh_token&&!JSON.stringify(c).includes('must-not-leave-device'));assert.equal(c.ai_region,'SG');assert.equal(c.client_id,'synthetic-client');assert.ok(c.login_host);}
  await page.locator('[data-account-tab="settings"]').click();
  const check=page.locator('#account-deploy-enabled'), mode=page.locator('#deployment-mode');
  assert.equal(await check.isEnabled(),true,provider);
  assert.equal(await check.isChecked(),false,provider);
  const renewable=['kiro','grok','codebuddy','codebuddy-cn','workbuddy'].includes(provider);
  const initial=renewable?'direct':provider==='copilot'?'snapshot':'access';
  assert.equal(await mode.inputValue(),initial);
  assert.deepEqual(await mode.locator('option').evaluateAll(o=>o.map(v=>v.value)),renewable?['direct','access','snapshot']:['access','snapshot']);
  const id=own[1].args.account.id;
  await check.check();
  await page.waitForFunction(id=>window.fakeAccounts.find(a=>a.id===id)?.deploy_enabled,id);
  assert.equal(await page.locator('#push-current-account').isDisabled(),true,'unconnected target');
  await mode.selectOption(initial==='snapshot'?'access':'snapshot');
  await page.waitForFunction(({id,initial})=>JSON.parse(localStorage.getItem('aqm.account-drafts'))[id]?.delivery===(initial==='snapshot'?'access':'snapshot'),{id,initial});
  if(provider==='copilot')assert.match(await page.locator('#deployment-note').innerText(),/GitHub/);
  await mode.selectOption(initial);
  await check.uncheck();
  await page.waitForFunction(id=>window.fakeAccounts.find(a=>a.id===id)?.deploy_enabled===false,id);
  assert.equal(await page.evaluate(()=>window.calls.some(c=>c.command==='credential_transfer')),false);
 }
 assert.equal(await page.evaluate(()=>window.fakeAccounts.length),11);
 assert.equal(await page.evaluate(()=>window.calls.filter(c=>c.command.startsWith('oauth_')&&c.command!=='oauth_profiles').length),0);
 for(const provider of ['grok','codebuddy','codebuddy-cn','workbuddy']){
  await open(provider);await page.locator('#wizard-oauth-start').click();
  await page.getByRole('link',{name:/设备码：TEST-1234/}).waitFor();
   await page.clock.runFor(2000); await save();
  const own=await page.evaluate(p=>window.calls.filter(c=>c.command==='provider_login_probe'&&c.args.account.provider===p),provider);assert.deepEqual(own.map(c=>c.args.commit),[false,true]);assert.equal(own.at(-1).args.account.deploy_enabled,false);
   await open(provider);await page.locator('#wizard-oauth-start').click();await page.locator('#wizard-oauth-cancel').waitFor();await page.locator('#wizard-close').click();
 }
 assert.equal(await page.evaluate(()=>window.calls.filter(c=>c.command==='provider_login_cancel').length),4);
 await page.locator('[data-page="settings"]').click();await page.locator('#desktop-refresh-enabled').check();await page.locator('#desktop-refresh-seconds').fill('30');await page.locator('#desktop-refresh-save').click();
 // The scheduler starts one account per one-second tick after the 30s interval.
 await page.clock.runFor(46000);await page.waitForFunction(()=>window.calls.filter(c=>c.command==='run_query').length>=15);
 const queried=await page.evaluate(()=>window.calls.filter(c=>c.command==='run_query').map(c=>c.args.account));assert.equal(new Set(queried).size,15);
 const drafts=await page.evaluate(()=>JSON.parse(localStorage.getItem('aqm.account-drafts')));for(const a of await page.evaluate(()=>window.fakeAccounts)){assert.equal(drafts[a.id].source,'desktop_live');assert.equal(drafts[a.id].metrics[0].value,42);}
 const batches=await page.evaluate(async()=>{
  const {mountSync}=await import('/src/sync.ts');
  const {snapshotForDevice}=await import('/src/account-workspace.ts');
  const before=window.__TAURI_INTERNALS__.invoke, confirm=window.confirm;
  const drafts=JSON.parse(localStorage.getItem('aqm.account-drafts'));
  const records=window.calls.filter(c=>c.command==='credential_import_probe'&&c.args.commit).map(c=>c.args);
  const byId=new Map(records.map(a=>[a.account.id,a]));
  const report=[], results=[];
  document.addEventListener('aqm-sync-report',e=>report.push(e.detail));
  try {
   for(const mode of ['excluded','cancel','accepted','snapshot','legacy']){
    const writes=[], prompts=[];
    const device='synthetic-board-'+mode;
    const selection=records.map(({account})=>{
     const metadata={...account,deploy_enabled:mode!=='excluded'};
     const draft={...drafts[account.id]};
     if(mode==='snapshot') draft.delivery='snapshot';
     if(mode==='accepted'||mode==='cancel') draft.delivery=account.provider==='copilot'?'access':draft.delivery;
     return snapshotForDevice(metadata,{[account.id]:draft});
    });
    window.confirm=question=>{prompts.push(question);return mode!=='cancel';};
    window.__TAURI_INTERNALS__.invoke=async(command,args={})=>{
     if(command==='credential_status'){
      const current=byId.get(args.account);
      if(!current)return before(command,args);
      return {owner:'desktop',has_access_token:true,has_refresh_token:!!current.credentials.refresh_token,
       approval_version:'a'.repeat(64),device_hosts:current.query.hosts};
     }
     if(command==='credential_transfer'){
      writes.push({op:command,...args});
      return {owner:args.accessOnly?'desktop':'device',revision:1,changed:true};
     }
     if(command!=='device_request')return before(command,args);
     const q=args.request;
     if(q.op==='hello')return {ok:true,result:{protocol:3,device_id:device,max_accounts:32,max_message:32000,
       capabilities:{account_registry:true,query_runtime:true,dual_card_layout:true,card_layout_v3:true,
        account_display_privacy:true,deferred_bundle_activation:true,credential_backup:true,credential_reclaim:true,
        extended_providers:mode!=='legacy',quota_snapshots:true,large_card_layout:true,card_date_time_colon:true}}};
     if(q.op==='account.list')return {ok:true,result:{accounts:[]}};
     if(['account.put','record.put','candidate.activate','cards.put','snapshot.put'].includes(q.op)){
      writes.push(q);
      return {ok:true,result:q.op==='snapshot.put'?{source:'desktop_snapshot',queried_at:q.value.queried_at}:{revision:1}};
     }
     throw Error('Unexpected synthetic request '+q.op);
    };
    const sync=mountSync({path:()=> 'synthetic-path',snapshots:()=>selection,merge:async()=>{},
      work:async f=>f(),message:()=>{},resolveConflict:async()=> 'skip'});
    const start=report.length;
    await sync.pushAll();
    results.push({mode,writes,prompts,report:report.slice(start).at(-1),accounts:selection.map(s=>({id:s.metadata.id,provider:s.metadata.provider}))});
   }
  } finally {window.__TAURI_INTERNALS__.invoke=before;window.confirm=confirm;}
  return results;
 });
 for(const {mode,writes,prompts,report,accounts} of batches){
  assert.ok(!JSON.stringify({writes,prompts,report}).includes('synthetic-refresh'),mode);
  if(['excluded','cancel','legacy'].includes(mode)){
   assert.equal(writes.length,0,mode);
   if(mode==='cancel')assert.equal(prompts.length,1);
   if(mode==='excluded')assert.ok(report.items.every(i=>i.status==='skipped'));
   if(mode==='legacy')assert.ok(report.items.every(i=>i.status==='failed'));
   continue;
  }
  assert.equal(prompts.length,1);
  assert.match(prompts[0],new RegExp('synthetic-board-'+mode));
  assert.equal(report.items.length,11);
  assert.ok(report.items.every(i=>i.status==='success'),JSON.stringify(report.items.filter(i=>i.status!=='success')));
  if(mode==='accepted'){assert.match(prompts[0],/GitHub/);assert.match(prompts[0],/续期/);}
  for (const {id,provider} of accounts) {
   const calls=writes.filter(q=>q.id===id||q.account===id);
   const expected=mode==='snapshot'?['account.put','record.put','candidate.activate','cards.put','snapshot.put']:
    ['account.put','record.put','credential_transfer','candidate.activate','cards.put'];
   assert.deepEqual(calls.map(q=>q.op),expected,provider);
   const bundle=calls[1].value;
   assert.ok(bundle.hosts.length>=1&&bundle.hosts.length<=8);
   assert.ok(Buffer.byteLength(bundle.script)<=8192);
   const activation=calls.find(q=>q.op==='candidate.activate');
   assert.equal(activation.auth_revision,mode==='snapshot'?0:1);
   if(mode==='snapshot'){
    assert.equal(bundle.snapshot_only,true);
    assert.equal(calls.at(-1).value.data.metrics[0].value,42);
   }else{
    if(provider==='kiro')assert.ok(bundle.hosts.includes('oidc.ap-southeast-1.amazonaws.com'));
    assert.equal(calls[2].approvalVersion,'a'.repeat(64));
    assert.equal(calls[2].deviceId,'synthetic-board-accepted');
    const renewable=['kiro','grok','codebuddy','codebuddy-cn','workbuddy'].includes(provider);
    assert.equal(calls[2].accessOnly,!renewable,provider);
    assert.equal(report.items.find(i=>i.id===id).owner,renewable?'device':'desktop');
   }
  }
 }
 assert.deepEqual(errors,[]);console.log('PASS eleven provider imports, login cancellation, scheduled desktop reads, opt-in delivery, confirmed handoff, access-only copies, snapshots and incompatible firmware checks.');
}finally{await browser.close();await server.close();}
