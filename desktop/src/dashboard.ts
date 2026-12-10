import './dashboard.css';
import type { Account, Draft } from './accounts.ts';
import { antigravityQuotaGroups, buildDashboardCard, type DashboardMetric } from './dashboard-model.ts';

const themes: Record<string, string> = {
  antigravity: 'periwinkle',
  claude: 'apricot',
  deepseek: 'denim',
  'openai-usage': 'sand',
};

function text(className: string, content: string): HTMLSpanElement {
  const element = document.createElement('span');
  element.className = className;
  element.textContent = content;
  return element;
}

export function dashboardMetricRow(metric: DashboardMetric, compact = false): HTMLSpanElement {
  const row = document.createElement('span');
  row.className = 'dashboard-metric';
  row.dataset.metricTag = metric.tag;
  const heading = document.createElement('span');
  heading.className = 'dashboard-metric-heading';
  const label = compact && metric.windowLabel ? metric.windowLabel :
    metric.valueIsRemainingPercent ? `${metric.label} · 剩余` : metric.label;
  heading.append(
    text('dashboard-metric-label', label),
    text('dashboard-metric-value quota-value', metric.text),
  );
  row.append(heading);
  if (metric.identity) row.append(text('dashboard-metric-identity', metric.identity));
  if (metric.percent !== undefined) {
    const track = document.createElement('span');
    track.className = 'dashboard-meter';
    track.setAttribute('role', 'progressbar');
    track.setAttribute('aria-label', `${metric.label}剩余`);
    track.setAttribute('aria-valuemin', '0');
    track.setAttribute('aria-valuemax', '100');
    track.setAttribute('aria-valuenow', String(metric.percent));
    const fill = document.createElement('span');
    fill.style.width = `${metric.percent}%`;
    track.append(fill);
    row.append(track);
    if (!metric.valueIsRemainingPercent) {
      const percent = metric.percent.toLocaleString('zh-CN', { maximumFractionDigits: 1 });
      row.append(text('dashboard-metric-hint', `剩余 ${percent}%`));
    }
  }
  if (metric.reset) {
    const reset = text('dashboard-metric-reset overview-reset', compact ? metric.resetIn ?? metric.reset : metric.reset);
    if (compact) reset.title = metric.reset;
    row.append(reset);
  }
  return row;
}

function antigravityCardMetrics(root: HTMLSpanElement, metrics: DashboardMetric[]): void {
  const { argon, groups, other } = antigravityQuotaGroups(metrics);
  root.classList.add('dashboard-antigravity-metrics');
  if (argon) root.append(dashboardMetricRow(argon, true));
  if (groups.length) {
    const columns = document.createElement('span');
    columns.className = 'dashboard-quota-columns';
    for (const group of groups) {
      const column = document.createElement('span');
      column.className = 'dashboard-quota-family';
      column.dataset.quotaFamily = group.name;
      column.append(text('dashboard-quota-family-title', `${group.name} · 剩余`));
      for (const metric of group.metrics) column.append(dashboardMetricRow(metric, true));
      columns.append(column);
    }
    root.append(columns);
  }
  for (const metric of other) root.append(dashboardMetricRow(metric, true));
}

export function renderDashboard(
  root: HTMLElement,
  accounts: Account[],
  drafts: Record<string, Draft>,
  callbacks: { openAccount: (id: string) => void },
): void {
  root.classList.add('dashboard-grid');
  const cards = accounts.map(account => {
    const model = buildDashboardCard(account, drafts[account.id]);
    const card = document.createElement('button');
    card.type = 'button';
    card.className = `dashboard-card ${themes[account.provider] ?? 'lilac'}`;
    card.dataset.accountId = account.id;
    card.addEventListener('click', () => callbacks.openAccount(account.id));
    const face = document.createElement('span');
    face.className = 'dashboard-card-face';
    const identity = document.createElement('span');
    identity.className = 'dashboard-card-identity';
    const title = document.createElement('span');
    title.append(text('dashboard-provider', [model.brand, model.plan].filter(Boolean).join(' · ')));
    title.append(text('dashboard-account-name', account.remark || account.account_name || '未命名账号'));
    if (account.remark && account.account_name) title.append(text('dashboard-account-detail', account.account_name));
    identity.append(title, text('dashboard-arrow', '↗'));
    face.append(identity);
    if (model.metrics.length) {
      const metrics = document.createElement('span');
      metrics.className = 'dashboard-metrics';
      if (account.provider === 'antigravity') antigravityCardMetrics(metrics, model.metrics);
      else for (const metric of model.metrics) metrics.append(dashboardMetricRow(metric));
      face.append(metrics);
    } else {
      const draft = drafts[account.id];
      const empty = draft?.queryState === 'loading' ? '正在查询' :
        draft?.queryState === 'error' || draft?.queryState === 'success' || draft?.queriedAt !== undefined ?
          '尚无可显示指标' : '待查询';
      face.append(text('dashboard-empty', empty));
    }
    const footer = document.createElement('span');
    footer.className = 'dashboard-card-footer';
    footer.append(text('dashboard-updated', model.updated));
    const draft = drafts[account.id];
    const summaryIsAvailable = account.provider === 'antigravity' && draft?.status === 'METRICS_TRUNCATED' &&
      draft.queryState !== 'error' && draft.queryState !== 'loading' && !draft.error &&
      model.metrics.some(metric => metric.quotaGroup);
    if (model.status && !summaryIsAvailable) footer.append(text('dashboard-status', model.status));
    card.append(face, footer);
    return card;
  });
  root.replaceChildren(...cards);
}
