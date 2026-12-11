import test from 'node:test';
import assert from 'node:assert/strict';
import { checkDelivery, exclusionKey, quotaSnapshot } from '../src/delivery.ts';
import { latestRealQuotaTime, querySuccessDraft, type Draft } from '../src/accounts.ts';
import { credentialStatus } from '../src/credential-ownership.ts';
import { deliveryFor } from '../src/model/providers.ts';
import { snapshotSignature, type AccountSnapshot } from '../src/sync-state.ts';
import { deviceDefaultLayout } from '../src/device-card-defaults.ts';

const supplied = {
  layout: deviceDefaultLayout('deepseek',false), script:'fixture', queriedAt:1800000000000,
  source:'desktop_live' as const, subscription:{plan:'Pro', other:'private'},
  metrics:[{tag:'quota.remaining',value:0,unit:'%',label:'Quota',remaining_percent:0,unknown:'private'}],
};
const draft: Draft = supplied;
test('snapshots project allowed values, preserve zero, and cannot echo another source', () => {
  const sample = quotaSnapshot(draft)!;
  assert.equal(sample.queried_at, 1800000000);
  assert.equal(sample.data.metrics[0].remaining_percent, 0);
  assert.deepEqual(sample.data.subscription,{plan:'Pro'});
  assert(!JSON.stringify(sample).includes('private'));
  for (const source of ['desktop_snapshot','device','replay',undefined] as const)
    assert.equal(quotaSnapshot({...draft,source}), undefined);
  assert.equal(quotaSnapshot({...draft,queriedAt:NaN}),undefined);
  assert.equal(quotaSnapshot({...draft,metrics:[...draft.metrics!, ...draft.metrics!]}),undefined);
  const recovered = querySuccessDraft({...draft,queriedAt:undefined}, {source:'desktop_snapshot',queriedAt:1800000000,metrics:draft.metrics});
  assert.equal(latestRealQuotaTime(recovered), 1800000000000);
  assert.equal(quotaSnapshot(recovered),undefined);
  assert.equal(querySuccessDraft(recovered,{source:'device',queriedAt:1790000000}),recovered);
});
test('snapshot baseline excludes sample contents but includes delivery changes', () => {
  const record: AccountSnapshot = {
    metadata:{id:'a',provider:'deepseek',account_name:'demo',remark:'',enabled:true},
    delivery:'snapshot',sample:quotaSnapshot(draft),
    bundle:{runtime_abi:2,script:'fixture',hosts:['test.invalid'],layout:draft.layout,interval_seconds:300,snapshot_only:true},
  };
  assert.equal(snapshotSignature(record),snapshotSignature({...record,sample:undefined}));
  assert.notEqual(snapshotSignature(record),snapshotSignature({...record,bundle:{...record.bundle,snapshot_only:false}}));
  assert.notEqual(exclusionKey('a:b','c'),exclusionKey('a','b:c'));
});
test('check credential size, handoff ownership and remote revision before writing', () => {
  const state = credentialStatus({owner:'desktop',device_hosts:['api.github.com'],access_token:'private',
    approval_version:'b'.repeat(64), delivery_error:'DEVICE_CREDENTIAL_BOUNDS'});
  assert(!JSON.stringify(state).includes('private'));
  assert.throws(()=>checkDelivery(state,'direct','device'),/超过设备/);
  checkDelivery(state,'access','device');
  assert.throws(()=>checkDelivery(state,'snapshot','device',{revision:1}),/已有凭据/);
  checkDelivery(state,'snapshot','device',{revision:0});
  assert.throws(()=>checkDelivery({state:'missing'},'direct','device'),/缺少/);
  assert.throws(()=>checkDelivery({owner:'device',device_id:'other'},'direct','device',{revision:1}),/其他设备/);
  assert.throws(()=>checkDelivery({owner:'desktop'},'access','device',{revision:1,has_refresh_token:true}),/续期/);
  assert.equal(deliveryFor('copilot'),'snapshot');
  assert.equal(deliveryFor('trae-cn','direct'),'access');
  assert.equal(deliveryFor('grok','access'),'access');
  assert.equal(deliveryFor('deepseek','access'),'direct');
});
