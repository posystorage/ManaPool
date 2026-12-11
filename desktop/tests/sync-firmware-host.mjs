import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdtemp } from 'node:fs/promises';
import { join } from 'node:path';
import { createInterface } from 'node:readline';

// The browser uses the production sync orchestrator, Rust account-list reader
// and C management dispatcher. Only the wire and credential vault are fixtures.
export async function exerciseFirmwareSync(browser, origin) {
  const { AQM_SYNC_DESKTOP_TEST, AQM_SYNC_FIRMWARE_HOST, AQM_TEST_OUTPUT } = process.env;
  assert(AQM_SYNC_DESKTOP_TEST && AQM_SYNC_FIRMWARE_HOST && AQM_TEST_OUTPUT);
  const cwd = await mkdtemp(join(AQM_TEST_OUTPUT, 'accounts32-'));
  const bridge = spawn(AQM_SYNC_DESKTOP_TEST, [
    'account_list::tests::browser_sync_bridge', '--exact', '--ignored', '--nocapture',
  ], { cwd, stdio: ['pipe', 'pipe', 'inherit'] });
  const closed = once(bridge, 'close');
  const lines = createInterface({ input: bridge.stdout })[Symbol.asyncIterator]();
  let chain = Promise.resolve();
  function dispatch(request) {
    const reply = chain.then(async () => {
      bridge.stdin.write(JSON.stringify(request) + '\n');
      for (;;) {
        const line = await lines.next();
        assert(!line.done, 'Firmware host stopped before replying');
        const start = line.value.indexOf('AQM_REPLY ');
        if (start >= 0) return JSON.parse(line.value.slice(start + 'AQM_REPLY '.length));
      }
    });
    chain = reply;
    return reply;
  }
  const context = await browser.newContext();
  try {
    const page = await context.newPage();
    await page.exposeFunction('hostRequest', dispatch);
    page.on('dialog', dialog => dialog.accept());
    await page.goto(origin + '/__sync_test');
    const result = await page.evaluate(async () => {
      const { mountSync } = await import('/src/sync.ts');
      const { resolveDraftLayouts } = await import('/src/device-layouts.ts');
      const { canonical } = await import('/src/sync-state.ts');
      const cards = resolveDraftLayouts('deepseek', {});
      const make = i => ({
        metadata: { id: 'capacity_' + i, account_name: String(i).padEnd(192, '\\'),
          remark: String(i).padEnd(192, '"'), provider: 'deepseek', enabled: true, deploy_enabled: true },
        cards,
        bundle: { runtime_abi: 2, script: 'return {}', layout: cards.side,
          hosts: ['example.invalid'], interval_seconds: 300 },
      });
      const expected = Array.from({length: 32}, (_, i) => make(i));
      const snapshot = expected[31];
      snapshot.delivery = 'snapshot';
      snapshot.bundle.snapshot_only = true;
      snapshot.bundle.hosts = ['snapshot.invalid'];
      snapshot.sample = {queried_at:1800000000, data:{metrics:[{tag:'balance.CNY.total_balance', value:15, unit:'CNY'}]}};
      let local = structuredClone(expected);
      const reports = [];
      document.addEventListener('aqm-sync-report', e => reports.push(e.detail));
      window.__TAURI_INTERNALS__ = { invoke: async (cmd, args) => {
        if (cmd === 'device_request') return window.hostRequest(args.request);
        if (cmd === 'credential_status') return { owner: 'desktop', state: 'ready' };
        if (cmd === 'credential_transfer') {
          if (args.account === snapshot.metadata.id) throw Error('unexpected snapshot credential transfer');
          const reply = await window.hostRequest({ op:'credential.copy_static', id: args.account,
            device_id: args.deviceId, revision: 0, transfer_id: 'test-' + args.account,
            value: { api_key: 'SYNTHETIC' } });
          if (!reply.ok) throw Error(reply.error);
          return { revision: reply.result.revision, owner: 'desktop', changed: true };
        }
        throw Error('Unexpected test IPC ' + cmd);
      } };
      const deviceId = (await window.hostRequest({op:'hello'})).result.device_id;
      const sync = mountSync({ path: () => 'fixture', target:() => ({id:deviceId,generation:1}), snapshots: () => local,
        merge: async s => { local.push(s); }, work: f => f(), message: () => {},
        resolveConflict: async () => 'device' });
      await sync.pushAll();
      const pushed = reports.at(-1).items;
      const failures = pushed.filter(i => i.status !== 'success');
      if (failures.length) throw Error(JSON.stringify(failures[0]));
      const snapshotRead = async () => (await window.hostRequest({op:'query.result',id:snapshot.metadata.id,device_id:deviceId})).result;
      const initial = await snapshotRead();
      if (initial?.source !== 'desktop_snapshot' || initial.queried_at !== 1800000000) throw Error('snapshot not stored');
      local[31].sample.queried_at++;
      await sync.refreshSnapshot(local[31]);
      if ((await snapshotRead()).queried_at !== 1800000001) throw Error('snapshot auto update failed');
      local.push(make(32));
      let overflow = '';
      try { await sync.pushAll(); } catch (error) { overflow = String(error); }
      local = [];
      await sync.pullAll();
      const pulled = reports.at(-1).items;
      const matches = local.length === expected.length && expected.every(wanted => {
        const item = local.find(s => s.metadata.id === wanted.metadata.id);
        return item?.metadata.account_name === wanted.metadata.account_name &&
          item.metadata.remark === wanted.metadata.remark && item.bundle.script === wanted.bundle.script &&
          canonical(item.cards) === canonical(wanted.cards);
      });
      return { pushed: pushed.length, pulled: pulled.filter(i => i.configuration === '已读取').length, overflow, matches };
    });
    assert.equal(result.pushed, 32);
    assert.match(result.overflow, /最多支持32个账号/);
    assert.equal(result.pulled, 32);
    assert.equal(result.matches, true);
    console.log('PASS firmware/desktop round trip: 32 accounts, long metadata, credentials, scripts, both layouts and 33rd-account rejection');
  } finally {
    bridge.stdin.end();
    await context.close();
    const [code] = await closed;
    assert.equal(code, 0, 'Native sync bridge failed');
  }
}
