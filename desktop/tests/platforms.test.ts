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
    assert.equal(supportsDevice(provider),true);
    assert.equal(newAccount(provider).deploy_enabled,['deepseek','codex','claude','antigravity','newapi','sub2api','kimi-code','kimi-api','glm-coding-plan'].includes(provider));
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
  const trae=inspectCredentials('{"access_token":"synthetic","client_id":"synthetic-client","AIRegion":"SG","routingRegion":"SG"}','trae');
  assert.equal(trae.credentials?.ai_region,'SG');
});

test('regional access credentials retain expiry and scoped route without device keys', () => {
  for (const [p, region, host] of [
    ['trae','normal','grow-normal.trae.ai'],['trae-solo','USTTP','grow-normal.traeapi.us'],
    ['trae-cn','CN','api.trae.cn'],['trae-solo-cn','CN_ICUBE','api.trae.com.cn'],
  ] as const) {
    const input = { Token:'at', clientId:'fixture', privateKeyPEM:'private', refreshToken:'rt',
      trae_auth_raw: JSON.stringify({routingRegion:region, TokenExpireAt:2000000000000}) };
    const result = inspectCredentials(JSON.stringify(input),p);
    assert.equal(result.ok,true, result.message);
    const c = result.credentials!;
    assert.deepEqual(credentialHosts(p,c,[]),[host]);
    assert.equal(c.expires_at,2000000000);
    assert.equal(c.refresh_token,undefined);
    assert.ok(!JSON.stringify(c).includes('private'));
    assert.equal(inspectCredentials(JSON.stringify({...input,trae_auth_raw:undefined}),p).ok,false);
    assert.equal(inspectCredentials(JSON.stringify({...input,product:p.includes('solo')?'trae':'solo'}),p).ok,false);
  }
});
test('Kiro keeps client registration separate from the usage region and rejects ambiguous exports', () => {
  const profileArn='arn:aws:codewhisperer:eu-central-1:123:profile/fixture';
  for (const key of ['clientSecretExpiresAt','client_secret_expires_at','registration_expires_at']) {
    const result=inspectCredentials(JSON.stringify({accessToken:'at',refreshToken:'rt',profileArn,
      authMethod:'IdC',idcRegion:'ap-southeast-1',clientRegistration:{clientId:'id',clientSecret:'fixture',[key]:'2000000000000'}}),'kiro');
    assert.equal(result.ok,true,result.message);
    assert.equal(result.credentials!.registration_expires_at,2000000000);
    assert.deepEqual(credentialHosts('kiro',result.credentials!,['untrusted.test']),[
      'management.eu-central-1.kiro.dev','q.eu-central-1.amazonaws.com','oidc.ap-southeast-1.amazonaws.com',
    ]);
  }
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'one',credentials:{accessToken:'two'}}),'grok').ok,false);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'one',other:{accessToken:'two'}}),'grok').candidates?.length,2);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'one',accounts:[{routingRegion:'SG',clientId:'fixture'}]}),'trae').ok,false);
  assert.equal(credentialHosts('kiro',{profile_arn:profileArn,runtime_region:'us-east-1'},[]).length,0);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'at',authMethod:'IdC',profileArn,refreshToken:'rt',idcRegion:'evil.test',clientId:'id',clientSecret:'s'}),'kiro').ok,false);
});
test('quota-only sessions discard unrelated tokens before checking the credential size',()=>{
  const value='x'.repeat(2300);
  const result=inspectCredentials(JSON.stringify({zcodeJwtToken:value,accessToken:'y'.repeat(2300),refreshToken:'rt'}),'zcode');
  assert.deepEqual(result.credentials,{zcode_jwt_token:value});
  assert.equal(inspectCredentials(JSON.stringify({githubAccessToken:'root',accessToken:'short',expiresAt:1}),'copilot').credentials?.expires_at,undefined);
});

test('import rejects conflicting product bindings and mixed credential envelopes',()=>{
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'at',auth_raw:{refreshToken:'rt'}}),'grok').ok,false);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'at',provider:'codebuddy-cn'}),'codebuddy').ok,false);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'at',oidc_issuer:'https://untrusted.test'}),'grok').ok,false);
  assert.equal(inspectCredentials(JSON.stringify({accessToken:'at',oidc_client_id:'fixture'}),'grok').credentials?.client_id,'fixture');
  assert.equal(inspectCredentials(JSON.stringify({Token:'at',authClientId:'fixture',routingRegion:'SG'}),'trae').credentials?.client_id,'fixture');
  assert.equal(inspectCredentials(JSON.stringify({refreshToken:'rt'}),'workbuddy').ok,false);
});
