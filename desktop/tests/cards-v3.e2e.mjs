import {spawn} from 'node:child_process';
import {mkdtemp,mkdir,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,resolve} from 'node:path';
import assert from 'node:assert/strict';
import {chromium} from 'playwright-core';
import {recommendedLayout,validateLayout} from '../src/model.ts';

// Every card below is rasterized by the release executable's shared C/LVGL renderer.
// Browser canvas only displays the returned monochrome pixels, never text or bars.
const now=1800000000;
const creditCount=value=>({tag:'reset_credits.available_count',label:'重置卡',value,unit:'次'});
const creditExpiry={tag:'reset_credits.next_expires_at',label:'最早到期',value:1800509400,unit:'timestamp'};
const percent=(tag,label,value,window,pool=tag)=>({tag,label,value,unit:'%',remaining_percent:value,window,pool,reset_at:now+(window==='week'?6*86400+23*3600:4*3600+59*60),status:'ok'});
const summary=[percent('quota.3p-5h','3p-5h',100,'5H','3p-5h'),percent('quota.3p-weekly','3p-weekly',97,'week','3p-weekly'),percent('quota.gemini-5h','gemini-5h',100,'5H','gemini-5h'),percent('quota.gemini-weekly','gemini-weekly',86,'week','gemini-weekly')];
const samples=[
 {name:'DeepSeek · 余额',provider:'deepseek',plan:'',metrics:[{tag:'balance.CNY.total_balance',label:'CNY 总余额',value:4.32,unit:'CNY'},{tag:'balance.CNY.topped_up_balance',label:'CNY 充值余额',value:4,unit:'CNY'},{tag:'balance.CNY.granted_balance',label:'CNY 赠送余额',value:.32,unit:'CNY'}]},
 {name:'Codex · PRO100',provider:'codex',plan:'prolite',metrics:[percent('general.primary_window','通用 5H额度',100,'5H','general'),percent('general.secondary_window','通用 周额度',87,'week','general'),{tag:'reset_credits.available_count',label:'Available reset credits',value:3,unit:'次'}]},
 {name:'Claude · 会话与周额度',provider:'claude',plan:'',metrics:[percent('five_hour','five_hour',42,'five_hour'),percent('seven_day','seven_day',81,'seven_day')]},
 {name:'Antigravity · 四窗口',provider:'antigravity',plan:'g1-pro-tier',metrics:summary},
 {name:'Antigravity · 双周',provider:'antigravity',plan:'free-tier',metrics:summary.filter(m=>m.window==='week')},
 {name:'Antigravity · 实际模型',provider:'antigravity',plan:'g1-pro-tier',metrics:[{tag:'credit.GOOGLE_ONE_AI',label:'GOOGLE_ONE_AI',unit:'credits',value:null,status:'unavailable'},percent('model.claude-sonnet-4-6','Claude Sonnet 4.6 (Thinking)',100,undefined,'claude-sonnet-4-6'),percent('model.gemini-3-pro-high','Gemini 3 Pro (High)',96,undefined,'gemini-3-pro-high')]},
 {name:'Codex · 长邮箱和0%',provider:'codex',plan:'promax',account_name:'very.long.account.name.for.pixel.clipping@example.com',remark:'',metrics:[percent('general.primary_window','通用 5H额度',0,'5H','general'),percent('general.secondary_window','通用 周额度',100,'week','general')]},
 {name:'Antigravity · 尚无可用指标',provider:'antigravity',plan:'unknown-upstream-plan',metrics:[{tag:'credit.GOOGLE_ONE_AI',label:'GOOGLE_ONE_AI',value:null,unit:'credits',status:'unavailable'}]},
];
const profile=await mkdtemp(join(tmpdir(),'aqm-cards-v3-'));
samples.push(
 {name:'Codex · FREE月窗口',provider:'codex',plan:'free',metrics:[{...percent('general.primary_window','月额度',65,'month','general'),period_seconds:2592000}]},
 {name:'Antigravity · FREE月模型池',provider:'antigravity',plan:'free-tier',metrics:[{...percent('quota.gemini-month','Gemini 月额度',35,'month','gemini-month'),period_seconds:2592000}]},
 {name:'New API · 余额',provider:'newapi',plan:'',metrics:[{tag:'balance.USD.total_balance',label:'余额',value:18.25,unit:'USD'}]},
 {name:'Sub2API · 无币种余额',provider:'sub2api',plan:'',metrics:[{tag:'balance.amount.total_balance',label:'余额',value:125,unit:''}]},
 {name:'Codex · 单周与最近到期',provider:'codex',plan:'pro',metrics:[percent('general.primary_window','通用 周额度',79,'week','general'),creditCount(3),creditExpiry]},
 {name:'Codex · 双窗口与最近到期',provider:'codex',plan:'plus',metrics:[percent('general.primary_window','通用 5H额度',53,'5H','general'),percent('general.secondary_window','通用 周额度',79,'week','general'),creditCount(2),creditExpiry]},
 {name:'Codex · 零张重置卡',provider:'codex',plan:'team',metrics:[percent('general.primary_window','通用 周额度',79,'week','general'),creditCount(0),creditExpiry]},
 {name:'Codex · 到期日期未返回',provider:'codex',plan:'prolite',metrics:[percent('general.primary_window','通用 周额度',79,'week','general'),creditCount(3)]},
);
const child=spawn(resolve(process.env.AQM_DESKTOP_EXE ?? 'src-tauri/target/release/manapool.exe'),[],{windowsHide:true,stdio:'pipe',env:{...process.env,AQM_TEST_DISABLE_AUTO_REFRESH:'1',WEBVIEW2_USER_DATA_FOLDER:profile,WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS:'--remote-debugging-port=19229'}});
let browser;
try {
 let endpoint;
 for(let i=0;i<60;i++){
  if(child.exitCode!==null)throw Error('Desktop exited: '+child.exitCode);
  try{const r=await fetch('http://127.0.0.1:19229/json/version');if(r.ok){endpoint=await r.json();break;}}catch{}
  await new Promise(r=>setTimeout(r,500));
 }
 assert(endpoint?.webSocketDebuggerUrl);
 browser=await chromium.connectOverCDP(endpoint.webSocketDebuggerUrl);
 let page;
 for(let i=0;i<40;i++){
  page=browser.contexts().flatMap(c=>c.pages()).find(p=>p.url().includes('tauri.localhost'));
  if(page)break;await new Promise(r=>setTimeout(r,250));
 }
 assert(page);await page.locator('#app:not([inert])').waitFor();
 const cards=[];
 for(const wide of [false,true])for(const sample of samples){
  const layout=recommendedLayout(sample.provider,sample.metrics,wide);validateLayout(layout);
  for(const widget of layout.widgets)if(widget.binding==='date_time')widget.utc_offset_minutes=480;
  assert.equal(layout.schema,'aqm.card/v3');assert(layout.widgets.length<=24);
  const bound=new Set(layout.widgets.map(w=>w.metric_tag).filter(Boolean));
  const expected=sample.metrics.filter(m=>m.value!==null&&m.value!==undefined).map(m=>m.tag);
  if(sample.name.includes('四窗口')||sample.name.includes('双周')||sample.name.includes('实际模型')){
   assert.deepEqual([...bound].sort(),expected.sort(),sample.name+': all actual quota/model fields must remain bound');
   assert.equal(layout.widgets.filter(w=>w.binding==='value_unit').length,expected.length);
  }
  if(sample.name.includes('尚无可用指标'))assert.equal(bound.size,0,'Unavailable credits must not be bound as primary quota');
  if(sample.provider==='deepseek')assert(!layout.widgets.some(w=>w.type==='bar'||w.binding==='reset_in'));
  if(sample.name.includes('实际模型'))assert(!layout.widgets.some(w=>w.metric_tag?.startsWith('credit.')));
  const account={id:'acc_render_fixture',provider:sample.provider,provider_name:sample.provider,account_name:sample.account_name??'sample.account@example.com',remark:sample.remark??'工作账号'};
  const data={account,provider_name:sample.provider,account_name:account.account_name,remark:account.remark,subscription:{plan:sample.plan},metrics:sample.metrics,now};
  const result=await page.evaluate(args=>window.__TAURI_INTERNALS__.invoke('render_card',args),{layout,data});
  if(sample.name.includes('单周')||sample.name.includes('零张')||sample.name.includes('日期未返回'))assert(!layout.widgets.some(w=>w.text?.includes('5小时')||w.text?.includes('5H')),'Weekly-only accounts must not invent a 5H label');
  if(sample.name.includes('零张')){
   const withoutFooter={...layout,widgets:layout.widgets.filter(w=>!w.visible_when_positive)};
   const empty=await page.evaluate(args=>window.__TAURI_INTERNALS__.invoke('render_card',args),{layout:withoutFooter,data});
   assert.equal(result.sha256,empty.sha256,'Zero count must leave no footer pixels');
   const positive={...data,metrics:data.metrics.map(m=>m.tag==='reset_credits.available_count'?{...m,value:2}:m)};
   const shown=await page.evaluate(args=>window.__TAURI_INTERNALS__.invoke('render_card',args),{layout,data:positive});
   assert.notEqual(result.sha256,shown.sha256,'Existing zero-count layout must show footer after count grows');
  }
  if(sample.name.includes('日期未返回')){
   const withoutExpiry={...layout,widgets:layout.widgets.filter(w=>w.binding!=='date_time')};
   const empty=await page.evaluate(args=>window.__TAURI_INTERNALS__.invoke('render_card',args),{layout:withoutExpiry,data});
   assert.equal(result.sha256,empty.sha256,'Missing expiry must not show a dangling prefix');
  }
  const repeated=await page.evaluate(args=>window.__TAURI_INTERNALS__.invoke('render_card',args),{layout,data});
  assert.equal(result.sha256,repeated.sha256);assert.equal(result.width,wide?366:178);assert.equal(result.height,wide?66:138);
  assert(['mono1-msb-black','mono1-msb-black-hex'].includes(result.encoding));assert.match(result.renderer,/lvgl.*shared/);
  const bytes=Buffer.from(result.pixels,result.encoding.endsWith('-hex')?'hex':'base64');
  assert.equal(bytes.length,Math.ceil(result.width*result.height/8));
  assert(bytes.some(byte=>byte!==0),'Card must contain real ink');
  cards.push({name:sample.name+(wide?' · 横卡':''),layout,data,...result});
 }
 await mkdir('test-results/cards-v3',{recursive:true});
 await writeFile('test-results/cards-v3/report.json',JSON.stringify(cards,null,2));
 await page.evaluate(cards=>{
  document.documentElement.style.cssText='background:#e9ece7;overflow:auto';
  document.body.innerHTML='';document.body.style.cssText='margin:24px;font:14px sans-serif;color:#273028;display:grid;grid-template-columns:repeat(2, min-content);gap:24px';
  for(const [index,card] of cards.entries()){
   const section=document.createElement('section');section.id='sample-'+index;
   const label=document.createElement('p');label.textContent=card.name+' / '+card.width+'×'+card.height;section.append(label);
   const canvas=document.createElement('canvas');canvas.width=card.width;canvas.height=card.height;canvas.style.cssText=`display:block;width:${card.width*2}px;height:${card.height*2}px;image-rendering:pixelated;background:white;border:1px solid #a5ada3`;
   const ctx=canvas.getContext('2d'),pixels=ctx.createImageData(card.width,card.height),bytes=card.encoding.endsWith('-hex')?Uint8Array.from(card.pixels.match(/../g),h=>parseInt(h,16)):Uint8Array.from(atob(card.pixels),c=>c.charCodeAt(0));
   for(let i=0;i<card.width*card.height;i++){const color=bytes[i>>3]&(128>>(i%8))?0:255;pixels.data.set([color,color,color,255],i*4);}
   ctx.putImageData(pixels,0,0);section.append(canvas);document.body.append(section);
  }
 },cards);
 for(let i=0;i<cards.length;i++)await page.locator('#sample-'+i+' canvas').screenshot({path:`test-results/cards-v3/card-${i}.png`});
 await page.screenshot({path:'test-results/cards-v3/gallery.png',fullPage:true});
 console.log(`PASS card-v3: ${cards.length} provider/size/edge samples through release shared LVGL; deterministic pixels; saved report and native-pixel gallery`);
}finally{try{if(browser)await browser.close();}finally{child.kill();}}
