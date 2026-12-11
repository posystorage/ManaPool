import test from 'node:test';
import assert from 'node:assert/strict';
import { buildDashboardCard, dashboardSummary } from '../src/dashboard-model.ts';
import type { Account, Draft, Metric } from '../src/accounts.ts';
import type { Provider } from '../src/model.ts';
import { formatLocalDate } from '../src/overview.ts';

const account = (provider: Provider): Account => ({
  id: 'fixture', provider, account_name: 'Fixture', remark: '', enabled: true,
});
const draft = (metrics: Metric[], extra: Partial<Draft> = {}): Draft =>
  ({ metrics, source: 'desktop_live', queriedAt: 1800000000, queryState: 'success', ...extra } as Draft);
const quota = (tag: string, extra: Partial<Metric> = {}): Metric =>
  ({ tag, label: '窗口', value: 65, unit: '%', remaining_percent: 65, ...extra });

test('dashboard preserves every quota and distinguishes repeated labels and pools', () => {
  const metrics = Array.from({ length: 7 }, (_, index) =>
    quota(`general.${index}`, { pool: 'general', window: 'week', reset_at: 1800003600 }));
  const result = buildDashboardCard(account('codex'), draft(metrics, { now: 1700000000 }), 1800000000);
  assert.deepEqual(result.metrics.map(metric => metric.tag), metrics.map(metric => metric.tag));
  assert.equal(result.metrics[0].percent, 65);
  assert.equal(result.metrics[0].valueIsRemainingPercent, true);
  assert.equal(result.metrics[0].identity, 'general · general.0');
  assert.match(result.metrics[0].reset!, /1时0分后重置/);
  assert.equal(result.updated, `上次成功查询 ${formatLocalDate(1800000000)} · 桌面`);
  const summary = dashboardSummary(result);
  assert.equal(summary.visible.length, 6);
  assert.equal(summary.hidden, 1);
  assert.equal(summary.columns, true);
  metrics[6].reset_at = 1800000010;
  const urgent = dashboardSummary(buildDashboardCard(account('codex'), draft(metrics), 1800000000));
  assert.equal(urgent.visible[0].tag, 'general.0');
  assert.equal(urgent.visible.at(-1)?.tag, 'general.6');
});

test('DeepSeek total appears first and the summary limits text rows without losing currency details', () => {
  const metrics = ['granted_balance', 'topped_up_balance', 'total_balance'].flatMap(field =>
    ['CNY', 'USD'].map(unit => ({ tag: `balance.${unit}.${field}`, label: field, value: 2, unit })));
  const card = buildDashboardCard(account('deepseek'), draft(metrics));
  const summary = dashboardSummary(card);
  assert.deepEqual(summary.visible.map(m => m.tag), [
    'balance.CNY.total_balance', 'balance.CNY.granted_balance', 'balance.CNY.topped_up_balance', 'balance.USD.total_balance',
  ]);
  assert.equal(summary.hidden, 2);
  assert.equal(card.details.length, 6);
  assert.equal(summary.columns, false);
});

test('Antigravity keeps the same four windows when a legacy Argon bucket is present', () => {
  const argon = 'quota.gemini-argon-wtu-weekly';
  const windows = ['quota.gemini-5h', 'quota.gemini-weekly', 'quota.3p-5h', 'quota.3p-weekly'];
  const allMetrics = [
    ...[argon, ...windows].map(tag => quota(tag, {
      pool: tag.slice('quota.'.length),
      window: tag.endsWith('5h') ? '5h' : 'week',
      reset_at: 1800003600,
    })),
    quota('model.fixture'),
  ];
  for (const tags of [windows, [argon, ...windows]]) {
    const incoming = allMetrics.filter(metric => metric.tag !== argon || tags.includes(argon));
    const before = structuredClone(incoming);
    const result = buildDashboardCard(account('antigravity'), draft(incoming), 1800000000);
    assert.deepEqual(result.metrics.map(metric => metric.tag), windows);
    assert.equal(result.details.length, tags.length + 1);
    assert.equal(dashboardSummary(result).hidden, tags.includes(argon) ? 2 : 1);
    assert(result.metrics.every(metric => metric.percent !== undefined && metric.reset));
    assert.equal(result.details.find(metric => metric.tag === argon)?.quotaGroup, undefined);
    assert.equal(result.metrics.find(metric => metric.tag === windows[0])?.windowLabel, '5小时');
    assert.deepEqual(incoming, before);
  }
});

test('Antigravity fallback keeps old quota records in detail only and preserves unrelated metrics', () => {
  const legacy = quota('quota.gemini-argon-wtu-weekly', { label: '旧额度' });
  const other = { tag: 'credit.monthly', label: '积分', value: 12, unit: 'credits' };
  for (const incoming of [[legacy], [legacy, other]]) {
    const result = buildDashboardCard(account('antigravity'), draft(incoming));
    const summary = dashboardSummary(result);
    assert.deepEqual(summary.visible.map(m => m.tag), incoming.slice(1).map(m => m.tag));
    assert.equal(summary.hidden, 1);
    assert.deepEqual(result.details.map(m => m.tag), incoming.map(m => m.tag));
    assert.equal(result.details[0].label, '旧额度');
  }
});

