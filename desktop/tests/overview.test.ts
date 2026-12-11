import test from 'node:test';
import assert from 'node:assert/strict';
import { buildOverview, brandName, planTag, formatMetricValue, formatLocalDate, formatResetIn, metricLabel, timestampSeconds } from '../src/overview.ts';
import type { Account } from '../src/accounts.ts';
import type { MetricSummary, Provider } from '../src/model.ts';

const now = 1800000000;
const account = (provider: Provider): Account => ({ id: 'fixture', provider, account_name: 'Fixture', remark: '', enabled: true });
const quota = (tag: string, extra: Partial<MetricSummary> = {}): MetricSummary => ({ tag, label: tag, value: 65, unit: '%', remaining_percent: 65, reset_at: now + 3600, ...extra });
const context = { now, source: 'desktop_live', queryState: 'success' as const };
test('Codex summarizes only actual general periods and keeps all raw details', () => {
  const metrics = [quota('code_review.primary', { pool: 'code_review', window: '5H' }), quota('general.week', { pool: 'general', window: 'week' }), quota('general.day', { pool: 'general', period_seconds: 86400 }), quota('general.five', { pool: 'general', window: '5H' }), quota('general.unknown', { pool: 'general' }), { tag: 'credit.unknown', value: null, unit: 'credits' }];
  const view = buildOverview({ account: account('codex'), metrics, context });
  assert.equal(view.primary?.tag, 'general.five');
  assert.deepEqual(view.auxiliary.map(m => m.tag), ['general.day', 'general.week']);
  assert.deepEqual(view.details.map(m => m.tag), metrics.map(m => m.tag));
  assert.equal(view.details.at(-1)?.text, '--');
  assert.equal(view.primary?.label, '通用 · 5小时');
  assert(view.primary?.resetAt?.match(/^\d{4}-\d{2}-\d{2} \d{2}:\d{2}$/));
  assert.equal(view.primary?.resetIn, '1时0分后重置');
});
test('monthly and numeric windows never invent a 5-hour or weekly quota', () => {
  for (const extra of [{ window: 'month', period_seconds: 2592000 }, { window: '2592000s', period_seconds: 2592000 }, { window: '7200s', period_seconds: 7200 }]) {
    const view = buildOverview({ account: account('codex'), metrics: [quota('general.primary_window', { pool: 'general', ...extra })], context });
    assert(view.primary); assert.equal(view.auxiliary.length, 0);
    assert(!view.primary.label.includes('本周')); assert(!view.primary.label.includes('5小时'));
    assert.equal(view.primary.raw.period_seconds, extra.period_seconds);
  }
  assert.equal(buildOverview({ account: account('codex'), metrics: [quota('general.primary_window', { pool: 'general' })], context }).primary, undefined);
});
test('reset credits combine positive count and local expiry while zero hides the summary', () => {
  const windows = Array.from({length: 5}, (_, i) => quota(`general.${i}`, { pool: 'general', period_seconds: (i + 1) * 3600 }));
  const expiry = { tag: 'reset_credits.next_expires_at', value: now + 86400, unit: 'timestamp' };
  const metrics = [...windows, { tag: 'reset_credits.available_count', value: 2, unit: '次' }, expiry];
  const view = buildOverview({ account: account('codex'), metrics, context });
  assert.equal(view.resetCredits?.text, '重置卡 2次');
  assert.equal(view.resetCredits?.expiresAt, formatLocalDate(now + 86400));
  assert.equal(view.resetCredits?.expiresIn, '1天0时后到期');
  assert.equal(view.auxiliary.length, 2);
  assert.equal(view.details.length, metrics.length);
  assert.notEqual(view.details.at(-1)?.text, String(expiry.value));
  const zero = buildOverview({ account: account('codex'), metrics: metrics.map(m => m.tag === 'reset_credits.available_count' ? { ...m, value: 0 } : m), context });
  assert.equal(zero.resetCredits, undefined); assert.equal(zero.auxiliary.length, 3);
  assert.equal(zero.details.find(m => m.tag === 'reset_credits.available_count')?.text, '0 次');
});
test('DeepSeek and key-based balances prefer total wallet and never show progress bars', () => {
  const metrics: MetricSummary[] = [{ tag: 'balance.USD.total_balance', value: 10, unit: 'USD' }, { tag: 'balance.CNY.granted_balance', value: 1, unit: 'CNY' }, { tag: 'balance.CNY.total_balance', value: 0, unit: 'CNY', remaining_percent: 0 }, { tag: 'balance.CNY.topped_up_balance', value: 2, unit: 'CNY' }];
  for (const provider of ['deepseek', 'codex', 'newapi', 'sub2api'] as const) {
    const view = buildOverview({ account: account(provider), metrics, context });
    assert.equal(view.primary?.tag, 'balance.CNY.total_balance'); assert.equal(view.primary.text, '¥0');
    assert.equal(view.primary.percent, undefined); assert(view.auxiliary.every(m => m.percent === undefined));
  }
});
test('AG explicit window pools take priority over model quotas and independent credits', () => {
  const metrics = [quota('model.claude-sonnet'), { tag: 'credit.monthly', value: 1000, unit: 'credits' }, ...['gemini-weekly', '3p-weekly', 'gemini-5h', '3p-5h'].map(pool => quota(`quota.${pool}`, { pool, window: pool.endsWith('5h') ? '5H' : 'week' }))];
  const view = buildOverview({ account: account('antigravity'), metrics, context });
  assert(view.primary?.tag.startsWith('quota.')); assert.equal(view.auxiliary.length, 3);
  assert([view.primary, ...view.auxiliary].every(m => m?.tag.startsWith('quota.')));
  assert(view.details.some(m => m.tag === 'credit.monthly'));
});
test('AG model-only fallback keeps one representative while retaining the underlying model metrics', () => {
  const metrics = ['a', 'b', 'c', 'd', 'e'].map(pool => quota(`model.${pool}`, { label: 'Claude Sonnet 4.6', pool }));
  metrics.unshift({ tag: 'credit.monthly', label: 'Monthly credits', value: null, unit: 'credits' });
  const before = JSON.stringify(metrics), view = buildOverview({ account: account('antigravity'), metrics, context });
  assert.equal(view.auxiliary.length, 0);
  assert.equal(view.details.length, 6); assert.equal(view.primary?.label, 'Claude Sonnet 4.6');
  assert.equal(JSON.stringify(metrics), before);
});

