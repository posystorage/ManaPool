import assert from 'node:assert/strict';
import test from 'node:test';
import {
  canReclaim, confirmDeviceRemoval, confirmLocalRemoval, credentialStatus, CredentialBackupPoll,
  credentialOwnershipError, mayHaveDeviceRefresh, reclaimUnavailableReason, type ConfirmRemoval,
} from '../src/credential-ownership.ts';

test('credential status keeps only non-secret metadata and distinguishes the five ownership states', () => {
  for (const owner of ['desktop', 'device', 'transfer_pending', 'reclaim_pending', 'device_removed'] as const) {
    assert.deepEqual(credentialStatus({ owner, device_id: 'fixture', backup_count: 2, backup_revision: 7, refresh_token: 'synthetic-private' }), {
      owner, device_id: 'fixture', backup_count: 2, backup_revision: 7,
    });
  }
  assert.deepEqual(credentialStatus({ owner: 'unknown', backup_count: -1, backup_revision: 3.2 }), {});
});

test('device removal uses remote metadata and conservatively handles older OAuth firmware', () => {
  const device = { owner: 'device' as const, device_id: 'a', device_refresh_bound: true, backup_count: 3 };
  assert.equal(canReclaim(device, 'a'), true);
  assert.equal(canReclaim(device, 'b'), false);
  assert.equal(canReclaim({ owner: 'desktop', device_id: 'a' }, 'a'), false);
  assert.equal(mayHaveDeviceRefresh(false, device, 'a', { has_refresh_token: true }), false);
  assert.equal(mayHaveDeviceRefresh(true, device, 'a', { has_refresh_token: false }), false);
  assert.equal(mayHaveDeviceRefresh(true, device, 'a', { has_refresh_token: false, frozen: true }), true);
  assert.equal(mayHaveDeviceRefresh(true, { owner: 'reclaim_pending', device_id: 'a' }, 'a', { has_refresh_token: false, reclaimed: true }), true);
  assert.equal(mayHaveDeviceRefresh(true, { owner: 'desktop' }, 'a'), true);
});

test('only a bound handoff enables reclaim and the unavailable reason is actionable', () => {
  const accessOnly = credentialStatus({ owner: 'device', device_id: 'a', device_refresh_bound: false });
  assert.equal(canReclaim(accessOnly, 'a'), false);
  assert.match(reclaimUnavailableReason(accessOnly, 'a', true)!, /没有.*设备移交记录/);
  const transferred = credentialStatus({ owner: 'transfer_pending', device_id: 'a', device_refresh_bound: true });
  assert.equal(canReclaim(transferred, 'a'), true);
  assert.match(reclaimUnavailableReason(transferred, 'b', true)!, /请连接/);
  assert.match(reclaimUnavailableReason(transferred, 'a', false)!, /固件.*备份与取回/);
  assert.equal(reclaimUnavailableReason(transferred, 'a', true), undefined);
  assert.match(credentialOwnershipError('TRANSFER_NOT_CONFIRMED'), /继续原移交，再取回/);
});

test('taking back credentials gives an actionable message for firmware without backup support', () => {
  const message = credentialOwnershipError(new Error('FIRMWARE_CREDENTIAL_BACKUP_REQUIRED synthetic-private'));
  assert.match(message, /固件.*备份和取回.*升级固件/);
  assert.doesNotMatch(message, /FIRMWARE_|synthetic-private/);
});

test('both destructive flows require two confirmations and cancellation remains safe', async () => {
  type Choice = Awaited<ReturnType<ConfirmRemoval>>;
  const prompts: Parameters<ConfirmRemoval>[] = [];
  const ask = (...choices: Choice[]): ConfirmRemoval => async (...prompt) => {
    prompts.push(prompt);
    return choices.shift() ?? 'cancel';
  };
  assert.equal(await confirmLocalRemoval(ask('cancel'), 'fixture'), false);
  assert.equal(prompts.length, 1);
  assert.equal(await confirmLocalRemoval(ask('continue', 'cancel'), 'fixture'), false);
  assert.equal(await confirmLocalRemoval(ask('continue', 'continue'), 'fixture'), true);
  assert.deepEqual(await confirmDeviceRemoval(ask('reclaim', 'cancel'), 'fixture', true, true), null);
  assert.deepEqual(await confirmDeviceRemoval(ask('reclaim', 'continue'), 'fixture', true, true), { reclaim: true });
  assert.deepEqual(await confirmDeviceRemoval(ask('skip', 'continue'), 'fixture', true, true), { reclaim: false });
  assert.match(prompts.at(-1)![1], /可能已经失效.*重新授权/);
  assert.deepEqual(await confirmDeviceRemoval(ask('reclaim', 'continue'), 'fixture', true, false), null);
  assert.deepEqual(await confirmDeviceRemoval(ask('continue', 'continue'), 'fixture', false, false), { reclaim: false });
});

test('credential backup polling serializes owners and drops work after connection changes', async () => {
  let target = { path: 'mock-hid-a', deviceId: 'a', generation: 1 };
  let paused = false;
  const calls: string[] = [];
  let finishStatus!: () => void;
  let pauseOneStatus = false;
  const poll = new CredentialBackupPoll({
    target: () => target,
    paused: () => paused,
    accounts: () => ['desktop', 'first', 'other', 'access_only', 'transfer', 'pending', 'second'],
    status: async id => {
      if (pauseOneStatus) {
        pauseOneStatus = false;
        await new Promise<void>(resolve => { finishStatus = resolve; });
      }
      if (id === 'desktop') return { owner: 'desktop' };
      if (id === 'transfer') return { owner: 'transfer_pending', device_id: 'a', device_refresh_bound: true };
      if (id === 'pending') return { owner: 'reclaim_pending', device_id: 'a' };
      return { owner: 'device', device_id: id === 'other' ? 'b' : 'a', device_refresh_bound: id !== 'access_only' };
    },
    sync: async (id, path) => { calls.push(`${path}/${id}`); },
  });
  const inFlight = poll.tick();
  assert.equal(poll.tick(), inFlight);
  await poll.idle();
  assert.deepEqual(calls, ['mock-hid-a/first', 'mock-hid-a/transfer', 'mock-hid-a/second']);
  paused = true;
  await poll.tick();
  assert.equal(calls.length, 3);
  paused = false;
  pauseOneStatus = true;
  const stale = poll.tick();
  target = { path: 'mock-hid-b', deviceId: 'b', generation: 2 };
  finishStatus();
  await stale;
  assert.equal(calls.length, 3);
  await poll.tick();
  assert.deepEqual(calls.slice(3), ['mock-hid-b/other']);
});
