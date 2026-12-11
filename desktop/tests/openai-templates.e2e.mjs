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
    localStorage.setItem('aqm.account-drafts', JSON.stringify({acc_openai_fixture:{
      script:'-- synthetic only', status:'UTC 本月，含今日未完成数据', source:'desktop_live', queryState:'success', queriedAt:1800000000,
      metrics:[{tag:'cost.USD',value:3,unit:'USD'}, {tag:'completions.input',value:10,unit:'tokens'},
        {tag:'completions.output',value:4,unit:'tokens'}, {tag:'completions.requests',value:1,unit:'次'}],
    }}));
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  for (const variant of ['narrow', 'wide', 'wide-column', 'detail']) {
    await page.locator('[data-page="templates"]').click();
    await page.locator('[data-template-provider="openai-usage"]').click();
    assert.equal(await page.locator('article[data-template^="builtin-openai-usage-balance"], #templates option[value^="builtin-openai-usage-balance"]').count(), 0);
    await page.locator('#template-bindable').check();
    assert.equal(await page.locator('#studio-templates article').count(), 4);
    const article = page.locator(`article[data-template="builtin-openai-usage-${variant}"]`);
    assert.match(await article.textContent(), /示例数据/);
    await article.getByRole('button',{name:'应用到账号'}).click();
    const dialog = page.getByRole('dialog',{name:'应用到账号'});
    assert.match(await dialog.textContent(), /组织测试/);
    await dialog.getByRole('button',{name:'应用到账号',exact:true}).click();
    await dialog.waitFor({state:'hidden'});
    const saved = await page.evaluate(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).acc_openai_fixture);
    assert.equal(saved.autoLayout,false);
    assert.ok(saved.layout.widgets.some(w => w.binding && ['aqm:openai:cost','cost.USD','completions.input'].includes(w.metric_tag)));
    assert.ok(!saved.layout.widgets.some(w => w.text === 'API 余额' || w.metric_tag === 'balance.available'));
    assert.equal(saved.metrics.some(m => m.tag === 'balance.available'),false);
  }
  assert.deepEqual(errors, []);
  console.log('PASS OpenAI template library: all 4 templates bind to reported data, legacy balance templates are unavailable');
} finally {
  await browser.close();
  await server.close();
}