test('AG model-only fallback prefers Gemini and Claude without relabeling models as shared windows', () => {
  const metrics = [quota('model.claude-sonnet'), quota('model.gemini-flash'), quota('model.claude-opus')];
  const view = buildOverview({ account: account('antigravity'), metrics, context });
  assert.equal(view.primary?.tag, 'model.gemini-flash');
  assert.deepEqual(view.auxiliary.map(m => m.tag), ['model.claude-sonnet']);
  assert.deepEqual(view.details.map(m => m.tag), metrics.map(m => m.tag));
});

test('AG account quotas use one canonical window per family and retain a real monthly pool', () => {
  const metrics = [
    ...['3p-5h', '3p-weekly', 'gemini-5h', 'gemini-weekly', 'claude-5h', 'claude-weekly'].map(pool =>
      quota(`quota.${pool}`, { pool, window: pool.endsWith('5h') ? '5H' : 'weekly' }),
    ),
    quota('quota.3p_3a5h', { pool: '3p:5h', period_seconds: 18000 }),
    quota('quota.3p-monthly', { pool: '3p-monthly', window: 'month' }),
    quota('model.gemini-pro'),
    { tag: 'credit.monthly', value: 1200, unit: 'credits' },
  ];
  const view = buildOverview({ account: account('antigravity'), metrics, context });
  assert.deepEqual([view.primary!, ...view.auxiliary].map(m => m.pool), [
    'gemini-5h', 'gemini-weekly', '3p-5h', '3p-weekly', '3p-monthly',
  ]);
  assert.deepEqual(view.details.map(m => m.raw), metrics);
});

