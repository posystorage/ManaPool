import assert from 'node:assert/strict';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage();
  page.setDefaultTimeout(5000);
  await page.addInitScript(() => localStorage.setItem('aqm.accounts', JSON.stringify([
    { id: 'fixture_a', provider: 'codex', account_name: 'Alice', remark: '', enabled: true },
    { id: 'fixture_b', provider: 'codex', account_name: 'Bob', remark: '', enabled: true },
    { id: 'fixture_c', provider: 'trae', account_name: 'Trae', remark: '', enabled: true },
    { id: 'fixture_d', provider: 'copilot', account_name: 'Copilot', remark: '', enabled: true },
    { id: 'fixture_e', provider: 'openai-usage', account_name: 'OpenAI', remark: '', enabled: true },
  ])));
  await page.goto(`http://127.0.0.1:${server.httpServer.address().port}`);
  await page.locator('#app:not([inert])').waitFor();
  await page.locator('[data-account-id="fixture_a"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  const name = page.locator('#account-name');
  const save = page.locator('#save-account');
  await name.fill(' Alice ');
  assert(await save.isDisabled());
  await name.fill('Edited Alice');
  const mode = page.locator('#deployment-mode');
  const deploy = page.locator('#account-deploy-enabled');
  const choices = () => mode.locator('option').evaluateAll(options => options.map(o => o.value));
  assert.deepEqual(await choices(), ['direct','access','snapshot']);
  assert.equal(await mode.inputValue(), 'direct');
  assert(await page.locator('#v-interval').isVisible());
  await mode.selectOption('snapshot');
  await page.locator('#app:not([inert])').waitFor();
  assert.equal(await page.evaluate(() => JSON.parse(localStorage.getItem('aqm.account-drafts')).fixture_a.delivery), 'snapshot');
  assert(await page.locator('#v-interval').isHidden());
  assert(await page.locator('#profile-desktop-refresh #account-refresh-mode').isVisible());
  assert.match(await page.locator('#deployment-note').innerText(), /不会独立查询/);
  assert(await page.locator('#push-current-account').isDisabled());
  await page.locator('[data-page="accounts"]').click();
  const badges = page.locator('#accounts [data-account="fixture_c"] .account-list-badges span');
  assert.deepEqual(await badges.allTextContents(), ['未选下发', '令牌失效后重新授权']);
  assert.match(await page.locator('#accounts [data-account="fixture_a"]').innerText(), /额度快照/);
  assert.match(await page.locator('#push-accounts').innerText(), /2 个账号/);
  for (const [id, expected, defaultMode] of [
    ['fixture_c', ['access','snapshot'], 'access'],
    ['fixture_d', ['access','snapshot'], 'snapshot'],
    ['fixture_e', ['direct','snapshot'], 'direct'],
  ]) {
    await page.locator(`#accounts [data-account="${id}"]`).click();
    assert.deepEqual(await choices(), expected);
    assert.equal(await mode.inputValue(), defaultMode);
    assert(!await deploy.isChecked());
    assert(await deploy.isEnabled());
    await page.locator('[data-account-tab="settings"]').click();
    assert(await page.locator('#v-interval').isHidden());
    await page.locator('[data-page="accounts"]').click();
  }
  await page.locator('#accounts [data-account="fixture_b"]').click();
  await page.locator('[data-page="accounts"]').click();
  await page.locator('#accounts [data-account="fixture_a"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await name.inputValue(), 'Edited Alice');
  assert.equal(await mode.inputValue(), 'snapshot');
  await page.locator('#cancel-account-edit').click();
  assert.equal(await name.inputValue(), 'Alice');
  assert(await save.isDisabled());
  await page.locator('[data-page="settings"]').click();
  const globalSave = page.locator('#desktop-refresh-save');
  const globalCancel = page.locator('#desktop-refresh-cancel');
  const globalSeconds = page.locator('#desktop-refresh-seconds');
  assert(await globalSave.isDisabled());
  await globalSeconds.fill('60');
  assert(await globalSave.isEnabled());
  await globalCancel.click();
  assert.equal(await globalSeconds.inputValue(), '300');
  assert(await globalSave.isDisabled());
  const ownSave = page.locator('#account-refresh-save');
  assert(await ownSave.isDisabled());
  await page.locator('#account-refresh-mode').selectOption('off');
  assert(await ownSave.isEnabled());
  await page.locator('#account-refresh-cancel').click();
  assert(await ownSave.isDisabled());
  await page.locator('[data-settings-open="logs"]').click();
  await page.locator('#diagnostics-account').selectOption('fixture_b');
  await page.locator('#diagnostics-open-account').click();
  assert.equal(await page.locator('#title').textContent(), 'Bob');
  console.log('PASS: synthetic account, settings and diagnostics entry points');
} finally {
  await browser.close();
  await server.close();
}
