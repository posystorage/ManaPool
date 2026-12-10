import test from 'node:test';
import assert from 'node:assert/strict';
import { defaultLayout } from '../src/model.ts';
import { accountValue, canonical, configurationSignature, deviceAccountValue, normalizeDisplay, requiredCapacity, snapshotSignature, syncDecision, type AccountSnapshot, type SyncStamp } from '../src/sync-state.ts';
import { deviceCardIdentity, maskDeviceAccountName } from '../src/account-privacy.ts';
import { queryError } from '../src/provider-config.ts';
import { resolveDraftLayouts } from '../src/device-layouts.ts';

function snapshot(id = 'account_1'): AccountSnapshot {
  return { metadata: { id, provider: 'codex', account_name: 'Account', remark: '', enabled: true, deploy_enabled: true }, bundle: { runtime_abi: 2, script: 'return function(ctx)\nreturn {}\nend', layout: defaultLayout(), hosts: ['chatgpt.com', 'auth.openai.com'], interval_seconds: 300 } };
}
function baseline(s: AccountSnapshot): SyncStamp {
  return { signature: snapshotSignature(s), accountRevision: 3, bundleRevision: 7 };
}
function edit(s: AccountSnapshot, remark: string): AccountSnapshot {
  const next = structuredClone(s); next.metadata.remark = remark; return next;
}
test('first synchronization conflicts on distinct copies in either direction', () => {
  const local = snapshot(), remote = edit(local, 'device changes');
  assert.equal(syncDecision('push', local, remote), 'conflict');
  assert.equal(syncDecision('pull', local, remote), 'conflict');
  assert.equal(syncDecision('push', local, structuredClone(local)), 'same');
  assert.equal(syncDecision('pull', local, structuredClone(local)), 'same');
});
test('pushing preserves device changes even when local also changed', () => {
  const base = snapshot(), stamp = baseline(base), remote = edit(base, 'device changes');
  assert.equal(syncDecision('push', base, remote, stamp), 'conflict');
  assert.equal(syncDecision('push', edit(base, 'local changes'), remote, stamp), 'conflict');
});
test('pulling preserves local unsaved edits even when device also changed', () => {
  const base = snapshot(), stamp = baseline(base), local = edit(base, 'unsaved local changes');
  assert.equal(syncDecision('pull', local, base, stamp), 'conflict');
  assert.equal(syncDecision('pull', local, edit(base, 'device changes'), stamp), 'conflict');
  local.bundle.layout.widgets[0].text = 'unsaved layout';
  assert.equal(syncDecision('pull', local, base, stamp), 'conflict');
});
test('one-sided edits safely transfer only toward the unchanged copy', () => {
  const base = snapshot(), changed = edit(base, 'changed'), stamp = baseline(base);
  assert.equal(syncDecision('push', changed, base, stamp), 'transfer');
  assert.equal(syncDecision('pull', base, changed, stamp), 'transfer');
  assert.equal(syncDecision('push', base, changed, stamp), 'conflict');
  assert.equal(syncDecision('pull', changed, base, stamp), 'conflict');
  assert.equal(syncDecision('push', changed, structuredClone(changed), stamp), 'same');
});
test('missing source skips and missing destination transfers', () => {
  const value = snapshot();
  assert.equal(syncDecision('push', undefined, value), 'skip');
  assert.equal(syncDecision('pull', value, undefined), 'skip');
  assert.equal(syncDecision('push', value, undefined), 'transfer');
  assert.equal(syncDecision('pull', undefined, value), 'transfer');
  assert.equal(syncDecision('push', undefined, undefined), 'skip');
  assert.equal(syncDecision('pull', undefined, undefined), 'skip');
});
test('desktop-only accounts are excluded in both directions even with remote copies', () => {
  const local = snapshot(), remote = edit(local, 'device'); local.metadata.deploy_enabled = false;
  for (const direction of ['push', 'pull'] as const) {
    assert.equal(syncDecision(direction, local, remote), 'skip');
    assert.equal(syncDecision(direction, local, undefined), 'skip');
  }
  local.metadata.deploy_enabled = undefined;
  assert.equal(syncDecision('push', local, undefined), 'transfer');
});
test('capacity counts union of remote copies and eligible local accounts', () => {
  const a = snapshot('a'), b = snapshot('b'), excluded = snapshot('desktop_only'); excluded.metadata.deploy_enabled = false;
  assert.equal(requiredCapacity([a, b, excluded], ['a', 'remote_only']), 3);
  assert.equal(requiredCapacity([a, a, excluded], ['a', 'a']), 1);
  assert.equal(requiredCapacity([excluded], ['desktop_only']), 1);
  assert.equal(requiredCapacity([excluded], []), 0);
  assert.equal(requiredCapacity([], []), 0);
});
test('signatures normalize property order, CRLF and host order without hiding real edits', () => {
  const a = snapshot(), b = structuredClone(a);
  b.bundle.script = b.bundle.script.replaceAll('\n', '\r\n'); b.bundle.hosts.reverse(); b.metadata.deploy_enabled = false;
  assert.equal(snapshotSignature(a), snapshotSignature(b));
  assert.equal(canonical({ b: 1, a: { d: undefined, c: 2 } }), canonical({ a: { c: 2 }, b: 1 }));
  b.bundle.interval_seconds = 600;
  assert.notEqual(snapshotSignature(a), snapshotSignature(b));
  const changed = structuredClone(a); changed.bundle.layout.widgets[0].text = 'static note';
  assert.notEqual(snapshotSignature(a), snapshotSignature(changed));
  assert.equal(accountValue({ ...a.metadata, deploy_enabled: undefined }).deploy_enabled, true);
});
test('each dual layout is synchronized independently of the single-canvas editing projection', () => {
  const value = snapshot();
  value.cards = resolveDraftLayouts('codex', {});
  const changed = structuredClone(value);
  changed.bundle.layout = changed.cards!.stack;
  assert.equal(snapshotSignature(changed), snapshotSignature(value));
  changed.cards!.stack.widgets[0].visible = false;
  assert.notEqual(snapshotSignature(changed), snapshotSignature(value));
  assert.equal(syncDecision('push', changed, value, baseline(value)), 'transfer');
});
test('device privacy masks recognized identities and leaves ordinary names unchanged', () => {
  assert.equal(maskDeviceAccountName('13812345678'), '138****5678');
  assert.equal(maskDeviceAccountName('+86 138-1234-5678'), '+86 138-****-5678');
  assert.equal(maskDeviceAccountName('0086 138 1234 5678'), '0086 138 **** 5678');
  assert.equal(maskDeviceAccountName('alice@example.com'), 'a***e@example.com');
  assert.equal(maskDeviceAccountName('a@example.com'), '*@example.com');
  assert.equal(maskDeviceAccountName('猫昵称狗@example.com'), '猫**狗@example.com');
  assert.equal(maskDeviceAccountName('工作账号'), '工作账号');
  assert.equal(maskDeviceAccountName('账号-13812345678'), '账号-13812345678');
});
test('privacy modifies only the device display metadata and requires device support', () => {
  const value = snapshot();
  value.metadata.account_name = 'alice@example.com';
  value.metadata.remark = value.metadata.account_name;
  const privateValue = structuredClone(value);
  privateValue.metadata.hide_name_on_device = true;
  const wire = deviceAccountValue(privateValue.metadata, true);
  assert.equal(wire.account_name, 'alice@example.com');
  assert.equal(wire.device_display_name, 'a***e@example.com');
  assert.ok(!Object.hasOwn(wire, 'hide_name_on_device'));
  assert.ok(!Object.hasOwn(deviceAccountValue(value.metadata, false), 'device_display_name'));
  assert.throws(() => deviceAccountValue(privateValue.metadata, false), /升级设备固件/);
  assert.equal(snapshotSignature({ ...value, metadata: wire }), snapshotSignature(privateValue));
  assert.equal(configurationSignature(privateValue), configurationSignature(value));
  assert.equal(syncDecision('push', privateValue, value, baseline(value)), 'transfer');
  assert.equal(syncDecision('push', value, { ...value, metadata: wire }, baseline(privateValue)), 'transfer');
  const display = deviceCardIdentity(privateValue.metadata);
  assert.equal(display.account.account_name, wire.device_display_name);
  assert.equal(display.name, wire.device_display_name);
  assert.equal(display.remark, wire.device_display_name);
  assert.equal(deviceCardIdentity({ ...privateValue.metadata, remark: '工作' }).remark, '工作');
});
test('display normalization copies valid order and accepts empty homes', () => {
  const value = { order: ['a', 'b'], home_left: 'a', home_right: 'b' };
  const normalized = normalizeDisplay(value); assert.deepEqual(normalized, value);
  normalized.order.reverse(); assert.deepEqual(value.order, ['a', 'b']);
  assert.deepEqual(normalizeDisplay({ order: [], home_left: null, home_right: null }), { order: [], home_left: null, home_right: null });
  assert.doesNotThrow(() => normalizeDisplay({ order: Array.from({length: 256}, (_, i) => `a_${i}`), home_left: null, home_right: null }));
});
test('display normalization rejects malformed or repeated ids and oversized order', () => {
  for (const order of [['a', 'a'], [''], ['bad space'], ['中文'], ['a'.repeat(49)], [1], Array.from({length:257}, (_, i) => `a_${i}`)]) {
    assert.throws(() => normalizeDisplay({ order, home_left: null, home_right: null }), /DISPLAY_SCHEMA/);
  }
  for (const value of [null, undefined, false, {}, { order: 'a' }]) assert.throws(() => normalizeDisplay(value), /DISPLAY_SCHEMA/);
});
test('home accounts must be listed, nullable and distinct', () => {
  for (const pair of [['missing', null], [null, 'missing'], [undefined, null], [1, null]]) assert.throws(() => normalizeDisplay({ order: ['a'], home_left: pair[0], home_right: pair[1] }), /DISPLAY_HOME_ACCOUNT/);
  assert.throws(() => normalizeDisplay({ order: ['a'], home_left: 'a', home_right: 'a' }), /DISPLAY_DUPLICATE_HOME/);
});
test('provider errors identify device refresh ownership and missing balance base URL', () => {
  assert.match(queryError('AUTH_REFRESH_DEVICE_REQUIRED'), /设备/);
  assert.match(queryError('BASE_URL_REQUIRED'), /地址/);
  assert.match(queryError('AUTH_REFRESH_RATE_LIMITED'), /频繁/);
});
