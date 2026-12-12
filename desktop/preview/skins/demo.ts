import '../../src/style.css';
import { renderDesktopView } from '../../src/desktop-view';
import { renderDashboard } from '../../src/dashboard';
import { renderAccountList } from '../../src/account-list';
import type { Account, Draft } from '../../src/accounts';
import { brandName } from '../../src/overview';
import { appVersion } from '../../src/app-version';
import { skins, applySkin, mountSkinChooser, resolveSkin, type Skin } from '../../src/skins/themes';
import { icon, terminal } from '../../src/skins/icons';
import { artwork } from '../../src/skins/art';
import '../../src/skins/palette.css';
import '../../src/skins/shell.css';
import '../../src/skins/surfaces.css';
import '../../src/skins/chooser.css';
import './preview.css';
import './settings.css';

const $ = <T extends HTMLElement = HTMLElement>(selector: string, root: ParentNode = document) => root.querySelector<T>(selector)!;
const all = (selector: string, root: ParentNode = document) => Array.from(root.querySelectorAll<HTMLElement>(selector));
const root = $('#app');
renderDesktopView(root);
const dashboard = $('[data-page-view="dashboard"]');
const nav = $('.studio-navigation');
all('button[data-page]',nav).forEach(button=>{
  const name=button.textContent!.trim();
  button.title ||= name;
  if (!button.hasAttribute('aria-label')) button.setAttribute('aria-label',name);
});
const header = $('header');
const deck = $('#dashboard-cards');
const settings = $('[data-page-view="settings"]');
const views = ['dashboard','accounts','templates','devices','settings'] as const;
type View = typeof views[number];
let view: View = 'dashboard';
const history: View[] = [];
const dialog = document.createElement('dialog');
dialog.className = 'preview-dialog';
document.body.append(dialog);

const examples = [
  ['deepseek', '工作室 API', ''], ['antigravity', 'orbit@example.com', 'PRO'],
  ['codex', 'dev@example.com', 'PRO100'], ['claude', 'studio@example.com', 'MAX'],
  ['kimi-code', '研发团队', 'PRO'], ['copilot', 'mira-labs', 'PRO'],
] as const;
const accounts: Account[] = examples.map(([provider, account_name], i) => ({
  id:'demo_' + i, account_name, provider, remark:'', enabled:true, deploy_enabled: i < 4,
}));
const quota = (tag: string, label: string, value: number, minutes?: number, pool?: string) => ({
  tag, label, value, unit:'%', remaining_percent:value, pool,
  window: tag.endsWith('5h') ? '5h' : tag.endsWith('weekly') || tag.endsWith('week') ? 'week' : undefined,
  reset_at: minutes ? Math.ceil(Date.now()/1000) + minutes * 60 : undefined,
});
const metrics = [
  ['total_balance','granted_balance','topped_up_balance'].map((k,i) => ({
    tag:'balance.CNY.'+k, label:k, value:[128.64,32.16,96.48][i], unit:'CNY',
  })),
  ['gemini-5h','gemini-weekly','3p-5h','3p-weekly'].map((k,i) =>
    quota('quota.'+k, k,[91.2,48.8,100,50][i],[147,2868,212,6360][i],k)),
  [quota('general.5h','5 小时',82,193),quota('general.week','本周',36,3130)],
  [quota('five_hour','5 小时',68,85),quota('seven_day','本周',9,1860)],
  [
    quota('usage','订阅额度',61,23598), quota('window.18000','5 小时额度',84,128),
    quota('window.86400','1 天额度',42,918), quota('window.604800','每周额度',76,5238),
  ],
  [quota('chat','对话请求',96),quota('premium_interactions','高级请求',73,5280)],
];
const drafts = Object.fromEntries(accounts.map((a,i) => [a.id, {
  metrics:metrics[i], queryState:'success', source:[1,3].includes(i)?'device':'desktop_live',
  queriedAt: Math.floor(Date.now()/1000) - i * 6, subscription:{plan:examples[i][2]}, status:'ok',
}])) as Record<string,Draft>;
const provider = (i:number) => accounts[i].provider;
function titleFor(i:number) {
  return brandName(provider(i));
}
const deviceName = 'ManaPool S3';
const label = (title:string, help:string) => `<div class="view-title"><h1>${title}</h1><p>${help}</p></div>`;
$('.studio-breadcrumb').innerHTML = `<button type="button" id="back" title="返回上一页" aria-label="返回上一页">${icon('next')}</button><span>工作区</span><span class="slash">/</span><strong id="current-page"></strong>`;
$('#back').onclick = () => navigate(history.pop() ?? 'dashboard', false);
$('#board').onclick = () => navigate('devices');
$('#board').setAttribute('aria-label','LAN 已连接');
header.insertAdjacentHTML('beforeend', '<div class="demo-label">示例数据</div>');
$('#board').dataset.connected = 'true';
$('#board-status').textContent = 'LAN 已连接';
$('#appearance').onclick = () => navigate('settings');
const viewName = (page: View) => $(`[data-page="${page}"]`, nav).textContent!.trim();
const head = $('.studio-pagehead',dashboard);
const refreshButton = $<HTMLButtonElement>('#dashboard-refresh');
const addButton = $<HTMLButtonElement>('#dashboard-add');
addButton.hidden = false;
$('#dashboard-meta').innerHTML = '6 个账号 · 最近更新 <time></time>';

