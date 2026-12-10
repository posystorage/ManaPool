import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({channel: process.env.AQM_BROWSER ?? 'msedge', headless: true});
try {
  const page = await browser.newPage({viewport:{width:1365,height:1000}});
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  await page.addInitScript(() => {
    localStorage.setItem('aqm.accounts', JSON.stringify([{id:'acc_openai_fixture',provider:'openai-usage',account_name:'组织测试',remark:'',enabled:true,deploy_enabled:false}]));
    localStorage.setItem('aqm.account-drafts', JSON.stringify({acc_openai_fixture:{metrics:[{tag:'completions.input',value:10,unit:'tokens'}]}}));
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  for (const [id, usage] of [['builtin-openai-usage-balance',false],['builtin-openai-usage-balance-usage',true]]) {
    await page.locator('[data-page="templates"]').click();
    await page.locator('[data-template-provider="openai-usage"]').click();
    const article = page.locator(`article[data-template="${id}"]`);
    assert.match(await article.textContent(),usage ? /余额与用量/ : /仅余额/);
    await article.getByRole('button',{name:'应用到账号'}).click();
    const dialog = page.getByRole('dialog',{name:'应用到账号'});
    assert.match(await dialog.textContent(), /组织测试/);
    await dialog.getByRole('button',{name:'应用到账号',exact:true}).click();
    await dialog.waitFor({state:'hidden'});
    const saved = await page.evaluate(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_openai_fixture);
    assert.equal(saved.autoLayout,false);
    assert.ok(saved.layout.widgets.some(w => w.metric_tag === 'balance.available' && w.binding === 'value_unit'));
    assert.ok(saved.layout.widgets.some(w => w.text === 'API 余额'));
    assert.equal(saved.layout.widgets.some(w => w.metric_tag === 'completions.input'),usage);
    assert.equal(saved.metrics.some(m => m.tag === 'balance.available'),false);
  }
  assert.deepEqual(errors, []);
  console.log('PASS OpenAI template library: both selections apply to synthetic account without inventing a balance');
} finally {
  await browser.close();
  await server.close();
}
