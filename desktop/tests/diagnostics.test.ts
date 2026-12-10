import {test} from 'node:test';
import assert from 'node:assert/strict';
import {diagnosticReport} from '../src/diagnostics.ts';

test('Codex reset-credit partial failures retain safe diagnostic details',()=>{
 const r=diagnosticReport({ok:true,data:{status:'RESET_CREDITS_HTTP_SERVER_ERROR'},diagnostics:[{operation:'wham_reset_credits',host:'chatgpt.com',method:'GET',status:503}]},'codex');
 assert.equal(r.partial_error,'HTTP_SERVER_ERROR');assert.equal(r.diagnostics[0].operation,'wham_reset_credits');
 assert.equal(diagnosticReport({data:{status:'RESET_CREDITS_private-secret'}},'codex').partial_error,'UNKNOWN_ERROR');
});
test('Antigravity model transport failures remain visible on summary-only results',()=>{
 const report=diagnosticReport({ok:true,data:{status:'MODELS_HTTP_TRANSPORT'}},'antigravity');
 assert.equal(report.ok,true);
 assert.equal(report.error,null);
 assert.equal(report.partial_error,'HTTP_TRANSPORT');
 assert.equal(diagnosticReport({data:{status:'MODELS_private-secret'}},'antigravity').partial_error,'UNKNOWN_ERROR');
});
test('diagnostic export excludes private fields and arbitrary URL strings',()=>{
 const r=diagnosticReport({ok:false,error:'HTTP_TRANSPORT',account:{account_name:'SECRET'},credentials:{access_token:'SECRET'},data:{metrics:[{label:'SECRET'}]},script:'SECRET',diagnostics:[{step:2,status:200,operation:'fetchAvailableModels',host:'daily-cloudcode-pa.googleapis.com',method:'POST',response_bytes:60001,error:'HTTP_RESPONSE_LIMIT',headers:{Authorization:'SECRET'},body:'SECRET'},{operation:'SECRET',host:'SECRET',error:'SECRET',method:'SECRET'}],trace:[{step:1,status:200,body:'SECRET'}]},'antigravity');
 assert(!JSON.stringify(r).includes('SECRET'));
 assert.equal(r.diagnostics[0].error,'HTTP_RESPONSE_LIMIT');assert.equal(r.diagnostics[0].response_bytes,60001);
 assert.equal(r.diagnostics[1].error,'UNKNOWN_ERROR');assert.equal(r.diagnostics[1].host,'custom_host');
});
test('streaming diagnostic retains safe byte counters and specific failure codes',()=>{
 const r=diagnosticReport({ok:false,error:'HTTP_SELECT_OUTPUT_LIMIT',diagnostics:[{operation:'fetchAvailableModels',response_bytes:75417,filtered_bytes:2226,selection:true,error:'HTTP_SELECT_OUTPUT_LIMIT'}]},'antigravity');
 assert.equal(r.diagnostics[0].filtered_bytes,2226);assert.equal(r.diagnostics[0].selection,true);assert.equal(r.error,'HTTP_SELECT_OUTPUT_LIMIT');
});