test('legacy Argon data stays in raw details without displacing the four account windows', () => {
  const metrics = ['3p-5h', '3p-weekly', 'gemini-5h', 'gemini-weekly', 'gemini-argon-wtu-weekly'].map(pool => quota(`quota.${pool}`, {
    pool, window: pool.endsWith('5h') ? '5H' : 'week',
  }));
  const view = buildOverview({ account: account('antigravity'), metrics, context });
  assert.deepEqual([view.primary!, ...view.auxiliary].map(m => m.pool), [
    'gemini-5h', 'gemini-weekly', '3p-5h', '3p-weekly',
  ]);
  assert.deepEqual(view.details.map(m => m.raw), metrics);
  assert.equal(view.details.at(-1)?.label, metrics.at(-1)?.label);
});
test('legacy Argon without canonical windows never takes priority over actual model metrics', () => {
  const metrics = [quota('quota.old', { pool: 'gemini-argon-wtu-weekly', window: 'week' }), quota('model.gemini-flash')];
  const view = buildOverview({ account: account('antigravity'), metrics, context });
  assert.equal(view.primary?.tag, 'model.gemini-flash');
  assert.equal(view.auxiliary.length, 0);
  assert.deepEqual(view.details.map(m => m.raw), metrics);
});
test('timestamps accept seconds, milliseconds and ISO and never expose a raw timestamp', () => {
  const iso = new Date(now * 1000).toISOString();
  for (const value of [now, String(now), now * 1000, iso]) {
    assert.equal(timestampSeconds(value), now);
    assert.equal(formatLocalDate(value), formatLocalDate(now));
    assert.equal(formatMetricValue({ tag: 'reset_credits.next_expires_at', value, unit: 'timestamp' }), formatLocalDate(now));
  }
  for (const bad of [null, '', '2026-02-30T00:00:00Z', 'no date', NaN, Infinity, -1]) assert.equal(timestampSeconds(bad), undefined);
  assert.equal(formatResetIn(now, now), '待刷新');
});
test('plan tags match only exact known shared-renderer aliases', () => {
  assert.equal(brandName('deepseek'), 'DeepSeek'); assert.equal(brandName('newapi'), 'New API');
  assert.equal(planTag('codex', ' ProLite '), 'PRO100'); assert.equal(planTag('codex', 'pro'), 'PRO200');
  assert.equal(planTag('antigravity', 'g1_ultra_tier'), 'ULTRA'); assert.equal(planTag('claude', 'max_5x'), 'MAX5X');
  assert.equal(planTag('antigravity', 'future-ultrapro'), ''); assert.equal(planTag('codex', 'pro-future'), '');
  assert.equal(planTag('codex', 'K12'), ''); assert.equal(planTag('antigravity', 'g1　ultra　tier'), '');
  assert.equal(planTag('kiro', 'Kiro Pro'), 'Kiro Pro');
  assert.equal(planTag('kimi-code', 'Allegretto'), 'Allegretto');
  assert.equal(planTag('kimi-code', 'Allegretto\ninvalid'), '');
  assert.equal(metricLabel('antigravity', quota('quota.future', { label: 'Future exact pool', pool: 'future', window: 'week' })), 'Future exact pool');
});
test('query provenance distinguishes no data, unverified metrics, loading and retained success', () => {
  const input = { account: account('codex'), metrics: [quota('general.week', { pool: 'general', window: 'week' })] };
  assert.equal(buildOverview({ ...input, metrics: [] }).state, 'empty');
  assert.equal(buildOverview(input).verified, false); assert.equal(buildOverview(input).state, 'unverified');
  assert.equal(buildOverview({ ...input, context }).state, 'ready');
  assert.equal(buildOverview({ ...input, context: { ...context, source: 'replay' } }).verified, false);
  assert.equal(buildOverview({ ...input, context: { ...context, queryState: 'loading' } }).state, 'loading');
  const failed = buildOverview({ ...input, context: { ...context, queryState: 'error', error: 'HTTP_TIMEOUT' } });
  assert.equal(failed.state, 'retained'); assert(failed.primary); assert.equal(failed.verified, false);
  assert.equal(buildOverview({ ...input, metrics: [], context: { queryState: 'error', error: 'HTTP_TIMEOUT' } }).state, 'error');
});

test('successful live quota query remains verified when only extra metric details were truncated', () => {
  const view = buildOverview({
    account: account('antigravity'),
    metrics: [quota('quota.gemini-argon-wtu-weekly', { pool: 'gemini-argon-wtu-weekly', window: 'week' })],
    context: { ...context, status: 'METRICS_TRUNCATED' },
  });
  assert.equal(view.state, 'ready');
  assert.equal(view.primary, undefined);
  assert.equal(view.details[0].text, '65%');
  assert.equal(view.verified, true);
  assert.equal(view.status, 'METRICS_TRUNCATED');
});