function showDialog(title:string, body:string) {
  dialog.innerHTML = `<div class="dialog-head"><h2>${title}</h2><button type="button" aria-label="关闭">${icon('close')}</button></div>${body}`;
  $('button',dialog).onclick = ()=>dialog.close();
  if (!dialog.open) dialog.showModal();
}
dialog.onclick = event => {
  if (event.target !== dialog) return;
  const box=dialog.getBoundingClientRect();
  if(event.clientX<box.left || event.clientX>box.right || event.clientY<box.top || event.clientY>box.bottom) dialog.close();
};
function openAccount(id: string) {
  const i = accounts.findIndex(a=>a.id===id);
  const card = deck.children[i];
  showDialog(titleFor(i),`<div class="account-dialog"><p>${accounts[i].account_name}</p>
    ${$('.dashboard-metrics',card).outerHTML}<p>${$('.dashboard-updated',card).title}</p></div>`);
}
function addDemo() {
  showDialog('添加账号',`<p>这是外观预览，所有账号均为示例。请在正式应用中添加或授权账号。</p>
    <div class="provider-list">${accounts.map((a,i)=>`<span>${icon(a.provider)}${titleFor(i)}</span>`).join('')}</div>`);
}
addButton.onclick=addDemo;
function drawDashboard(refreshed = false) {
  const now = Math.floor(Date.now() / 1000);
  if (refreshed) for (const draft of Object.values(drafts)) draft.queriedAt = now;
  renderDashboard(deck,accounts,drafts,{openAccount});
  $('time',head).textContent = new Date(now * 1000).toTimeString().slice(0,5);
}
drawDashboard();
refreshButton.onclick = () => {
  refreshButton.disabled = true;
  refreshButton.setAttribute('aria-busy', 'true');
  $('span',refreshButton).textContent='刷新中…';
  setTimeout(()=>{
    drawDashboard(true);
    refreshButton.disabled = false;
    refreshButton.setAttribute('aria-busy', 'false');
    $('span',refreshButton).textContent='刷新全部额度';
  },550);
};

settings.innerHTML=`<div class="page-top">${label('设置与诊断','外观设置仅影响上位机界面，设备屏幕保持黑白显示。')}
    <button class="primary" id="return">返回总览 ${icon('next')}</button></div>
  <section class="skin-pane"><div class="pane-head"><h2>界面皮肤</h2><span id="selected-skin" aria-live="polite"></span></div>
    <div id="skin-picker"></div>
    <label class="preference"><span><strong>总览背景图案</strong><small>关闭后保留主题颜色和卡片样式</small></span><input type="checkbox" role="switch" id="art-toggle" checked></label>
    <label class="preference"><span><strong>紧凑布局</strong><small>缩小卡片间距，在小窗口中显示更多内容</small></span><input type="checkbox" role="switch" id="compact-toggle"></label>
  </section>
  <div class="help">按数字键 1 – 6 快速比较皮肤，预览不会修改应用设置。</div>`;
$('#return').onclick=()=>navigate('dashboard');
$<HTMLInputElement>('#art-toggle').onchange=e=>root.classList.toggle('no-art',!(e.target as HTMLInputElement).checked);
$<HTMLInputElement>('#compact-toggle').onchange=e=>root.classList.toggle('compact',(e.target as HTMLInputElement).checked);
const markSelected = mountSkinChooser($('#skin-picker'), setSkin);
const quick = all('[data-choice]',header);
quick.forEach((button,i)=>button.onclick=()=>setSkin(skins[i].id));
let active: Skin = 'tide';
function setSkin(id: Skin) {
  const skin=applySkin(id);
  active=skin.id;
  $('.art',dashboard).innerHTML=artwork(skin.id,'hero');
  $('#appearance span').textContent=skin.name;
  $('#selected-skin').textContent=`${skin.name} · ${skin.dark?'深色':'浅色'}`;
  quick.forEach(button=>button.setAttribute('aria-pressed',String(button.dataset.choice===active)));
  markSelected(active);
  document.title=`ManaPool · ${skin.name} · 皮肤预览`;
  updateHash();
}

