import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { createServer as createPortProbe } from 'node:net';
import { resolve } from 'node:path';
import { chromium } from 'playwright-core';
import { createServer } from 'vite';
import { exerciseFirmwareSync } from './sync-firmware-host.mjs';

// This exercises real mountSync orchestration against an explicitly simulated
// device and renderer. It does not open a serial port or contact real hardware.
const probe = createPortProbe();
await new Promise((resolve, reject) => { probe.once('error', reject); probe.listen(0, '127.0.0.1', resolve); });
const port = probe.address().port;
await new Promise((resolve, reject) => probe.close(error => error ? reject(error) : resolve()));
const server = await createServer({
  configFile: false,
  root: fileURLToPath(new URL('..', import.meta.url)),
  cacheDir: resolve(process.env.TEMP || fileURLToPath(new URL('../../workspace/tmp', import.meta.url)), '../cache/vite-sync-e2e'),
  optimizeDeps: { noDiscovery: true, include: [] },
  server: { host: '127.0.0.1', port, strictPort: true, hmr: false, watch: null },
  plugins: [{ name: 'sync-test-page', configureServer(vite) {
    vite.middlewares.use('/__sync_test', (_req, res) => {
      res.setHeader('Content-Type', 'text/html');
      res.end('<!doctype html><html><body>Simulated device synchronization regression</body></html>');
    });
  } }],
});
let browser;
try {
  await server.listen();
  const address = server.httpServer.address();
  assert(address && typeof address === 'object');
  const origin = `http://127.0.0.1:${address.port}`;
  console.log(`Simulated sync server: ${origin}`);
  browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
  console.log('Headless browser ready');

  async function scenario(mode) {
    const context = await browser.newContext();
    try {
      const page = await context.newPage();
      await page.route('**/*', route => route.request().url().startsWith(origin) ? route.continue() : route.abort());
      const confirmations = [];
      page.on('dialog', dialog => {
        confirmations.push(dialog.message());
        return dialog.accept();
      });
      await page.goto(origin + '/__sync_test');
      const outcome = await page.evaluate(async mode => {
        const { resolveDraftLayouts } = await import('/src/device-layouts.ts');
        const { runtimeValue, snapshotSignature } = await import('/src/sync-state.ts');
        const { mountSync } = await import('/src/sync.ts');
        const cards = resolveDraftLayouts('deepseek', {});
        const account = { id: 'acc_fixture', provider: 'deepseek', account_name: 'fixture@example.test',
          remark: '', enabled: true, deploy_enabled: true };
        const original = { metadata: account, cards, bundle: { runtime_abi: 2,
          script: 'return function() return {} end', layout: cards.side, hosts: ['fixture.invalid'], interval_seconds: 300 } };
        const changed = structuredClone(original);
        if (mode === 'writes-busy' || mode === 'lost-activation' || mode === 'interrupted-retry') {
          changed.metadata = { ...account, remark: 'updated fixture' };
          changed.bundle.interval_seconds = 600;
        }

        if (mode.includes('draft')) changed.bundle.interval_seconds = 600;
        let metadata = { ...account, revision: 1 };
        if (mode.startsWith('push-draft')) metadata = { ...metadata, remark: 'device change', revision: 2 };
        let bundle = { revision: 1, value: runtimeValue(original.bundle) };
        if (mode === 'pull-unconfigured') bundle = { revision: 0, value: null };
        let layouts = { revision: 1, value: cards };
        if (mode === 'writes-busy' || mode === 'lost-activation' || mode === 'interrupted-retry') layouts = { revision: 0, value: null };
        let candidate = { revision: 0, value: null };
        const operations = [], reports = [], credentialRequests = [], authTasks = [], metrics = [], conflicts = [];
        let profileDraft = mode.includes('draft') ? { account_name: 'unsaved name', remark: 'unsaved remark' } : undefined;
        let merges = 0;
        const busy = new Set(mode === 'writes-busy' ? ['account.put', 'record.put', 'candidate.activate', 'cards.put'] : []);
        const seed = { fixture_board: { accounts: { acc_fixture: {
          signature: snapshotSignature(original), accountRevision: 1, bundleRevision: 1 } } } };
        localStorage.setItem('aqm.sync-baselines.v1', JSON.stringify(seed));
        let activePath = 'fixture-hid';
        let loseActivation = mode === 'lost-activation';
        let fixtureDevice = 'fixture_board';
        let interrupt = mode === 'interrupted-retry';
        let copies = 0;
        let statusCode;
        window.__TAURI_INTERNALS__ = { invoke: async (command, values) => {
          if (command === 'credential_transfer') {
            credentialRequests.push(values);
            if (values.deviceId !== 'fixture_board' || values.account !== account.id) throw Error('Wrong credential target');
            const changed = mode === 'static-key-change' && copies++ === 0;
            return { owner: 'desktop', revision: changed ? 2 : 1, changed };
          }
          if (command === 'credential_status') {
            if (mode === 'pull-auth-busy') throw 'AUTH_BUSY';
            if (mode === 'pull-missing') return { state: 'missing' };
            return { owner: 'desktop', approval_version: 'c'.repeat(64) };
          }
          if (command === 'credential_pull_access') {
            credentialRequests.push(values);
            return { owner: 'device' };
          }
          if (command !== 'device_request') throw Error('Unexpected IPC ' + command);
          const { request } = values;
          if (values.expectedDeviceId && values.expectedDeviceId !== fixtureDevice) throw Error('DEVICE_ID_MISMATCH');
          operations.push({ ...request });
          if (busy.delete(request.op)) return { ok: false, error: 'QUERY_BUSY' };
          let result;
          switch (request.op) {
            case 'hello':
              result = { protocol: mode === 'legacy' ? 2 : 3, device_id: fixtureDevice, max_accounts: 16,
                capabilities: { account_registry: true, account_display_privacy: true, query_runtime: true,
                  card_layout_v3: true, dual_card_layout: true, deferred_bundle_activation: true,
                  large_card_layout: true, card_date_time_colon: true } };
              break;
            case 'account.list': result = { accounts: [metadata] }; break;
            case 'account.put':
              if (request.revision !== metadata.revision) throw Error('Unexpected account CAS');
              metadata = { ...request.value, revision: metadata.revision + 1 };
              result = { revision: metadata.revision };
              break;
            case 'record.get':
              result = request.kind === 'bundle' ? bundle : candidate;
              break;
            case 'record.put':
              if (request.kind !== 'candidate' || request.revision !== candidate.revision || Object.hasOwn(request.value, 'layout'))
                throw Error('Unexpected candidate request');
              candidate = { revision: candidate.revision + 1, value: request.value };
              if (interrupt) { interrupt = false; fixtureDevice = 'other_board'; throw Error('DEVICE_TIMEOUT'); }
              result = { revision: candidate.revision };
              break;
            case 'candidate.activate':
              if (request.revision !== bundle.revision || request.candidate_revision !== candidate.revision ||
                  request.account_revision !== metadata.revision || request.auth_revision !== 1 || request.deferred !== true)
                throw Error('Unexpected activation request');
              bundle = { revision: bundle.revision + 1, value: candidate.value };
              if (loseActivation) { loseActivation = false; throw Error('DEVICE_TIMEOUT'); }
              result = { revision: bundle.revision };
              break;
            case 'cards.get': result = layouts; break;
            case 'query.result': result = mode === 'pull-older' ? { ok: true, queried_at: 1000, data: { metrics: [] } } : { ok: false }; break;
            case 'cards.put':
              if (request.revision !== layouts.revision || !request.value.side || !request.value.stack) throw Error('Expected both layouts');
              layouts = { revision: layouts.revision + 1, value: request.value };
              result = { revision: layouts.revision };
              break;
            default: throw Error('Unexpected request ' + request.op);
          }
          return { ok: true, result };
        } };
        document.addEventListener('aqm-sync-report', event => reports.push(event.detail));
        document.addEventListener('aqm-task', event => authTasks.push(event.detail));
        document.addEventListener('aqm-metrics', event => metrics.push(event.detail));
        const unchecked = { ...original, metadata: { ...account, id: 'acc_unchecked', deploy_enabled: false } };
        const sync = mountSync({ path: () => activePath, snapshots: () => mode === 'writes-busy' ? [changed, unchecked] : [changed],
          ...(mode === 'writes-busy' ? {
            display: () => { throw Error('Account push read the home arrangement'); },
            mergeDisplay: () => { throw Error('Account push overwrote the home arrangement'); },
          } : {}),
          merge: async (_snapshot, replace) => {
          if (!mode.includes('draft')) throw Error('Unexpected merge');
          merges++;
          if (replace) profileDraft = undefined;
        }, work: fn => fn(), message: () => {}, profileDraft: () => profileDraft,
          quotaTime: () => mode === 'pull-older' ? 2_000_000 : undefined,
          resolveConflict: async conflict => {
            conflicts.push(conflict);
            if (mode.endsWith('changed')) profileDraft = { ...profileDraft, remark: 'changed during dialog' };
            return mode.endsWith('device') || mode.endsWith('changed') ? 'device' : mode.endsWith('cancel') ? 'cancel' : mode.includes('draft') ? 'skip' : 'local';
          } });
        try {
          if (mode.startsWith('pull-')) await sync.pullAll();
          else if (mode === 'writes-busy') {
            const reported = new Promise(resolve => document.addEventListener('aqm-sync-report', resolve, { once: true }));
            document.dispatchEvent(new Event('aqm-push-accounts'));
            await reported;
          } else await sync.pushAccount(account.id);
          if (mode === 'static-key-change') await sync.pushAccount(account.id);
          if (mode === 'interrupted-retry') { fixtureDevice = 'fixture_board'; await sync.pushAccount(account.id); }
        } catch (error) {
          statusCode = String(error);
        }
        return { reports, operations, credentialRequests, authTasks, metrics, conflicts, statusCode, profileDraft, merges,
          legacy: JSON.parse(localStorage.getItem('aqm.sync-baselines.v1')),
          current: JSON.parse(localStorage.getItem('aqm.sync-baselines.v2')) };
      }, mode);
      return { ...outcome, confirmations };
    } finally {
      await context.close();
    }
  }

  const keyUpdate = await scenario('static-key-change');
  assert.deepEqual(keyUpdate.reports.map(report => report.items[0].status), ['success', 'same']);
  assert.equal(keyUpdate.credentialRequests.length, 2);
  assert.ok(keyUpdate.credentialRequests.every(request => Object.keys(request).sort().join(',') === 'accessOnly,account,approvalVersion,deviceId,path' && request.approvalVersion === 'c'.repeat(64) && !request.accessOnly));
  assert.ok(keyUpdate.operations.every(request => ['hello', 'account.list', 'record.get', 'cards.get'].includes(request.op)));
  assert.deepEqual(keyUpdate.current.fixture_board.accounts, keyUpdate.legacy.fixture_board.accounts);
  console.log('PASS static API key update is synchronized independently of runtime and card changes');

  const writesBusy = await scenario('writes-busy');
  assert.deepEqual(writesBusy.reports[0].items.map(item => [item.id, item.status]), [
    ['acc_fixture', 'success'], ['acc_unchecked', 'skipped'],
  ]);
  assert(!writesBusy.operations.some(op => op.id === 'acc_unchecked' || op.op.startsWith('display.')));
  for (const op of ['account.put', 'record.put', 'candidate.activate', 'cards.put']) {
    const attempts = writesBusy.operations.filter(request => request.op === op);
    assert.equal(attempts.length, 2);
    assert.deepEqual(attempts[0], attempts[1]);
  }
  console.log('PASS known busy responses retry with unchanged conditional writes');

  const lost = await scenario('lost-activation');
  assert.equal(lost.reports[0].items[0].status, 'success');
  assert.equal(lost.operations.filter(request => request.op === 'candidate.activate').length, 1);
  assert.equal(lost.current.fixture_board.accounts.acc_fixture.bundleRevision, 2);
  assert.deepEqual(lost.current.fixture_board.pendingPushes, {});
  assert.ok(lost.operations.some(request => request.op === 'cards.put'));
  console.log('PASS lost activation acknowledgment is confirmed by reading the active bundle');

  const legacy = await scenario('legacy');
  assert.match(legacy.statusCode, /0\.14/);
  assert.deepEqual(legacy.operations.map(request => request.op), ['hello']);
  assert.equal(legacy.current, null);
  console.log('PASS incompatible firmware is rejected before any account mutation');

  const authBusy = await scenario('pull-auth-busy');
  assert.equal(authBusy.reports[0].items[0].status, 'failed');
  assert.deepEqual(authBusy.credentialRequests, []);
  assert.match(authBusy.authTasks[0].message, /暂时无法核验桌面凭据归属/);
  const missing = await scenario('pull-missing');
  assert.equal(missing.reports[0].items[0].status, 'failed');
  assert.deepEqual(missing.credentialRequests, []);
  assert.match(missing.reports[0].items[0].authentication, /补充密钥/);
  console.log('PASS reading a key account does not ask the device for an access token');

  const interrupted = await scenario('interrupted-retry');
  assert.deepEqual(interrupted.reports.map(report => report.items[0].status), ['failed', 'success']);
  assert.equal(interrupted.operations.filter(request => request.op === 'record.put').length, 1);
  assert.equal(interrupted.operations.filter(request => request.op === 'candidate.activate').length, 1);
  assert.match(interrupted.reports[0].items[0].configuration, /账号资料已写入/);
  assert.deepEqual(interrupted.current.fixture_board.pendingPushes, {});
  console.log('PASS same-path device switch stops interrupted push and retry reconciles the staged candidate');

  const older = await scenario('pull-older');
  const unconfigured = await scenario('pull-unconfigured');
  assert.match(unconfigured.confirmations[0], /纳入 0 项；跳过 1 项/);
  assert.match(unconfigured.confirmations[0], /缺少已启用的配置，跳过/);
  assert.equal(unconfigured.reports[0].items[0].status, 'skipped');
  assert.deepEqual(older.metrics, []);
  assert.match(older.reports[0].items[0].quota, /较旧/);
  const draft = await scenario('pull-draft');
  assert.equal(draft.reports[0].items[0].status, 'conflict');
  assert.match(draft.conflicts[0].reason, /账号资料草稿：账号名称、备注/);
  for (const direction of ['push', 'pull']) {
    for (const choice of ['skip', 'cancel', 'device', 'changed']) {
      const result = await scenario(`${direction}-draft-${choice}`);
      assert.match(result.confirmations[0], /账号资料草稿：账号名称、备注/);
      assert.match(result.conflicts[0].reason, /账号资料草稿：账号名称、备注/);
      assert.equal(result.merges, choice === 'device' ? 1 : 0);
      if (choice === 'device') assert.equal(result.profileDraft, undefined);
      else assert.equal(result.profileDraft.remark, choice === 'changed' ? 'changed during dialog' : 'unsaved remark');
      if (choice === 'changed') assert.match(result.reports[0].items[0].detail, /草稿发生变化/);
    }
  }
  console.log('PASS older device quota is retained and unsaved draft requires a conflict choice');
  if (process.env.AQM_SYNC_FIRMWARE_HOST || process.env.AQM_SYNC_DESKTOP_TEST) {
    await exerciseFirmwareSync(browser, origin);
  }
} finally {
  if (browser) await browser.close();
  await server.close();
}
