import test from 'node:test';
import assert from 'node:assert/strict';
import { providers } from '../src/model.ts';
import { credentialHosts } from '../src/platforms.ts';
import { resolveAccountService, servicePolicy } from '../src/account-service.ts';

test('DeepSeek defaults to official service and respects imported and explicit addresses', () => {
  assert.equal(servicePolicy('deepseek').kind, 'optional');
  assert.deepEqual(resolveAccountService('deepseek', '', { api_key: 'synthetic' }), {
    credentials: { api_key: 'synthetic', base_url: 'https://api.deepseek.com' }, baseUrl: 'https://api.deepseek.com', hosts: ['api.deepseek.com'],
  });
  for (const provider of ['deepseek', 'newapi', 'sub2api'] as const) {
    const imported = { api_key: 'synthetic', base_url: 'https://import.example/path///' };
    assert.equal(resolveAccountService(provider, '', imported).baseUrl, 'https://import.example/path');
    const result = resolveAccountService(provider, ' https://override.example/v1/ ', imported);
    assert.equal(result.credentials.base_url, 'https://override.example/v1');
    assert.deepEqual(result.hosts, ['override.example']);
    assert.equal(imported.base_url, 'https://import.example/path///');
  }
});

test('self-hosted platforms require an instance while all managed providers ignore generic URL poisoning', () => {
  for (const provider of providers) {
    assert.ok(servicePolicy(provider).description);
    if (provider === 'deepseek') continue;
    if (provider === 'newapi' || provider === 'sub2api') {
      assert.equal(servicePolicy(provider).kind, 'required');
      assert.throws(() => resolveAccountService(provider, '', {}), /HTTPS/);
      continue;
    }
    if (provider === 'glm-coding-plan') {
      const key = { api_key: 'synthetic' };
      assert.equal(servicePolicy(provider).kind, 'official-choice');
      assert.deepEqual(resolveAccountService(provider, '', key).hosts, ['open.bigmodel.cn']);
      assert.deepEqual(resolveAccountService(provider, 'https://api.z.ai/', key).hosts, ['api.z.ai']);
      assert.deepEqual(resolveAccountService(provider, '', { ...key, base_url: 'https://api.z.ai' }).hosts, ['api.z.ai']);
      assert.throws(() => resolveAccountService(provider, 'https://api.z.ai.attacker.test', key), /官方服务/);
      assert.throws(() => resolveAccountService(provider, '', { ...key, base_url: 'https://unknown.test' }), /官方服务/);
      continue;
    }
    assert.equal(servicePolicy(provider).kind, 'managed');
    const credentials = { base_url: 'https://poison.example', auth_method: 'idc', idc_region: 'ap-southeast-1', domain: 'regional.example', client_id: 'synthetic' };
    const result = resolveAccountService(provider, 'https://override.example', credentials);
    assert.equal(result.baseUrl, '');
    assert.equal(result.hosts, undefined);
    assert.deepEqual(result.credentials, { auth_method: 'idc', idc_region: 'ap-southeast-1', domain: 'regional.example', client_id: 'synthetic' });
    assert.equal(credentials.base_url, 'https://poison.example');
    if (provider === 'kiro') assert.deepEqual(credentialHosts(provider, result.credentials, ['q.us-east-1.amazonaws.com']), ['q.us-east-1.amazonaws.com', 'oidc.ap-southeast-1.amazonaws.com']);
  }
});

test('service URLs reject invalid or credential-bearing input before querying', () => {
  const invalid = ['https://example.test:8443', 'https://[::1]', 'https://invalid_host.test', 'garbage', 'http://example.com', 'ftp://example.com', 'https://user@example.com', 'https://user:secret@example.com', 'https://example.com?token=secret', 'https://example.com#secret', 'https://example.com?', 'https://example.com#', 'https://exa mple.com', 'https://example.com\\route'];
  for (const provider of ['deepseek', 'newapi', 'sub2api'] as const) {
    assert.equal(resolveAccountService(provider, 'https://example.test:443', {}).baseUrl, 'https://example.test');
    for (const url of invalid) {
      assert.throws(() => resolveAccountService(provider, url, {}), /服务地址/);
      assert.throws(() => resolveAccountService(provider, '', { base_url: url }), /服务地址/);
    }
  }
});
