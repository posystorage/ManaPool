import test from 'node:test';
import assert from 'node:assert/strict';
import { defaultRefresh } from '../src/refresh.ts';
import { accountRefreshSummary, updateAccountRefresh, exportRefreshPreferences, validDesktopInterval } from '../src/settings-model.ts';
test('inactive custom input cannot block follow or off and saved interval survives mode changes', () => {
  const initial = updateAccountRefresh(defaultRefresh(), 'a', 'custom', 60);
  const off = updateAccountRefresh(initial, 'a', 'off', NaN);
  assert.equal(off.accounts.a.seconds, 60);
  assert.equal(updateAccountRefresh(off, 'a', 'follow', -1).accounts.a.seconds, 60);
  assert.throws(() => updateAccountRefresh(initial, 'a', 'custom', 29));
  assert.equal(initial.accounts.a.mode, 'custom');
  for (const n of [30, 1800]) assert.equal(validDesktopInterval(n), true);
  for (const n of [29, 1801, 30.5, NaN]) assert.equal(validDesktopInterval(n), false);
});
test('effective state explains global and account pauses and preference export excludes extra data', () => {
  const s = updateAccountRefresh(defaultRefresh(), 'a', 'custom', 60);
  assert.match(accountRefreshSummary(s, 'a', true), /此账号：1 分钟/);
  assert.match(accountRefreshSummary(s, 'a', false), /账号已停用/);
  s.enabled = false;
  assert.match(accountRefreshSummary(s, 'a', true), /总开关已关闭/);
  const exported = exportRefreshPreferences(Object.assign(s, { token: 'secret', pairing_key: 'secret' }));
  assert.equal(JSON.stringify(exported).includes('secret'), false);
});
