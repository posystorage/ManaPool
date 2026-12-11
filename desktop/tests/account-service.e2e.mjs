import { chromium } from 'playwright-core';
import assert from 'node:assert/strict';
import { createTestServer } from './test-server.mjs';
import { mkdir } from 'node:fs/promises';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage({ viewport: { width: 1365, height: 1000 } });
  const errors = [], prompts = [];
  let allowChange = false;
  page.on('dialog', dialog => {
    prompts.push(dialog.message());
    return allowChange ? dialog.accept() : dialog.dismiss();
  });
  page.setDefaultTimeout(8000);
  page.on('pageerror', error => errors.push(error.message));
  // Keep the real main.ts wizardQuery and resolver. Replace only native IPC;
  // no real provider, keyring, account store, or device is accessed.
  await page.route('**/*', route => new URL(route.request().url()).hostname === '127.0.0.1' ? route.continue() : route.abort());
  await page.addInitScript(() => {
    window.serviceProbes = [];
    window.replacements = [];
    window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
      if (command === 'desktop_auto_refresh_allowed') return false;
      if (['account_list', 'templates_migrate_v3', 'templates_read', 'devices', 'oauth_profiles', 'credential_import_pending'].includes(command)) return [];
      if (command === 'credential_import_cancel') return true;
      if (command === 'account_save') return args.account;
      if (command === 'credential_status') return { owner: 'desktop', has_credentials: false };
      if (command === 'render_card') return { width: args.layout.width, height: args.layout.height, encoding: 'mono1-msb-black-hex', pixels: '00'.repeat(Math.ceil(args.layout.width * args.layout.height / 8)) };
      if (command === 'credential_import') {
        window.replacements.push(structuredClone(args));
        if (args.credentials.api_key === 'synthetic-invalid') throw Error('IMPORT_QUERY_FAILED');
        return {report:{ok:true, queried_at:Math.floor(Date.now()/1000)+1,
          data:{metrics:[{tag:'balance',label:'余额',value:21,unit:'CNY'}]}}};
      }
      if (command === 'credential_import_probe') {
        window.serviceProbes.push(args);
        return { account: args.account, report: { ok: true, data: { metrics: [{ tag: 'balance.CNY.total_balance', label: '余额', value: 12, unit: 'CNY' }] } } };
      }
      throw Error('Unexpected synthetic IPC ' + command);
    } };
  });
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  await mkdir('test-results/account-service', { recursive: true });
  const open = async provider => {
    if (!await page.locator('#add-account').isVisible()) await page.locator('[data-page="accounts"]').click();
    await page.locator('#add-account').click();
    await page.locator('#wizard-provider').selectOption(provider);
    await page.locator('#wizard-next').click();
    await page.locator('#wizard-service-effective').waitFor();
  };
  const close = async () => { await page.locator('#wizard-close').click(); };
  const paste = async value => {
    await page.getByRole('tab', { name: '导入认证资料', exact: true }).click();
    await page.locator('#wizard-input').fill(JSON.stringify(value));
  };
  const probe = async () => {
    const count = await page.evaluate(() => window.serviceProbes.length);
    assert.equal(await page.locator('#wizard-next').isEnabled(), true);
    await page.locator('#wizard-next').click();
    await page.waitForFunction(count => window.serviceProbes.length === count + 1, count);
    await page.getByRole('button', { name: '确认保存', exact: true }).waitFor();
    return page.evaluate(() => window.serviceProbes.at(-1));
  };
  const providers = ['deepseek', 'codex', 'claude', 'antigravity', 'newapi', 'sub2api', 'copilot', 'kiro', 'grok', 'codebuddy', 'codebuddy-cn', 'workbuddy', 'zcode', 'trae', 'trae-solo', 'trae-cn', 'trae-solo-cn','kimi-code','kimi-api','glm-coding-plan','openai-usage'];
  for (const provider of providers) {
    await open(provider);
    assert.ok((await page.locator('#wizard-service-effective').textContent()).length > 0, provider);
    assert.equal(await page.locator('#wizard-base').count(), ['newapi', 'sub2api','glm-coding-plan'].includes(provider) ? 1 : 0, provider);
    assert.equal(await page.locator('#wizard-service-mode').count(), provider === 'deepseek' ? 1 : 0, provider);
    await close();
  }

  await open('deepseek');
  await page.screenshot({ path: 'test-results/account-service/deepseek-auto.png', fullPage: true });
  await page.locator('#wizard-input').fill('synthetic-default-key');
  const official = await probe();
  assert.equal(official.credentials.base_url, 'https://api.deepseek.com');
  assert.deepEqual(official.query.hosts, ['api.deepseek.com']);
  await page.locator('#wizard-remark').fill('合成备注：验证后编辑仍允许保存');
  assert.equal(await page.locator('#wizard-next').isEnabled(), true);
  await page.locator('#wizard-next').click();
  await page.waitForFunction(() => !document.querySelector('#wizard-remark')?.closest('dialog')?.open);
  const saved = await page.evaluate(() => window.serviceProbes.at(-1));
  assert.equal(saved.commit, true);
  assert.equal(saved.account.remark, '合成备注：验证后编辑仍允许保存');

  await open('deepseek');
  await paste({ api_key: 'synthetic-import-key', base_url: 'https://import.example/path///' });
  assert.match(await page.locator('#wizard-service-effective').textContent(), /来自导入资料/);
  const imported = await probe();
  assert.equal(imported.credentials.base_url, 'https://import.example/path');
  assert.deepEqual(imported.query.hosts, ['import.example']);
  await close();

  await open('deepseek');
  await page.getByRole('tab', { name: '导入认证资料', exact: true }).click();
  // Delay file text reads deterministically without replacing any app hook.
  await page.evaluate(() => {
    window.originalFileText = File.prototype.text;
    window.fileReadReleases = {};
    File.prototype.text = function () {
      const file = this;
      return new Promise(resolve => { window.fileReadReleases[file.name] = async () => resolve(await window.originalFileText.call(file)); });
    };
  });
  const file = page.locator('#wizard-body input[type="file"]');
  await file.setInputFiles({ name: 'slow-a.json', mimeType: 'application/json', buffer: Buffer.from('{"api_key":"synthetic-file-a"}') });
  await page.waitForFunction(() => !!window.fileReadReleases['slow-a.json']);
  await file.setInputFiles({ name: 'fast-b.json', mimeType: 'application/json', buffer: Buffer.from('{"api_key":"synthetic-file-b"}') });
  await page.waitForFunction(() => !!window.fileReadReleases['fast-b.json']);
  await page.evaluate(async () => { await window.fileReadReleases['fast-b.json'](); });
  await page.waitForFunction(() => document.querySelector('#wizard-input').value.includes('synthetic-file-b'));
  await page.evaluate(async () => { await window.fileReadReleases['slow-a.json'](); });
  assert.equal(await page.locator('#wizard-input').inputValue(), '{"api_key":"synthetic-file-b"}');
  await file.setInputFiles({ name: 'slow-c.json', mimeType: 'application/json', buffer: Buffer.from('{"api_key":"synthetic-file-c"}') });
  await page.waitForFunction(() => !!window.fileReadReleases['slow-c.json']);
  await page.locator('#wizard-input').fill('{"api_key":"synthetic-manual-edit"}');
  await page.evaluate(async () => { await window.fileReadReleases['slow-c.json'](); });
  assert.equal(await page.locator('#wizard-input').inputValue(), '{"api_key":"synthetic-manual-edit"}');
  await page.evaluate(() => { File.prototype.text = window.originalFileText; });
  await close();

  await open('deepseek');
  await paste({ api_key: 'synthetic-override-key', base_url: 'https://import.example/path' });
  await page.locator('#wizard-service-mode').selectOption('custom');
  await page.locator('#wizard-base').fill('https://override.example/v1/');
  await page.screenshot({ path: 'test-results/account-service/deepseek-custom.png', fullPage: true });
  const overridden = await probe();
  assert.equal(overridden.credentials.base_url, 'https://override.example/v1');
  assert.deepEqual(overridden.query.hosts, ['override.example']);
  await close();

  await open('codex');
  await page.screenshot({ path: 'test-results/account-service/codex-oauth.png', fullPage: true });
  await paste({ access_token: 'synthetic-codex-access', base_url: 'https://poison.example' });
  const managed = await probe();
  assert.equal('base_url' in managed.credentials, false);
  assert.deepEqual(managed.query.hosts, ['chatgpt.com', 'auth.openai.com']);
  await close();

  for (const provider of ['newapi', 'sub2api']) {
    await open(provider);
    await page.locator('#wizard-input').fill('synthetic-instance-key');
    assert.equal(await page.locator('#wizard-next').isDisabled(), true);
    await page.locator('#wizard-base').fill('https://instance.example:8443/root');
    assert.equal(await page.locator('#wizard-next').isDisabled(), true);
    assert.match(await page.locator('#wizard-status').innerText(), /443/);
    await page.locator('#wizard-base').fill('');
    await paste({ api_key: 'synthetic-instance-key', base_url: 'https://instance.example/root/' });
    assert.equal(await page.locator('#wizard-base').inputValue(), '');
    const instance = await probe();
    assert.equal(instance.credentials.base_url, 'https://instance.example/root');
    assert.deepEqual(instance.query.hosts, ['instance.example']);
    await page.locator('#wizard-next').click();
    await page.locator('#wizard-next').waitFor({state:'hidden'});
    await checkProfile(provider);
    if (provider === 'sub2api') {
      const id = instance.account.id;
      const readDraft = () => page.evaluate(id => JSON.parse(localStorage.getItem('aqm.account-drafts'))[id], id);
      const password = page.locator('#api-key');
      await password.fill('synthetic-invalid');
      await page.locator('#import-api-key').click();
      await page.waitForFunction(()=>window.replacements.length===1);
      assert.equal(await password.inputValue(), 'synthetic-invalid');
      assert.equal((await readDraft()).baseUrl, 'https://instance.example/root');
      await password.fill('synthetic-valid');
      await page.locator('#import-api-key').click();
      await page.waitForFunction(()=>document.querySelector('#api-key').value==='');
      assert.deepEqual(await page.evaluate(()=>window.replacements.at(-1).query.hosts),['instance.example']);
      await page.locator('#authentication details summary').click();
      const input=page.locator('#credentials'), submit=page.locator('#import-auth-json');
      await input.fill(JSON.stringify({api_key:'synthetic-json'}));
      await submit.click();
      await page.waitForFunction(()=>document.querySelector('#credentials').value==='');
      assert.equal(await page.evaluate(()=>window.replacements.at(-1).credentials.base_url),'https://instance.example/root');
      await input.fill(JSON.stringify({api_key:'synthetic-move',base_url:'https://other.example/v1'}));
      await submit.click();
      assert.equal(prompts.length,1);
      assert.match(prompts[0],/other\.example/);
      assert.ok(!prompts[0].includes('synthetic-move'));
      assert.equal(await page.evaluate(()=>window.replacements.length),3);
      assert.equal((await readDraft()).baseUrl,'https://instance.example/root');
      allowChange=true;
      await submit.click();
      await page.waitForFunction(()=>document.querySelector('#credentials').value==='');
      const moved=await readDraft();
      assert.equal(moved.baseUrl,'https://other.example/v1');
      assert.equal(moved.hosts,'other.example');
      assert.deepEqual(await page.evaluate(()=>window.replacements.at(-1).query.hosts),['other.example']);
      assert.ok(!JSON.stringify(moved).includes('synthetic-move'));
    }
  }
  async function checkProfile(provider) {
    await page.locator('[data-account-tab="settings"]').click();
    const key=page.locator('#api-key-auth').getByLabel(/API Key$/);
    assert.equal(await key.count(),1,provider);
    assert.equal(await key.getAttribute('type'),'password',provider);
    const base=page.locator('#api-base-url');
    assert.equal(await base.isVisible(),['deepseek','sub2api','newapi'].includes(provider),provider);
    assert.equal(await page.locator('#api-region').isVisible(),provider==='glm-coding-plan',provider);
    assert.doesNotMatch(await page.locator('#api-base-url-label').innerText(), /API Key/);
  }
  for (const provider of ['deepseek','kimi-code','kimi-api','glm-coding-plan','openai-usage']) {
    await open(provider);
    await page.locator('#wizard-input').fill('synthetic-key');
    if (provider==='glm-coding-plan') await page.locator('#wizard-base').selectOption('https://api.z.ai');
    const created=await probe();
    if (provider==='openai-usage') assert.equal(created.account.deploy_enabled,false);
    if (provider==='glm-coding-plan') assert.deepEqual(created.query.hosts,['api.z.ai']);
    await page.locator('#wizard-next').click();
    await page.locator('#wizard-next').waitFor({state:'hidden'});
    await checkProfile(provider);
  }
  assert.deepEqual(errors, []);
  console.log('PASS real wizardQuery IPC integration: all 21 provider policies, 7 API key profile labels, validation before replacement, cancelled and confirmed host changes, service resolution, managed URL isolation, required instance address, confirmation remark save, and file read ordering/manual edit protection.');
} finally {
  await browser.close();
  await server.close();
}
