import './dashboard.css';
import type { Account, Draft } from './accounts.ts';
import { antigravityQuotaGroups, buildDashboardSummaryCard, dashboardSummary, type DashboardCard, type DashboardMetric } from './dashboard-model.ts';
import { icon } from './skins/icons';

function text(className: string, content: string): HTMLSpanElement {
  const element = document.createElement('span');
  element.className = className;
  element.textContent = content;
  element.title = content;
  return element;
}

export function dashboardMetricRow(metric: DashboardMetric, compact = false, note?: string): HTMLSpanElement {
  const row = document.createElement('span');
  row.className = 'dashboard-metric';
  row.dataset.metricTag = metric.tag;
  const heading = document.createElement('span');
  heading.className = 'dashboard-metric-heading';
  const label = compact && metric.windowLabel ? metric.windowLabel :
    metric.valueIsRemainingPercent ? `${metric.label} · 剩余` : metric.label;
  const costNote = metric.tag.startsWith('cost.') && note?.includes('UTC') ? note : undefined;
  const shortLabel = label.replace(/^(通用|会话) · /, '').replace(/^5小时/, '5 小时')
    .replace(/^(\d+\s*(?:小时|天|分钟)|每周|订阅)额度 · 剩余$/, '$1 · 剩余');
  const caption = text('dashboard-metric-label', costNote ? `${label} · UTC` : compact ? shortLabel : label);
  const value = text('dashboard-metric-value quota-value', metric.text);
  if (compact) {
    caption.title = [label, metric.identity, costNote].filter(Boolean).join(' · ');
    value.style.setProperty('--characters', String(Math.max(1, metric.text.length)));
    if (metric.percent !== undefined && metric.text.endsWith('%')) {
      const unit = document.createElement('small');
      unit.textContent = '%';
      value.replaceChildren(metric.text.slice(0, -1), unit);
    }
  }
  heading.append(caption, value);
  row.append(heading);
  if (metric.identity && !compact) row.append(text('dashboard-metric-identity', metric.identity));
  if (metric.percent !== undefined) {
    const track = document.createElement('span');
    track.className = 'dashboard-meter';
    if (metric.percent <= 10) track.classList.add('low');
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

function identity(model: DashboardCard, more: number) {
  const { account, brand, plan } = model;
  const root = document.createElement('span');
  root.className = 'dashboard-card-identity';
  const service = document.createElement('span');
  service.className = 'service-icon';
  service.innerHTML = icon(account.provider);
  const title = document.createElement('span');
  const provider = document.createElement('span');
  provider.className = 'dashboard-provider';
  provider.title = [brand, plan].filter(Boolean).join(' · ');
  provider.append(text('dashboard-brand', account.provider === 'openai-usage' ? 'OpenAI 组织用量' : brand));
  if (plan) {
    const badge = document.createElement('em');
    badge.textContent = plan;
    provider.append(badge);
  }
  title.append(provider, text('dashboard-account-name', account.remark || account.account_name || '未命名账号'));
  if (account.remark && account.account_name) title.append(text('dashboard-account-detail', account.account_name));
  root.append(service, title);
  if (more) root.append(text('dashboard-more', `还有 ${more} 项`));
  return root;
}

function balanceRing(granted: number) {
  const gap = Math.min(1, granted / 2, (100 - granted) / 2);
  return `<svg viewBox="0 0 90 90" class="balance-ring" aria-hidden="true">
    <g fill="none" transform="rotate(-90 45 45)">
      <circle cx="45" cy="45" r="43" pathLength="100" stroke="var(--muted)" stroke-dasharray=".38 1.62" opacity=".7" stroke-width="3"/>
      <circle cx="45" cy="45" r="35" pathLength="100" stroke="var(--primary)" stroke-width="7" stroke-dasharray="${granted-gap} 100"/>
      <circle cx="45" cy="45" r="35" pathLength="100" stroke="var(--bright)" stroke-width="7" stroke-dasharray="${100-granted-gap} 100" stroke-dashoffset="-${granted}"/>
    </g>
    <path d="M26 47h10l6-14 8 23 5-11h9" stroke="var(--primary)" stroke-width="2.8" fill="none"/>
  </svg>`;
}

function cardFooter(model: DashboardCard, draft: Draft | undefined, visible: DashboardMetric[]) {
  const footer = document.createElement('span');
  footer.className = 'dashboard-card-footer';
  const updated = document.createElement('span');
  updated.className = 'dashboard-updated';
  updated.title = model.updated;
  updated.setAttribute('aria-label', model.updated);
  const time = document.createElement('span');
  time.insertAdjacentHTML('afterbegin', icon('clock'));
  time.append(model.queriedAt ?? model.updated);
  updated.append(time);
  if (model.sourceLabel && (model.queriedAt || draft?.source !== 'replay')) {
    const source = document.createElement('span');
    const symbol = draft?.source === 'desktop_live' ? 'screen' : draft?.source === 'replay' ? 'refresh' : 'chip';
    source.insertAdjacentHTML('afterbegin', icon(symbol));
    source.append(model.sourceLabel);
    updated.append(source);
  }
  footer.append(updated);
  if (model.note && !visible.some(m => m.tag.startsWith('cost.') && model.note?.includes('UTC'))) {
    footer.append(text('dashboard-note', model.note));
  }
  if (model.status && (visible.length || draft?.queryState !== 'loading')) {
    const status = text('dashboard-status', model.status);
    if (draft?.queryState === 'error' || draft?.error) status.classList.add('failed');
    footer.append(status);
  }
  return footer;
}

function antigravityCardMetrics(root: HTMLSpanElement, metrics: DashboardMetric[]): void {
  const { groups, other } = antigravityQuotaGroups(metrics);
  root.classList.add('dashboard-antigravity-metrics');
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
  callbacks: { openAccount: (id: string) => void; refreshAccount?: (id: string) => void; refreshBlocked?: boolean },
): void {
  root.classList.add('dashboard-grid');
  const focused = document.activeElement;
  const activeCard = focused?.closest<HTMLElement>('.dashboard-card');
  let restoreFocus: HTMLButtonElement | undefined;
  const cards = accounts.map(account => {
    const draft = drafts[account.id];
    const model = buildDashboardSummaryCard(account, draft);
    const card = document.createElement('article');
    card.className = 'dashboard-card';
    card.dataset.provider = account.provider;
    card.dataset.accountId = account.id;
    const open = document.createElement('button');
    open.type = 'button';
    open.className = 'dashboard-open';
    open.dataset.accountId = account.id;
    open.title = '查看完整额度明细';
    open.addEventListener('click', () => callbacks.openAccount(account.id));
    const refresh = document.createElement('button');
    refresh.type = 'button';
    refresh.className = 'dashboard-card-refresh';
    refresh.innerHTML = icon('refresh');
    const loading = draft?.queryState === 'loading';
    refresh.title = loading ? '正在查询' : !callbacks.refreshAccount ? '请在桌面端刷新额度' :
      callbacks.refreshBlocked ? '请等待当前查询完成' : '刷新此账号额度';
    refresh.setAttribute('aria-label', `${refresh.title} · ${model.brand} · ${account.remark || account.account_name || '未命名账号'}`);
    refresh.setAttribute('aria-busy', String(loading));
    refresh.disabled = !callbacks.refreshAccount;
    // Keep keyboard focus on the same control during a query and after the result arrives.
    refresh.setAttribute('aria-disabled', String(refresh.disabled || loading || callbacks.refreshBlocked === true));
    refresh.addEventListener('click', event => {
      event.stopPropagation();
      if (!loading && !callbacks.refreshBlocked) callbacks.refreshAccount?.(account.id);
    });
    if (activeCard?.dataset.accountId === account.id && root.contains(activeCard)) {
      restoreFocus = focused?.classList.contains('dashboard-card-refresh') ? refresh : open;
    }
    const face = document.createElement('span');
    face.className = 'dashboard-card-face';
    const { visible, columns, hidden } = dashboardSummary(model);
    face.append(identity(model, visible.length ? hidden : 0));
    if (visible.length) {
      const metrics = document.createElement('span');
      metrics.className = 'dashboard-metrics';
      if (account.provider === 'antigravity' && visible.some(m => m.quotaGroup)) antigravityCardMetrics(metrics, visible);
      else {
        if (columns) metrics.classList.add('dashboard-columns');
        if (model.balanceBreakdown) metrics.classList.add('dashboard-wallet');
        for (const [index, metric] of visible.entries()) {
          const row = dashboardMetricRow(metric, true, model.note);
          const peer = index % 2 === 0 ? index + 1 : index - 1;
          if (columns && (metric.percent === undefined || visible[peer]?.percent === undefined)) {
            row.classList.add('dashboard-full-row');
          }
          if (index === 0 && metric.tag.endsWith('.total_balance')) {
            row.classList.add('dashboard-total');
            const granted = model.balanceBreakdown?.grantedPercent;
            if (granted !== undefined) row.insertAdjacentHTML('beforeend', balanceRing(granted));
          }
          metrics.append(row);
        }
      }
      face.append(metrics);
    } else {
      const empty = draft?.queryState === 'loading' ? '正在查询' : hidden ? `查看 ${hidden} 项明细` :
        draft?.queryState === 'error' || draft?.queryState === 'success' || draft?.queriedAt !== undefined ?
          '尚无可显示指标' : '待查询';
      face.append(text('dashboard-empty', empty));
    }
    open.append(face, cardFooter(model, draft, visible));
    card.append(open, refresh);
    return card;
  });
  root.replaceChildren(...cards);
  restoreFocus?.focus({ preventScroll: true });
}
