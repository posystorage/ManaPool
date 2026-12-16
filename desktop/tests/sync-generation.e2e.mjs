import assert from 'node:assert/strict';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';
import { createServer } from 'vite';

const server = await createServer({
  configFile: false, root: fileURLToPath(new URL('..', import.meta.url)),
  cacheDir: resolve(process.env.TEMP, '../cache/vite-sync-generation'),
  optimizeDeps: { noDiscovery: true, include: [] },
  server: { host: '127.0.0.1', port: 0, hmr: false, watch: null },
});
let browser;
try {
  await server.listen();
  const origin = `http://127.0.0.1:${server.httpServer.address().port}`;
  browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
  for (const reset of ['reconnect', 'ota']) {
    for (const [delayed, fail] of [['push', false], ['push', true], ['pull', false], ['pull', true]]) {
      const page = await browser.newPage();
      try {
        await page.route('**/*', route => {
          const url = new URL(route.request().url());
          if (url.origin !== origin) return route.abort();
          if (url.pathname === '/fixture') return route.fulfill({ contentType: 'text/html', body: '<!doctype html>' });
          return route.continue();
        });
        await page.goto(origin + '/fixture');
        const result = await page.evaluate(async ({ reset, delayed, fail }) => {
          const { mountSync } = await import('/src/sync.ts');
          const { resolveDraftLayouts } = await import('/src/device-layouts.ts');
          const cards = resolveDraftLayouts('deepseek', {});
          const metadata = { id: 'one', provider: 'deepseek', account_name: 'fixture', remark: '', enabled: true };
          const runtime = { runtime_abi: 2, script: 'return {}', hosts: ['fixture.invalid'], interval_seconds: 300 };
          const hello = { protocol: 3, device_id: 'board', max_accounts: 16, capabilities: {
            account_registry: true, account_display_privacy: true, query_runtime: true, card_layout_v3: true,
            dual_card_layout: true, deferred_bundle_activation: true, large_card_layout: true,
          } };
          const events = [], ops = [], unexpected = [], reports = [];
          const blocked = Promise.withResolvers(), release = Promise.withResolvers(), complete = Promise.withResolvers();
          const wait = promise => Promise.race([promise, new Promise((_, reject) =>
            setTimeout(() => reject(Error(JSON.stringify({ reset, delayed, fail, ops, events }))), 8000))]);
          let generation = 1, revision = 1, direction = 'push', held = false;
          document.addEventListener('aqm-sync-preview', ({ detail }) => {
            events.push(detail);
            if (detail.ready && detail.direction === 'push') direction = 'pull';
            if (detail.ready && detail.direction === 'pull') complete.resolve();
          });
          document.addEventListener('aqm-deployment-preview', ({ detail }) => events.push({ ...detail, direction: 'deploy' }));
          document.addEventListener('aqm-sync-report', ({ detail }) => reports.push(detail));
          document.addEventListener('aqm-device-accounts', () => unexpected.push('directory'));
          window.__TAURI_INTERNALS__ = { invoke: async (command, args) => {
            if (command === 'credential_status') return { owner: 'desktop' };
            const op = command === 'device_request' ? args.request.op : command;
            ops.push(op);
            if (!held && op === 'hello' && direction === delayed) {
              held = true;
              blocked.resolve();
              await release.promise;
              if (fail) throw Error('DEVICE_TIMEOUT');
            }
            let result;
            switch (op) {
              case 'hello': result = hello; break;
              case 'account.list': result = { accounts: [{ ...metadata, revision, remark: revision > 1 ? 'changed' : '' }] }; break;
              case 'cards.get': result = { revision, value: cards }; break;
              case 'record.get': result = { revision, value: args.request.kind === 'bundle' ? runtime : null }; break;
              default: unexpected.push(op); throw Error(op);
            }
            return { ok: true, result };
          } };
          const sync = mountSync({
            path: () => 'same-path', target: () => ({ id: 'board', generation }),
            snapshots: () => [{ metadata, bundle: { ...runtime, layout: cards.side }, cards }],
            merge: async () => unexpected.push('merge'), work: fn => fn(), message: () => {},
            resolveConflict: async () => { unexpected.push('conflict'); return 'skip'; },
          });
          const pulse = () => {
            for (const active of [true, false]) window.dispatchEvent(new CustomEvent('aqm-ota-active', { detail: active }));
          };
          await wait(blocked.promise);
          const old = events.splice(0).filter(e => e.ready);
          revision++;
          if (reset === 'ota') pulse();
          else { generation++; document.dispatchEvent(new Event('aqm-config')); }
          const cleared = events.splice(0);
          ops.length = 0;
          await wait(complete.promise);
          const fresh = events.splice(0), reads = ops.splice(0);
          release.resolve();
          await new Promise(resolve => setTimeout(resolve, 0)); // Drain the obsolete IPC continuation.
          const stale = { events: events.slice(), ops: ops.slice(), reports: reports.length, stored: localStorage.length };

          // Simulate a second client changing the registry, or OTA starting and ending inside confirmation.
          window.confirm = () => { if (reset === 'ota') pulse(); else revision++; return true; };
          const error = await sync.pushAll().then(() => '', e => e.message);
          return { old, cleared, fresh, reads, stale, unexpected, error };
        }, { reset, delayed, fail });
        assert.deepEqual(result.old.map(e => e.direction), delayed === 'push' ? [] : ['deploy', 'push']);
        if (delayed === 'pull') assert.match(result.old[1].details[0], /配置一致/);
        assert.ok(result.cleared.every(e => !e.ready));
        assert.deepEqual([...new Set(result.cleared.map(e => e.direction))].sort(), ['deploy', 'pull', 'push']);
        assert.deepEqual(result.fresh.map(e => e.direction), ['deploy', 'push', 'pull']);
        assert.ok(result.fresh.every(e => e.ready));
        assert.deepEqual(result.fresh[0].eligible, ['one']);
        for (const check of result.fresh.slice(1)) assert.match(check.details[0], /冲突/);
        for (const op of ['account.list', 'cards.get']) assert.equal(result.reads.filter(x => x === op).length, 1);
        // Initial identification, deployment eligibility and final pull check.
        assert.equal(result.reads.filter(x => x === 'hello').length, 3);
        assert.deepEqual(result.stale, { events: [], ops: [], reports: 0, stored: 0 });
        assert.deepEqual(result.unexpected, []);
        assert.match(result.error, reset === 'ota' ? /OTA_BUSY/ : /设备账号发生变化/);
      } finally { await page.close(); }
    }
  }
  console.log('PASS same-path reconnect and OTA discard delayed preview results and revalidate before writing');
} finally {
  await browser?.close();
  await server.close();
}
