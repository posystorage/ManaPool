import test from 'node:test';
import assert from 'node:assert/strict';
import { importBatch, processBatch, renameBatchItem } from '../src/batch-import.ts';
test('extracts nested JSONL accounts with inherited OAuth metadata without combining tokens', () => {
  const items=importBatch(JSON.stringify({client_id:'client',accounts:[{access_token:'one'},{refresh_token:'two'}]})+'\n'+JSON.stringify({access_token:'three'}),'codex');
  assert.equal(items.length,3); assert.equal(JSON.parse(items[0].draft.input).client_id,'client');
  assert.equal(JSON.parse(items[1].draft.input).access_token,undefined);
  assert.equal(items.every(i=>i.selected),true);
});
test('marks duplicates and per-item invalid credentials; enforces explicit batch bound', () => {
  const items=importBatch(JSON.stringify([{api_key:'one'},{api_key:'one'},{access_token:'wrong'}]),'deepseek');
  assert.deepEqual(items.map(i=>i.status),['ready','duplicate','failed']);
  assert.throws(()=>importBatch(JSON.stringify(Array.from({length:101},(_,i)=>({api_key:String(i)}))),'deepseek'),/最多导入100项/);
});
test('separate verification and save preserve draft identity; failure does not block later items', async () => {
  const items=importBatch('[{"api_key":"one"},{"api_key":"bad"},{"api_key":"three"}]','deepseek');
  const ids=new Map(); const calls: boolean[]=[];
  const query=async (draft:any,commit:boolean)=>{ calls.push(commit); if(JSON.parse(draft.input).api_key==='bad')throw Error('HTTP_UNAUTHORIZED');
    const account=draft.account??{id:'id_'+JSON.parse(draft.input).api_key,account_name:'name_'+JSON.parse(draft.input).api_key}; ids.set(account.id,true); return {account,report:{ok:true,data:{metrics:[{tag:'balance'}]}}}; };
  await processBatch(items,false,query,()=>false); assert.deepEqual(items.map(i=>i.status),['verified','failed','verified']);
  await processBatch(items,true,query,()=>false); assert.deepEqual(items.map(i=>i.status),['saved','failed','saved']);
  assert.equal(ids.size,2); assert.equal(calls.filter(Boolean).length,2);
});
test('unselected and existing identities are skipped without calling query', async () => {
  const items=importBatch('[{"api_key":"one"},{"api_key":"two"}]','deepseek'); items[0].selected=false;
  let called=0; await processBatch(items,false,async()=>{called++;throw Error('unexpected');},()=>true);
  assert.equal(called,0); assert.equal(items[1].status,'duplicate');
});

test('name conflicts recover after rename while renamed identical credentials stay blocked', async () => {
  const items = importBatch('[{"api_key":"one","name":"taken"},{"api_key":"one","name":"different"},{"api_key":"two","name":"taken"}]', 'deepseek');
  assert.equal(items[1].duplicateReason, 'credentials');
  let calls = 0;
  const query = async (draft: any) => {
    calls++;
    return { account: { id: 'id-' + draft.name, account_name: draft.name }, report: { ok: true, data: { metrics: [{ tag: 'balance' }] } } };
  };
  await processBatch(items, false, query, d => d.name === 'taken');
  assert.equal(calls, 0);
  renameBatchItem(items[0], 'available');
  renameBatchItem(items[1], 'bypass'); items[1].selected = true;
  await processBatch(items, false, query, d => d.name === 'taken');
  assert.equal(calls, 1);
  assert.equal(items[0].status, 'verified');
  assert.equal(items[1].status, 'duplicate');
  assert.equal(items[1].duplicateReason, 'credentials');
});

test('a shared refresh token cannot create independent owners through snapshot or account route changes', () => {
  const items = importBatch(JSON.stringify([
    {refresh_token:'same',access_token:'old',expires_at:1,name:'A',client_id:'client',account_id:'route-a'},
    {refresh_token:'same',access_token:'new',expires_at:2,name:'B',client_id:'client',account_id:'route-a'},
    {refresh_token:'same',access_token:'new',expires_at:2,name:'C',client_id:'client',account_id:'route-b'},
  ]), 'codex');
  assert.deepEqual(items.map(item => item.status), ['ready', 'duplicate', 'duplicate']);
  assert.match(items[2].message, /重复刷新认证/);
});

test('invalid entries never claim a refresh identity before a valid credential entry', () => {
  const items = importBatch(JSON.stringify([
    {refresh_token:'same',api_key:'wrong-kind'},
    {refresh_token:'same',access_token:'valid'},
    {refresh_token:'same',access_token:'another-valid'},
  ]), 'codex');
  assert.deepEqual(items.map(item => item.status), ['failed', 'ready', 'duplicate']);
  assert.deepEqual(items.map(item => item.selected), [false, true, false]);
});

test('save skips unverified items and a failed reverification invalidates previous success; remarks survive import', async () => {
  const items = importBatch('[{"api_key":"one","remark":"first note"},{"api_key":"two"}]', 'deepseek');
  assert.equal(items[0].draft.remark, 'first note');
  let calls = 0;
  await processBatch(items, true, async () => { calls++; throw Error('unexpected'); }, () => false);
  assert.equal(calls, 0); assert.deepEqual(items.map(i=>i.status), ['ready','ready']);
  items[0].draft.tested = true; items[0].status = 'verified'; items[1].selected = false;
  await processBatch(items, false, async () => { throw Error('HTTP_UNAUTHORIZED'); }, () => false);
  assert.equal(items[0].draft.tested, false);
  await processBatch(items, true, async () => { calls++; throw Error('unexpected'); }, () => false);
  assert.equal(calls, 0);
});
