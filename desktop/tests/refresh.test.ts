import test from 'node:test';
import assert from 'node:assert/strict';
import { RefreshScheduler, defaultRefresh, refreshSettings, refreshSeconds, exclusiveQuery } from '../src/refresh.ts';
import { querySuccessDraft } from '../src/accounts.ts';
import { defaultLayout } from '../src/model.ts';
test('background success clears absent result fields without losing editable configuration', () => {
  const before = { layout:defaultLayout(),script:'fixture', subscription:{plan:'old-plan'},status:'old-error',updated:'old-time',error:'old-error' };
  const after=querySuccessDraft(before,{metrics:[],data:{},source:'desktop_live',queriedAt:42});
  const persisted=JSON.parse(JSON.stringify(after));
  assert.equal(persisted.subscription,undefined); assert.equal(persisted.status,undefined);assert.equal(persisted.updated,undefined);assert.equal(persisted.error,undefined);
  assert.equal(persisted.script,'fixture');assert.deepEqual(persisted.layout,before.layout);
});
test('refresh preferences validate bounds and distinguish global, custom and disabled accounts', () => {
  const settings = refreshSettings({ enabled: false, seconds: 29, accounts: { a: { mode: 'custom', seconds: 30 }, b: { mode: 'off', seconds: 1800 }, c: { mode: 'follow', seconds: 300 } } });
  assert.equal(settings.seconds, 300); assert.equal(refreshSeconds(settings, 'a'), null);
  assert.equal(refreshSeconds(settings, 'b'), null); assert.equal(refreshSeconds(settings, 'c'), null);
  assert.equal(refreshSettings({seconds:1800}).seconds, 1800);
  assert.equal(refreshSettings({seconds:1801}).seconds, 300);
  settings.enabled = true; assert.equal(refreshSeconds(settings, 'a'), 30);
});
test('first refresh waits a complete interval and settings changes reset the deadline', async () => {
  let now = 0; const calls: string[] = []; const settings = defaultRefresh();
  const s = new RefreshScheduler(async id => { calls.push(id); return true; }, () => now);
  s.configure(['a'], settings); await s.tick(); now = 299999; await s.tick(); assert.deepEqual(calls, []);
  now = 300000; await s.tick(); assert.deepEqual(calls, ['a']);
  settings.seconds = 30; s.configure(['a'], settings); await s.tick(); assert.equal(calls.length, 1);
  now += 30000; await s.tick(); assert.equal(calls.length, 2);
});
test('serializes accounts and rejects manual reentry; deleted or disabled accounts never run', async () => {
  let now = 0, release!: (v:boolean) => void; const calls: string[] = [];
  const s = new RefreshScheduler(async id => { calls.push(id); return new Promise(resolve => { release = resolve; }); }, () => now);
  const settings = defaultRefresh(); settings.seconds = 30; s.configure(['a','b'], settings); now = 30000;
  const pending = s.tick(); await s.tick(); await assert.rejects(exclusiveQuery(async () => true), /正在查询/); assert.deepEqual(calls,['a']);
  s.configure([], settings); release(true); await pending; await s.tick(); assert.deepEqual(calls,['a']);
});
test('offline does not query, failed queries back off with a 30 minute bound and success resets', async () => {
  let now = 0, calls = 0, ok = false;
  const s = new RefreshScheduler(async () => { calls++; return ok; }, () => now);
  const settings = defaultRefresh(); settings.seconds = 30; s.configure(['a'], settings); now = 30000;
  await s.tick(false); assert.equal(calls,0); await s.tick(); assert.equal(calls,1);
  now += 59999; await s.tick(); assert.equal(calls,1); now++; await s.tick(); assert.equal(calls,2);
  for(let i=0;i<8;i++) { now += 1800000; await s.tick(); }
  ok = true; now += 1800000; await s.tick(); const before = calls; now += 30000; await s.tick(); assert.equal(calls,before+1);
});
