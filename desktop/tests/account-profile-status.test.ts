import test from 'node:test';
import assert from 'node:assert/strict';
import { latestRealQuotaTime, querySuccessDraft, type Account, type Draft } from '../src/accounts.ts';
import { profileFieldEqual } from '../src/account-profile.ts';
import { credentialLabel } from '../src/credential-label.ts';
import { providers, supportsDevice, accessOnlyProvider, canRenew } from '../src/model/providers.ts';

test('profile comparisons match the saved normalization', () => {
  assert.equal(profileFieldEqual('account_name', '  Alice ', 'Alice'), true);
  assert.equal(profileFieldEqual('remark', ' ', ''), true);
  assert.equal(profileFieldEqual('hide_name_on_device', false, undefined), true);
  assert.equal(profileFieldEqual('account_name', 'Bob', 'Alice'), false);
});

test('renewal label reflects platform capability and ownership state', () => {
  const account: Account = { id: 'fixture', provider: 'trae', account_name: '', remark: '', enabled: true };
  const desktop = { owner: 'desktop' as const, has_refresh_token: true };
  assert.equal(credentialLabel(account, desktop), '令牌失效后重新授权');
  assert.equal(credentialLabel({ ...account, provider: 'codex' }, desktop), '桌面可尝试续期');
  assert.equal(credentialLabel(account, { state: 'missing' }), '未配置认证');
  assert.equal(credentialLabel({ ...account, provider: 'codex' }, { owner: 'device', device_refresh_bound: false }), '续期归属未确认');
  assert.equal(credentialLabel({ ...account, provider: 'codex' }, { owner: 'transfer_pending' }), '续期移交待确认');
});

test('deployment and device renewal are independent capabilities', () => {
  assert.equal(providers.filter(supportsDevice).length, 21);
  assert.equal(providers.filter(canRenew).length, 8);
  assert.equal(providers.filter(accessOnlyProvider).length, 6);
  for (const provider of providers) {
    const account: Account = { id: provider, provider, account_name: '', remark: '', enabled: true };
    if (canRenew(provider)) assert.equal(credentialLabel(account, {owner:'device',device_refresh_bound:true}), '设备续期');
    if (accessOnlyProvider(provider)) assert.match(credentialLabel(account, {owner:'desktop'})!, /重新授权/);
    assert.equal(credentialLabel(account, { state: 'missing' }), '未配置认证');
    assert.equal(credentialLabel(account, { state: 'unavailable' }), '认证状态不可读');
  }
});

test('real quota timestamp survives replay and uses Unix milliseconds', () => {
  const initial = { source: 'desktop_live', queriedAt: 1700000000 } as Draft;
  assert.equal(latestRealQuotaTime(initial), 1700000000000);
  const replay = querySuccessDraft(initial, { source: 'replay', queriedAt: 1800000000 });
  assert.equal(latestRealQuotaTime(replay), 1700000000000);
  const device = querySuccessDraft(replay, { source: 'device', queriedAt: 1700000010000 });
  assert.equal(latestRealQuotaTime(device), 1700000010000);
  assert.equal(latestRealQuotaTime({ ...device, lastRealQueriedAt: undefined, source: 'replay' }), undefined);
});

test('an older or undated device reading and a replay cannot replace a live quota', () => {
  const live = { source: 'desktop_live', queriedAt: 1800000000, metrics: [{tag:'cost.USD', value:88}] } as Draft;
  for (const queriedAt of [undefined, NaN, 0, 1799990000, 1799990000000]) {
    const result = querySuccessDraft(live, {source:'device', queriedAt, metrics:[]});
    assert.equal(result, live);
  }
  assert.equal(querySuccessDraft(live, {source:'replay', queriedAt:1800000001}), live);
  const fresh = querySuccessDraft(live, {source:'device', queriedAt:1800000001000, metrics:[]});
  assert.equal(fresh.source,'device');
  assert.equal(latestRealQuotaTime(fresh),1800000001000);
  assert.deepEqual(fresh.metrics,[]);
});
