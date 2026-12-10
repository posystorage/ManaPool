import test from 'node:test';
import assert from 'node:assert/strict';
import {providers,supportsDevice,recommendedLayout,validateLayout} from '../src/model.ts';
import {newAccount} from '../src/accounts.ts';
import {inspectCredentials} from '../src/auth.ts';
import {platformNames,loginKind,credentialHosts} from '../src/platforms.ts';
import {queryError} from '../src/provider-config.ts';

test('account platforms have valid layouts and distinct names',()=>{
  assert.deepEqual([...providers], [
    'deepseek','codex','claude','antigravity','newapi','sub2api',
    'copilot','kiro','grok','codebuddy','codebuddy-cn','workbuddy','zcode',
    'trae','trae-solo','trae-cn','trae-solo-cn','kimi-code','kimi-api','glm-coding-plan','openai-usage',
  ]);
  for(const provider of providers){
    assert.ok(platformNames[provider]);
    assert.equal(newAccount(provider).deploy_enabled,supportsDevice(provider));
    validateLayout(recommendedLayout(provider,[]));
  }
  for(const provider of ['grok','codebuddy','codebuddy-cn','workbuddy'] as const) assert.equal(loginKind(provider),'provider');
  for(const provider of ['copilot','kiro','zcode','trae','trae-solo','trae-cn','trae-solo-cn'] as const) assert.equal(loginKind(provider),'import');
  for(const provider of ['kimi-code','kimi-api','glm-coding-plan'] as const) {
    assert.equal(loginKind(provider),'key');
    assert.equal(supportsDevice(provider),true);
    assert.equal(inspectCredentials('synthetic-key',provider).credentials?.api_key,'synthetic-key');
    assert.equal(inspectCredentials('{"access_token":"synthetic-token"}',provider).ok,false);
  }
});
test('Kiro binding extends only the explicitly validated original OIDC region',()=>{
  assert.deepEqual(credentialHosts('kiro',{auth_method:'idc',idc_region:'ap-southeast-1'},['q.eu-central-1.amazonaws.com']),['q.eu-central-1.amazonaws.com','oidc.ap-southeast-1.amazonaws.com']);
  for(const region of ['evil.example','us-east-1/../../','*.amazonaws.com'])assert.deepEqual(credentialHosts('kiro',{auth_method:'idc',idc_region:region},[]),[]);
  assert.deepEqual(credentialHosts('kiro',{auth_method:'social',idc_region:'us-east-1'},[]),[]);
});
test('new shared auth errors give safe actionable Chinese messages',()=>{
  for(const error of ['AUTH_RELOGIN_REQUIRED','AUTH_METHOD_MISMATCH','AUTH_BINDING_REQUIRED','CLIENT_METADATA_REQUIRED','PROVIDER_MISMATCH','PROFILE_REQUIRED','REGION_MISMATCH','QUERY_RANGE_REQUIRED']){
    const message=queryError(error);assert.match(message,/[\u4e00-\u9fff]/);assert.ok(!message.includes('操作未完成'));
  }
});
test('provider imports preserve bindings and distinguish root and derived credentials',()=>{
  const copilot=inspectCredentials(JSON.stringify({credentials:{githubAccessToken:'synthetic-root'}}),'copilot');
  assert.equal(copilot.credentials?.access_token,'synthetic-root');
  const kiro=inspectCredentials(JSON.stringify({accessToken:'synthetic',authMethod:'idc',runtimeRegion:'us-east-1',idcRegion:'us-east-1',profileArn:'synthetic-profile',clientId:'synthetic-client',clientSecret:'synthetic-secret'}),'kiro');
  assert.equal(kiro.ok,true);
  assert.equal(kiro.credentials?.idc_region,'us-east-1');
  assert.equal(inspectCredentials('{"access_token":"synthetic"}','zcode').ok,false);
  assert.equal(inspectCredentials('{"provider":"zai","access_token":"synthetic","zcode_jwt_token":"synthetic-jwt","app_version":"1"}','zcode').ok,true);
  const trae=inspectCredentials('{"access_token":"synthetic","client_id":"synthetic-client","AIRegion":"SG"}','trae');
  assert.equal(trae.credentials?.ai_region,'SG');
});