const accountView=$('[data-page-view="accounts"]');
accountView.innerHTML=`<div class="page-top">${label('账号管理','6 个示例账号 · 6 个数据源')}
  <button class="primary" id="add-demo">${icon('add')}添加账号</button></div>
  <input type="search" placeholder="搜索名称、平台或套餐" id="search-demo" aria-label="搜索账号"><div id="accounts"></div>`;
function drawAccounts() {
  const count=renderAccountList($('#accounts'),accounts,{selected:'',drafts,query:$<HTMLInputElement>('#search-demo').value});
  all('button',$('#accounts')).forEach(button=>{
    const id=button.dataset.account!;
    button.insertAdjacentHTML('beforeend',icon('arrow'));
    button.onclick=()=>openAccount(id);
  });
  if(!count) $('#accounts').textContent='没有匹配的示例账号';
}
$('#search-demo').oninput=drawAccounts;
$('#add-demo').onclick=addDemo;
drawAccounts();
const monoCard=(i:number)=>`<div class="mono-card"><strong>${titleFor(i)}</strong><small>${accounts[i].account_name}</small>
  ${all('.dashboard-metric',deck.children[i]).slice(0,4).map(m=>`<span>${$('.dashboard-metric-label',m).textContent}<b>${$('.dashboard-metric-value',m).textContent}</b></span>`).join('')}</div>`;
$('[data-page-view="templates"]').innerHTML=`<div class="page-top">${label('卡片模板','黑白示意图 · 选择卡片对照桌面样式')}</div>
  <div class="template-grid">${accounts.map((a,i)=>`<button data-sample="${a.id}">${monoCard(i)}<span>${titleFor(i)} ${icon('next')}</span></button>`).join('')}</div>`;
all('[data-sample]').forEach(button=>button.onclick=()=>openAccount(button.dataset.sample!));
$('[data-page-view="devices"]').innerHTML=`<div class="page-top">${label('设备管理','局域网已连接 · 仅展示模拟设备')}</div>
 <section class="board-detail"><div>${terminal}</div><div><h2>${deviceName}</h2>
 <p><i class="led"></i> LAN 已连接</p><p>固件 0.16.1　·　ESP32-S3</p>
 <p>主屏 400 × 300　·　单色反射屏</p></div></section>
 <section class="skin-pane"><div class="pane-head"><h2>设备账号与同步</h2><span>4 个已选账号</span></div>
 <details><summary>同步预检</summary><p>示例设备支持独立查询与额度快照，已选账号未超出设备容量。</p></details>
 <button id="open-accounts">查看账号 ${icon('next')}</button></section>`;
$('#open-accounts').onclick=()=>navigate('accounts');
function updateHash() {
  const hash = active + '/' + view;
  if(location.hash.slice(1)!==hash) location.replace('#'+hash);
}
function navigate(page: View, remember=true) {
  if (remember && view!==page) history.push(view);
  view=page;
  for(const node of all('[data-page-view]')) node.hidden=node.dataset.pageView!==page;
  all('[data-page]',nav).forEach(b=>b.setAttribute('aria-pressed',String(b.dataset.page===page)));
  $('#current-page').textContent=viewName(page);
  $<HTMLButtonElement>('#back').disabled=!history.length;
  $('.workspace').scrollTop=0;
  updateHash();
}
views.forEach(page=>$(`[data-page="${page}"]`,nav).onclick=()=>navigate(page));
$('.sidebar-version').onclick=()=>showDialog('ManaPool '+appVersion,'<p>桌面皮肤预览 · 仅使用示例数据</p><p>按 1 – 6 切换主题，或从「设置与诊断」选择外观。所有操作都在本页完成，不会读取账号或连接设备。</p>');
document.addEventListener('keydown',e=>{
  if (e.ctrlKey || e.altKey || e.metaKey || e.target instanceof HTMLInputElement) return;
  const skin=skins[Number(e.key)-1];
  if (skin) setSkin(skin.id);
});
const [initialSkin,initialView] = location.hash.slice(1).split('/');
setSkin(resolveSkin(initialSkin).id);
navigate(views.find(page=>page===initialView)??'dashboard',false);