test('wallet amounts retain currencies and details without inventing bars', () => {
  const metrics: Metric[] = [
    { tag: 'balance.CNY.total_balance', label: '', value: 18, unit: 'CNY', remaining_percent: 75 },
    { tag: 'balance.CNY.granted_balance', label: '', value: 3, unit: 'CNY' },
    { tag: 'balance.USD.total_balance', label: '', value: 4, unit: 'USD' },
    quota('other.quota', { label: '额外额度', remaining_percent: 42 }),
  ];
  const result = buildDashboardCard(account('deepseek'), draft(metrics));
  assert.deepEqual(result.metrics.map(metric => metric.text), ['¥18', '¥3', '$4', '65%']);
  assert(result.metrics.slice(0, 3).every(metric => metric.percent === undefined));
  assert.equal(result.metrics[3].percent, 42);
  assert.equal(result.metrics[3].valueIsRemainingPercent, false);
  assert.match(result.metrics[0].identity!, /CNY/);
  assert.match(result.metrics[2].identity!, /USD/);
});

test('displayed progress requires a valid explicit remaining percentage', () => {
  const metrics: Metric[] = [
    quota('missing', { remaining_percent: undefined }),
    quota('invalid', { remaining_percent: 150 }),
    quota('unavailable', { status: 'unavailable' }),
    { tag: 'requests', label: '请求', value: 20, unit: '次', remaining_percent: 40 },
    { tag: 'unlimited', label: '无限', value: 'Unlimited', unit: '', status: 'unlimited' },
  ];
  const result = buildDashboardCard(account('copilot'), draft(metrics));
  assert.deepEqual(result.metrics.map(metric => metric.percent), [undefined, undefined, undefined, 40, undefined]);
  assert.equal(result.metrics[2].text, '--');
  assert.equal(result.metrics[4].text, 'Unlimited');
});

test('known legacy remaining quotas use the value while ambiguous percentages remain unlabelled', () => {
  const metrics: Metric[] = [
    quota('general.5h', { remaining_percent: undefined, value: 32 }),
    quota('code_review.week', { remaining_percent: undefined, value: 77 }),
    quota('usage_percent', { remaining_percent: undefined, value: 40 }),
    quota('general.invalid', { remaining_percent: undefined, value: 120 }),
  ];
  const result = buildDashboardCard(account('codex'), draft(metrics));
  assert.deepEqual(result.metrics.map(metric => metric.percent), [32, 77, undefined, undefined]);
  assert.deepEqual(result.metrics.map(metric => metric.valueIsRemainingPercent), [true, true, false, false]);
  const other = buildDashboardCard(account('copilot'), draft([quota('chat', { remaining_percent: undefined })]));
  assert.equal(other.metrics[0].percent, 65);
});

test('retained result shows the last successful time and confirmed failure reason', () => {
  const result = buildDashboardCard(account('codex'), draft([quota('general.week')], {
    queryState: 'error', error: 'AUTH_REFRESH_DEVICE_REQUIRED',
  }));
  assert.equal(result.metrics.length, 1);
  assert.match(result.updated, /上次成功查询/);
  assert.match(result.status!, /设备负责续期，当前访问凭据需要更新/);
  assert.match(buildDashboardCard(account('codex'), draft([], {
    queryState: 'error', error: 'HTTP_TIMEOUT',
  })).status!, /超时/);
});

test('partial and replay results preserve their actual meaning', () => {
  const replay = buildDashboardCard(account('codex'), draft([quota('general.week')], {
    source: 'replay', status: 'RESET_CREDITS_HTTP_TIMEOUT',
  }));
  assert.match(replay.updated, /上次回放.*离线回放/);
  assert.match(replay.status!, /重置卡未完整获取.*超时/);
  const untimedReplay = buildDashboardCard(account('codex'), draft([quota('general.week')], {
    source: 'replay', queriedAt: undefined,
  }));
  assert.match(untimedReplay.updated, /离线回放/);
  assert.match(untimedReplay.status!, /尚未验证真实账号/);
  const fresh = buildDashboardCard(account('openai-usage'));
  assert.equal(fresh.metrics.length, 0);
  assert.equal(fresh.updated, '尚无成功查询记录');
  assert.equal(fresh.status, undefined);
});

test('legacy updated timestamps are labelled as data times without assuming query success', () => {
  const result = buildDashboardCard(account('codex'), draft([quota('general.week')], {
    queriedAt: undefined, updated: '2026-12-01T00:00:00Z',
  }));
  assert.match(result.updated, /数据更新时间.*查询时间未知/);
  assert.doesNotMatch(result.updated, /上次成功查询/);
});

test('organization usage shows reported costs and counts without a quota denominator', () => {
  const metrics: Metric[] = [
    { tag: 'cost.USD', label: '本月费用 USD', value: 36.24, unit: 'USD' },
    { tag: 'completions.requests', label: 'Completions 请求', value: 1284, unit: '次' },
  ];
  const result = buildDashboardCard(account('openai-usage'), draft(metrics));
  assert.deepEqual(result.metrics.map(metric => metric.text), ['$36.24', '1,284 次']);
  assert(result.metrics.every(metric => metric.percent === undefined));
  for (const status of ['UTC 本月，含今日未完成数据', 'ok']) {
    const card = buildDashboardCard(account('openai-usage'), draft(metrics, { status }));
    assert.equal(card.status, undefined);
    assert.equal(card.verified, true);
    assert.match(card.note!, /UTC.*今日数据尚未结算/);
  }
  const unknown = buildDashboardCard(account('openai-usage'), draft(metrics, { status: 'PRIVATE_UNRECOGNIZED' }));
  assert.match(unknown.status!, /状态未知.*诊断/);
  assert.doesNotMatch(unknown.status!, /PRIVATE/);
  assert.equal(unknown.verified, false);
});
