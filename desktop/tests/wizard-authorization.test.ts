import test from 'node:test';
import assert from 'node:assert/strict';
import { wizardAuthorization, type WizardOAuthStart } from '../src/wizard-authorization.ts';
import { createWizardDraft } from '../src/wizard.ts';

test('closing while start awaits owns and cancels the late session', async () => {
  let resolve!: (value: WizardOAuthStart) => void;
  const cancelled: string[] = [];
  const draft = createWizardDraft('codex');
  const auth = wizardAuthorization({
    oauthStart: () => new Promise<WizardOAuthStart>(r => { resolve = r; }),
    oauthCancel: async session => { cancelled.push(session); },
    oauthFinish: async () => { throw Error('must not finish'); },
  });
  const start = auth.start(draft);
  await auth.cancel(draft);
  resolve({ session: 'late-session', mode: 'loopback' }); await start;
  assert.deepEqual(cancelled, ['late-session']);
  assert.equal(draft.session, undefined);
});

test('terminal failure releases session and supports a new authorization', async () => {
  let starts = 0;
  const cancelled: string[] = [];
  const auth = wizardAuthorization({
    oauthStart: async () => ({ session: 'session-' + ++starts, mode: 'manual' }),
    oauthCancel: async session => { cancelled.push(session); },
    oauthFinish: async () => ({ state: 'error', error: 'OAUTH_EXPIRED' }),
  });
  const draft = createWizardDraft('claude');
  await auth.start(draft);
  await assert.rejects(auth.check(draft), /超时/);
  assert.equal(draft.session, undefined);
  await auth.start(draft);
  assert.equal(draft.session, 'session-2');
  assert.deepEqual(cancelled, ['session-1']);
});

test('cancellation suppresses an in-flight completion and retains failed cancellation for retry', async () => {
  let finish!: (value: any) => void;
  let failCancel = true;
  const draft = createWizardDraft('codex');
  const auth = wizardAuthorization({
    oauthStart: async () => ({ session: 'session', mode: 'loopback' }),
    oauthFinish: () => new Promise(r => { finish = r; }),
    oauthCancel: async () => { if (failCancel) throw Error('IPC unavailable'); },
  });
  await auth.start(draft);
  const check = auth.check(draft);
  await assert.rejects(auth.cancel(draft), /IPC unavailable/);
  assert.equal(draft.session, 'session');
  finish({ state: 'complete', identity_hint: 'late@example.test' });
  assert.equal(await check, undefined);
  failCancel = false; await auth.cancel(draft);
  assert.equal(draft.session, undefined);
});

test('localhost authorization polls once at a time and records receipt while exchange is pending', async () => {
  const draft = createWizardDraft('antigravity');
  let ready!: (value: any) => void;
  const requests: Array<string | undefined> = [];
  const auth = wizardAuthorization({
    oauthStart: async () => ({ session: 'loopback-session', mode: 'loopback' }),
    oauthCancel: async () => {},
    oauthFinish: async (_session, callback) => {
      requests.push(callback);
      if (requests.length === 1) return new Promise(resolve => { ready = resolve; });
      return { state: 'complete' };
    },
  });
  await auth.start(draft);
  assert.equal(auth.canPoll(draft), true);
  const status = auth.check(draft);
  assert.equal(auth.check(draft), status);
  ready({ state: 'waiting', callback_received: true });
  assert.equal(await status, false);
  assert.equal(draft.oauthCallbackReceived, true);
  assert.equal(draft.oauthComplete, undefined);
  assert.equal(await auth.check(draft), true);
  assert.deepEqual(requests, [undefined, undefined]);
  assert.equal(auth.canPoll(draft), false);
  assert.equal(draft.session, 'loopback-session'); // validation and save still use it
});

test('manual Claude starts polling only after submitting a valid browser callback', async () => {
  const draft = createWizardDraft('claude');
  const inputs: Array<string | undefined> = [];
  const auth = wizardAuthorization({
    oauthStart: async () => ({ session: 'manual-session', mode: 'manual' }),
    oauthCancel: async () => {},
    oauthFinish: async (_session, callback) => {
      inputs.push(callback);
      return callback ? { state: 'waiting', callback_received: true } : { state: 'complete' };
    },
  });
  await auth.start(draft);
  assert.equal(auth.canPoll(draft), false);
  draft.callback = 'synthetic-code#synthetic-state';
  assert.equal(await auth.check(draft, draft.callback), false);
  assert.equal(draft.callback, undefined);
  assert.equal(auth.canPoll(draft), true);
  assert.equal(await auth.check(draft), true);
  assert.deepEqual(inputs, ['synthetic-code#synthetic-state', undefined]);
});
