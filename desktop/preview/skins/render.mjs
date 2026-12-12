import { chromium } from 'playwright-core';
import { pathToFileURL } from 'node:url';
import { resolve } from 'node:path';
import { writeFile } from 'node:fs/promises';
import { strict as assert } from 'node:assert';

const out = resolve(process.argv[2]);
const file = pathToFileURL(resolve(out,'ManaPool-Skins.html')).href;
const ids=['tide','glacier','orbit','dawn','radar','mint'];
const browser=await chromium.launch({channel:process.env.AQM_BROWSER ?? 'msedge',headless:true});
const errors=[];
try {
  const page=await browser.newPage({viewport:{width:1440,height:910},deviceScaleFactor:1.5,reducedMotion:'reduce'});
  page.setDefaultTimeout(4000);
  page.on('pageerror',e=>errors.push(e.message));
  page.on('request',req=>{ if(!req.url().startsWith('file:')) errors.push('External request'); });
  await page.goto(file);
  await page.evaluate(()=>document.fonts.ready);
  const cards=page.locator('.dashboard-card');
  assert.equal(await cards.count(),6);
  const verify = async (id,width) => {
    assert.equal(await page.locator('html').getAttribute('data-skin'),id);
    const overflow=await page.evaluate(()=> {
      const bad=[];
      const nodes=document.querySelectorAll('.dashboard-card, .dashboard-metric-label, .dashboard-provider, .dashboard-metric-value, .dashboard-metric-reset, .view-title, .workspace, header, .studio-navigation');
      for(const el of nodes) if(el.clientWidth && el.scrollWidth>el.clientWidth+2) bad.push(el.className+' '+(el.scrollWidth-el.clientWidth));
      if (document.documentElement.scrollWidth>innerWidth) bad.push('document');
      return bad;
    });
    if(overflow.length) errors.push([id,width,overflow]);
  };
  const shot=async name=>page.screenshot({path:resolve(out,name+'.png'),animations:'disabled'});
  for(const [i,id] of ids.entries()){
    await page.keyboard.press(String(i+1));
    await verify(id,1440);
    await shot(id);
  }
  await page.locator('[data-choice="glacier"]').click();
  await page.locator('[data-page="settings"]').click();
  await page.mouse.move(1,1);
  await shot('settings');
  const pick=page.locator('.skin-chooser button');
  for(const [i,id] of ids.entries()){
    await pick.nth(i).click();
    assert.equal(await pick.nth(i).getAttribute('aria-pressed'),'true');
    assert.equal(await page.locator('html').getAttribute('data-skin'),id);
    if(!i) await shot('settings-dark');
  }
  await page.locator('#art-toggle').uncheck();
  await page.locator('#compact-toggle').check();
  await page.locator('#return').click();
  assert.equal(await page.locator('.art').isVisible(),false);
  await page.locator('#dashboard-refresh').click();
  await page.locator('#dashboard-refresh:enabled').waitFor();
  await page.locator('#dashboard-add').click();
  await page.keyboard.press('Escape');
  for (const card of await cards.all()) {
    await card.click();
    await page.locator('dialog[open]').waitFor();
    await page.keyboard.press('Escape');
  }
  for (const id of ['accounts','templates','devices']) {
    await page.locator('[data-page="'+id+'"]').click();
    await page.locator('[data-page-view="'+id+'"]:visible').waitFor();
    if(id==='accounts'){
      await page.locator('#search-demo').fill('codex');
      assert.equal(await page.locator('#accounts button').count(),1);
      await page.locator('#search-demo').fill('');
    }
  }
  await page.reload();
  assert.equal(await page.locator('html').getAttribute('data-skin'),'mint');
  assert.equal(await page.locator('[data-page-view="devices"]').isVisible(),true);
  await page.locator('[data-page="dashboard"]').click();
  await page.evaluate(()=>document.activeElement.blur());
  await page.mouse.move(0,0);
  for(const [width,height] of [[1280,800],[1024,720],[390,844]]){
    await page.setViewportSize({width,height});
    for(const [i,id] of ids.entries()){
      await page.keyboard.press(String(i+1));
      await verify(id,width);
      if(i===4 && width===1024) await shot('small');
    }
  }
  // Exercise normal motion separately. Static captures use reduced motion.
  await page.setViewportSize({width:1280,height:800});
  await page.emulateMedia({reducedMotion:'no-preference'});
  await page.keyboard.press('5');
  assert.ok(await page.locator('.art .sweep').evaluate(el=>el.getAnimations().length > 0));
  await page.evaluate(()=>Promise.all(document.getAnimations().map(animation=>animation.finished)));
  assert.equal(await page.evaluate(()=>document.getAnimations().length),0);
  assert.equal(await page.evaluate(()=>localStorage.length),0);
  // Render a contact sheet in the browser from the actual dashboard frames.
  const labels=['潮汐','冰川','星环','晨曦','雷达','薄荷'];
  const sheet=await browser.newPage({viewport:{width:1864,height:1940},deviceScaleFactor:1,reducedMotion:'reduce'});
  const css='body{margin:0;background:#e4e8ef;color:#17263a;font-family:"Segoe UI","HarmonyOS Sans SC",sans-serif;display:grid;grid-template-columns:1fr 1fr;gap:14px 20px;padding:0 22px 26px}h2{display:flex;align-items:baseline;gap:14px;font-size:24px;margin:0;height:61px;line-height:61px}small{font-size:18px;font-weight:500;color:#4b5d74;letter-spacing:1px}a{color:inherit;text-decoration:none}img{display:block;width:100%;border-radius:11px;box-shadow:0 2px 10px #2341}@media(max-width:850px){body{grid-template-columns:1fr}}';
  const gallery = '<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>ManaPool · 六款外观</title><style>'+css+'</style><body>' +
    ids.map((id,i)=>`<a href="ManaPool-Skins.html#${id}/dashboard"><h2><small>0${i+1}</small> ${labels[i]} <small>${id.toUpperCase()}</small></h2><img alt="${labels[i]}" src="${id}.png"></a>`).join('')+'</body></html>';
  await writeFile(resolve(out,'comparison.html'),gallery);
  await sheet.goto(pathToFileURL(resolve(out,'comparison.html')).href);
  await sheet.evaluate(()=>Promise.all(Array.from(document.images).map(img=>img.decode())));
  await sheet.screenshot({path:resolve(out,'comparison.png')});
  console.log('Preview checks', JSON.stringify(errors));
  assert.deepEqual(errors,[]);
} finally { await browser.close(); }
