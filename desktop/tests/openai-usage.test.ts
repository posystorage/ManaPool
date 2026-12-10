import assert from 'node:assert/strict';
import test from 'node:test';
import { providers, supportsDevice, recommendedCard, builtins, materializeTemplate, templateSample, validateLayout } from '../src/model.ts';
import { loginKind, platformHosts, platformNames } from '../src/platforms.ts';
import { inspectCredentials } from '../src/auth.ts';
import { resolveAccountService } from '../src/account-service.ts';
import { resolveDraftLayouts, validateDeviceLayouts } from '../src/device-layouts.ts';

test('OpenAI organization usage is a device-capable admin-key service', () => {
  assert.ok(providers.includes('openai-usage'));
  assert.equal(supportsDevice('openai-usage'), true);
  assert.equal(loginKind('openai-usage'), 'key');
  assert.deepEqual(platformHosts['openai-usage'], ['api.openai.com']);
  assert.match(platformNames['openai-usage'], /组织/);
  assert.equal(inspectCredentials('synthetic-admin-key', 'openai-usage').ok, true);
  assert.deepEqual(resolveAccountService('openai-usage', '', {api_key:'synthetic',base_url:'https://invalid.example'}).credentials, {api_key:'synthetic'});
  assert.ok(recommendedCard('openai-usage', [{tag:'cost.USD',label:'本月费用 USD',value:12.5,unit:'USD'}]).widgets.length > 0);
  const empty = recommendedCard('openai-usage', [{tag:'cost.none',label:'本月费用',value:'无已报告费用',unit:''},{tag:'completions.requests',value:0,unit:'次'}]);
  const fields = ['aqm:openai:cost', 'completions.input', 'completions.output', 'completions.requests'];
  assert.deepEqual(empty.widgets.filter(w => w.type === 'value').map(w => w.metric_tag), fields);
  for (const shape of ['side', 'stack'] as const) {
    const defaults = resolveDraftLayouts('openai-usage', {})[shape];
    assert.deepEqual(defaults.widgets.filter(w => w.type === 'value').map(w => w.metric_tag), fields);
    assert.deepEqual(recommendedCard('openai-usage', [], shape === 'stack'), defaults);
  }
});

test('both OpenAI balance templates are selectable and preserve their bindings', () => {
  for (const [id, usage] of [['builtin-openai-usage-balance', false], ['builtin-openai-usage-balance-usage', true]] as const) {
    const template = builtins.find(item => item.id === id);
    assert.ok(template);
    assert.match(template.name, usage ? /余额与用量/ : /仅余额/);
    assert.equal(template.provider, 'openai-usage');
    const layout = materializeTemplate(template, [{tag:'completions.input',value:0}], 'openai-usage');
    validateLayout(layout);
    const pair = resolveDraftLayouts('openai-usage', {});
    pair.side = layout;
    validateDeviceLayouts(pair);
    assert.ok(layout.widgets.some(w => w.metric_tag === 'balance.available'));
    assert.equal(layout.widgets.some(w => w.metric_tag === 'completions.input'), usage);
    assert.ok(templateSample(template).some(m => m.tag === 'balance.available' && m.value === 80));
  }
});
