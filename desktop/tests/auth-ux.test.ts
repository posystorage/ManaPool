import test from 'node:test';
import assert from 'node:assert/strict';
import {inspectCredentials,safeAuthError} from '../src/auth.ts';
import {preferredMetric,recommendedLayout,validateLayout} from '../src/model.ts';
import {widgetContent,queryDataSignature} from '../src/accounts.ts';
test('credential import validation is provider-specific and never echoes secret values',()=>{
 for(const text of ['', '{', '[]','null','42']) assert.equal(inspectCredentials(text,'deepseek').ok,false);
 const key=JSON.stringify({api_key:'SECRET_TEST_VALUE'});
 assert.equal(inspectCredentials(key,'deepseek').ok,true);
 assert(!inspectCredentials(key,'deepseek').message.includes('SECRET_TEST_VALUE'));
 for(const provider of ['codex','claude','antigravity'] as const){
  assert.equal(inspectCredentials(key,provider).ok,false);
  assert.equal(inspectCredentials('{"access_token":"test","refresh_token":"refresh","expires_at":1800000000}',provider).ok,true);
  assert.equal(inspectCredentials('{"access_token":"test","expires_at":"yesterday"}',provider).ok,false);
 }
 assert.equal(inspectCredentials('{"access_token":"test"}','deepseek').ok,false);
 assert(!safeAuthError('unexpected SECRET_TEST_VALUE').includes('SECRET_TEST_VALUE'));
});
test('credential import explains device ownership and damaged vault entries without echoing the error', () => {
 const held = safeAuthError(new Error('AUTH_REFRESH_OWNED_BY_DEVICE SECRET_TEST_VALUE'));
 assert.match(held, /设备持有.*先取回.*独立授权/);
 const unverifiable = safeAuthError('AUTH_OWNERSHIP_UNVERIFIABLE VAULT_INTEGRITY SECRET_TEST_VALUE');
 assert.match(unverifiable, /凭据损坏.*无法核验.*独立授权/);
 assert.doesNotMatch(held + unverifiable, /SECRET_TEST_VALUE|AUTH_REFRESH|VAULT_INTEGRITY/);
});
test('recommended cards prioritize total balance and preserve real Codex windows and credits',()=>{
 const metrics=[{tag:'balance.CNY.granted_balance',value:1},{tag:'balance.CNY.total_balance',value:2}];
 assert.equal(preferredMetric(metrics,'deepseek')?.tag,'balance.CNY.total_balance');
 const codex=[{tag:'general.primary_window',value:92,unit:'%',window:'5H',remaining_percent:92,reset_at:1800000000},{tag:'general.secondary_window',value:50,unit:'%',window:'week',remaining_percent:50,reset_at:1800000500},{tag:'reset_credits.available_count',value:2,unit:'次'}];
 for(const wide of [false,true]){
  const layout=recommendedLayout('codex',codex,wide);validateLayout(layout);
  for(const m of codex) assert(layout.widgets.some(w=>w.metric_tag===m.tag&&w.binding==='value_unit'));
  assert(layout.widgets.some(w=>w.binding==='plan_name'));
  assert.equal(layout.widgets.filter(w=>w.binding==='reset_in').length,2);
 }
});
test('plan and countdown bind independently while replay signatures ignore clock only',()=>{
 const account={id:'acc_test',provider:'codex' as const,account_name:'test@example.com',remark:'work',enabled:true};
 const metrics=[{tag:'general.primary_window',label:'week',unit:'%',reset_at:1800000000}];
 assert.equal(widgetContent('plan_name',undefined,account,metrics,{subscription:{plan:'pro100'}}),'pro100');
 assert.equal(widgetContent('reset_in',metrics[0].tag,account,metrics,{now:1799996400}),'1h 0m');
 assert.equal(widgetContent('reset_in','missing',account,metrics,{now:1799996400}),'--');
 assert.equal(queryDataSignature({metrics,now:1}),queryDataSignature({metrics,now:2}));
 assert.notEqual(queryDataSignature({metrics,subscription:{plan:'plus'}}),queryDataSignature({metrics,subscription:{plan:'pro'}}));
});
