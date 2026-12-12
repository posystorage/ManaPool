import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { resolve } from 'node:path';
import { chromium } from 'playwright-core';
import { createServer } from 'vite';

// Runs only against a simulated device; no serial port or real account is used.
const server = await createServer({ configFile: false, root: fileURLToPath(new URL('..', import.meta.url)),
  cacheDir: resolve(process.env.TEMP, '../cache/vite-sync-display'),
  optimizeDeps: { noDiscovery: true, include: [] },
  server: { host: '127.0.0.1', port: 0, hmr: false, watch: null },
  plugins: [{ name: 'fixture-page', configureServer(vite) {
    vite.middlewares.use('/__display_test', (_req, res) => { res.setHeader('Content-Type', 'text/html'); res.end('<!doctype html><html><body></body></html>'); });
  } }] });
let browser;
try {
  await server.listen();
  const origin = `http://127.0.0.1:${server.httpServer.address().port}`;
  browser = await chromium.launch({ channel: process.env.AQM_BROWSER ?? 'msedge', headless: true });
  for (const mode of ['schema', 'storage', 'timeout', 'identity', 'ota', 'display-only', 'conflict-change']) {
    for (const direction of ['push', 'pull']) {
      if (['display-only', 'conflict-change'].includes(mode) && direction === 'pull') continue;
      const context = await browser.newContext();
      try {
        const page = await context.newPage();
        await page.route('**/*', route => route.request().url().startsWith(origin) ? route.continue() : route.abort());
        page.on('dialog', dialog => dialog.accept());
        await page.goto(origin + '/__display_test');
        const result = await page.evaluate(async ({ mode, direction }) => {
          const { mountSync } = await import('/src/sync.ts');
          const { resolveDraftLayouts } = await import('/src/device-layouts.ts');
          const { runtimeValue } = await import('/src/sync-state.ts');
          const cards = resolveDraftLayouts('deepseek', {});
          const fixture = ['one', 'two'].map(id => ({ metadata: { id, provider: 'deepseek', account_name: id,
            remark: '', enabled: true, deploy_enabled: true }, cards, bundle: { runtime_abi: 2,
            script: 'return function() return {} end', layout: cards.side, hosts: ['fixture.invalid'], interval_seconds: 300 } }));
          const metadata = fixture.map(s => ({ ...s.metadata, revision: 1 }));
          const snapshots = direction === 'pull' ? [] : structuredClone(fixture);
          if (direction === 'push') snapshots[0].metadata.remark = 'desktop change';
          const ops = [], reports = [], previews = [], merges = [];
          let target = 'fixture';
          let displayRevision = 1;
          window.__TAURI_INTERNALS__ = { invoke: async (command, values) => {
            if (mode === 'display-only' && command !== 'device_request') throw Error('unexpected credential change');
            if (command === 'credential_transfer') return { owner: 'desktop', revision: 1, changed: false };
            if (command === 'credential_status') return { owner: 'desktop' };
            if (command !== 'device_request') throw Error('unexpected command');
            const req = values.request;
            ops.push(req.op);
            if (values.expectedDeviceId && values.expectedDeviceId !== target) throw Error('DEVICE_ID_MISMATCH');
            let result;
            switch (req.op) {
              case 'hello': result = { protocol: 3, device_id: target, max_accounts: 16, capabilities: {
                account_registry: true, account_display_privacy: true, query_runtime: true, card_layout_v3: true,
                dual_card_layout: true, deferred_bundle_activation: true, display_settings: true,
                large_card_layout: true, card_date_time_colon: true } }; break;
              case 'account.list': result = { accounts: structuredClone(metadata) }; break;
              case 'account.put': {
                const index = metadata.findIndex(m => m.id === req.id);
                if (index < 0 || req.revision !== metadata[index].revision) throw Error('unexpected account revision');
                metadata[index] = { ...req.value, revision: req.revision + 1 };
                result = { revision: req.revision + 1 }; break;
              }
              case 'record.get': result = { revision: 1, value: runtimeValue(fixture.find(s => s.metadata.id === req.id).bundle) }; break;
              case 'cards.get': result = { revision: 1, value: cards }; break;
              case 'query.result': result = { ok: true, queried_at: 2000, data: { metrics: [] } }; break;
              case 'display.put':
                if (mode !== 'display-only' || req.value.home_left !== 'one' || req.value.home_right !== 'two') throw Error('wrong arrangement');
                result = {revision:1}; break;
              case 'display.get':
                if (mode === 'conflict-change') return {ok:true, result:{revision:displayRevision,value:{order:['two','one'],home_left:null,home_right:null}}};
                if (mode === 'display-only') return {ok:true, result:{revision:0,value:{order:[],home_left:null,home_right:null}}};
                if (mode === 'identity') { target = 'changed'; throw Error('DEVICE_ID_MISMATCH'); }
                if (mode === 'ota') { window.dispatchEvent(new CustomEvent('aqm-ota-active', { detail: true })); throw Error('STORAGE_READ_FAILED'); }
                if (mode === 'timeout') throw Error('DEVICE_TIMEOUT');
                if (mode === 'storage') return { ok: false, error: 'STORAGE_READ_FAILED' };
                result = { revision: 1, value: { order: 'invalid', home_left: null, home_right: null } }; break;
              default: throw Error('unexpected operation ' + req.op);
            }
            return { ok: true, result };
          } };
          document.addEventListener('aqm-sync-report', e => reports.push(e.detail));
          document.addEventListener('aqm-sync-preview', e => previews.push(e.detail));
          const sync = mountSync({ path: () => 'fixture-hid', target: () => ({ id: 'fixture', generation: 1 }),
            snapshots: () => snapshots, merge: async snapshot => { merges.push(snapshot.metadata.id); snapshots.push(snapshot); }, work: fn => fn(), message: () => {},
            display: () => ({ order: ['one', 'two'], home_left: 'one', home_right: 'two' }),
            mergeDisplay: () => { throw Error('unexpected display write'); }, resolveConflict: async () => {
              if (mode === 'conflict-change') ++displayRevision;
              return 'local';
            } });
          if (mode === 'schema' || mode === 'storage') await new Promise((resolve, reject) => {
            const timeout = setTimeout(() => reject(Error('Sync preview did not finish')), 10000);
            const finish = ({ detail }) => {
              if (detail.direction !== 'pull' || (!detail.ready && !detail.summary.startsWith('预检失败'))) return;
              clearTimeout(timeout);
              document.removeEventListener('aqm-sync-preview', finish);
              resolve();
            };
            document.addEventListener('aqm-sync-preview', finish);
            document.dispatchEvent(new CustomEvent('aqm-route-changed', { detail: { page: 'devices', tab: 'home' } }));
          });
          let error;
          try { await (['display-only', 'conflict-change'].includes(mode) ? sync.applyHome() : direction === 'push' ? sync.pushAll() : sync.pullAll()); } catch (e) { error = String(e); }
          return { ops, reports, previews, error, merges, metadata };
        }, { mode, direction });
        if (mode === 'conflict-change') {
          assert.equal(result.ops.includes('display.put'), false);
          assert.match(result.reports[0].items[0].detail, /选择冲突期间设备主页安排发生变化/);
        } else if (mode === 'display-only') {
          assert.deepEqual(result.ops.filter(op => op.endsWith('.put')),['display.put']);
          assert.deepEqual(result.reports[0].items.map(item=>item.id),['__display__']);
          assert.equal(result.reports[0].items[0].status,'success');
        } else if (mode === 'schema' || mode === 'storage') {
          const preview = result.previews.find(p => p.direction === direction && p.ready);
          assert.match(preview?.summary ?? '', /主页安排：读取失败/);
          const items = result.reports[0].items;
          assert.deepEqual(items.filter(i => i.id !== '__display__').map(i => i.status), direction === 'pull' ? ['success', 'success'] : ['success', 'same'], JSON.stringify(items));
          if (direction === 'pull') assert.deepEqual(result.merges, ['one', 'two']);
          else {
            assert.equal(result.ops.filter(op => op === 'account.put').length, 1);
            assert.equal(result.metadata[0].remark, 'desktop change');
          }
          assert.equal(items.find(i => i.id === '__display__').status, 'failed');
          assert.equal(result.ops.includes('display.put'), false);
        } else {
          assert.ok(result.error || result.reports[0]?.status === 'failed', `${mode} must stop the batch`);
          assert.equal(result.reports[0]?.items.length ?? 0, 0);
        }
      } finally { await context.close(); }
    }
  }
  console.log('PASS display failures are isolated; disconnect, identity change and OTA stop the batch');
} finally {
  if (browser) await browser.close();
  await server.close();
}
