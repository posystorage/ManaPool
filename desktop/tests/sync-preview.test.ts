import test from 'node:test';
import assert from 'node:assert/strict';
import { PreviewReads, SyncPreview } from '../src/sync-preview.ts';

test('idle checks renew silently, wait on busy operations and stop on disconnect', async t => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  let input: string | undefined = 'device-a';
  let busy = true, checks = 0, clears = 0;
  const preview = new SyncPreview({
    key: () => input ? { deployment: input, arrangement: '' } : undefined, paused: () => busy, clear: () => { ++clears; },
    check: async current => { assert.ok(current()); ++checks; },
  });
  preview.update();
  preview.update();
  t.mock.timers.tick(250);
  assert.equal(checks, 0);
  busy = false;
  t.mock.timers.tick(500);
  await Promise.resolve();
  assert.equal(checks, 1);
  t.mock.timers.tick(59_999);
  preview.update();
  assert.equal(checks, 1);
  t.mock.timers.tick(1);
  await Promise.resolve();
  assert.equal(checks, 2);
  assert.equal(clears, 1);
  input = undefined;
  preview.update();
  t.mock.timers.tick(120_000);
  assert.equal(clears, 2);
  assert.equal(checks, 2);
});

test('credential invalidation supersedes pending checks even with unchanged public inputs', async t => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const requests: { current: () => boolean; reject: (error: Error) => void }[] = [];
  const errors: unknown[] = [];
  const preview = new SyncPreview({
    key: () => ({ deployment: 'same-id', arrangement: '' }), paused: () => false, clear: error => { if (error) errors.push(error); },
    check: current => new Promise<void>((_, reject) => requests.push({ current, reject })),
  });
  preview.update();
  t.mock.timers.tick(250);
  preview.update(true);
  t.mock.timers.tick(250);
  assert.equal(requests[0].current(), false);
  assert.equal(requests[1].current(), true);
  requests[0].reject(Error('outdated'));
  const failure = Error('current');
  requests[1].reject(failure);
  await Promise.resolve();
  assert.deepEqual(errors, [failure]);
  preview.suspend();
  t.mock.timers.tick(60_000);
  assert.equal(requests.length, 2);
});

test('both directions reuse successful reads only for one pass and one account', async () => {
  let calls = 0;
  const reads = new PreviewReads();
  const read = async () => ++calls;
  const a = { op: 'cards.get', id: 'a' };
  await assert.rejects(reads.read(a, async () => { throw Error('busy'); }));
  assert.equal(await reads.read(a, read), 1);
  assert.equal(await reads.read({ ...a }, read), 1);
  assert.equal(await reads.read({ ...a, id: 'b' }, read), 2);
  assert.equal(await new PreviewReads().read(a, read), 3);
});

test('identity is reusable only while the same preview uses already checked records', async () => {
  const reads = new PreviewReads();
  let checks = 0;
  const check = async () => { checks++; };
  await reads.read({ op: 'hello' }, async () => 'A');
  await reads.verify(check);
  await reads.read({ op: 'hello' }, async () => assert.fail('duplicate hello'));
  await reads.verify(check);
  assert.equal(checks, 1);
  await reads.read({ op: 'display.get' }, async () => ({}));
  await reads.verify(check);
  assert.equal(checks, 2);
  await assert.rejects(reads.read({ op: 'cards.get' }, async () => { throw Error('busy'); }));
  await assert.rejects(reads.verify(async () => { throw Error('DEVICE_ID_MISMATCH'); }));
  await reads.verify(check);
  assert.equal(checks, 3);
});
