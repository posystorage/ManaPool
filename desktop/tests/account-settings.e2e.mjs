import assert from 'node:assert/strict';
import { chromium } from 'playwright-core';
import { createTestServer } from './test-server.mjs';

const server = await createTestServer();
const browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
try {
  const page = await browser.newPage();
  await page.addInitScript(() => localStorage.setItem('aqm.accounts', JSON.stringify([
    { id: 'fixture_a', provider: 'codex', account_name: 'Alice', remark: '', enabled: true },
    { id: 'fixture_b', provider: 'codex', account_name: 'Bob', remark: '', enabled: true },
    { id: 'fixture_c', provider: 'trae', account_name: 'Trae', remark: '', enabled: true },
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
  await page.locator('[data-page="accounts"]').click();
  const desktopOnlyBadges = page.locator('#accounts [data-account="fixture_c"] .account-list-badges span');
  assert.equal(await desktopOnlyBadges.count(), 1);
  assert.equal(await desktopOnlyBadges.first().textContent(), '仅桌面');
  await page.locator('#accounts [data-account="fixture_b"]').click();
  await page.locator('[data-page="accounts"]').click();
  await page.locator('#accounts [data-account="fixture_a"]').click();
  await page.locator('[data-account-tab="settings"]').click();
  assert.equal(await name.inputValue(), 'Edited Alice');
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
