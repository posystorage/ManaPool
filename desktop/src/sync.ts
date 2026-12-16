import { PreviewReads, SyncPreview } from './sync-preview.ts';
import { checkDelivery } from './delivery.ts';
import { canRenew, extendedProvider } from './model/providers.ts';
import { invoke } from '@tauri-apps/api/core';
import { request } from './transport.ts';
import { validateLayout, providers, supportsDevice, isLargeLayout } from './model.ts';
import { resolveDraftLayouts, validateDeviceLayouts } from './device-layouts.ts';
import { appendSyncHistory } from './sync-history.ts';
import { accountValue, canonical, configurationSignature, deviceAccountValue, normalizeDisplay, requiredCapacity, runtimeSignature, runtimeValue, snapshotSignature, syncDecision, type AccountSnapshot, type Conflict, type ConflictChoice, type DisplaySettings, type RemoteSnapshot, type SyncStamp } from './sync-state.ts';
import { cardRecord, SyncDevice, transportFailed, type CardRecord, type DeviceRecord, type SyncProgress } from './sync-device.ts';
import { openSyncStorage, type DeviceBaseline, type PendingPush } from './sync-storage.ts';
import { credentialStatus } from './credential-ownership.ts';
import { describeProfileDraft, describeSyncAccount, syncScopeSummary } from './sync-plan.ts';
import { publishQueryMetrics } from './query-events.ts';
import { emitAppEvent, type DeviceAccountEntry, type SyncReport, type SyncReportItem } from './app-events.ts';
export type { AccountSnapshot, DisplaySettings, Conflict, ConflictChoice } from './sync-state.ts';

type Hooks = {
  path: () => string;
  target?: () => { id: string; generation: number };
  snapshots: () => AccountSnapshot[];
  paused?: () => boolean;
  merge: (snapshot: AccountSnapshot, replaceProfileDraft?: boolean) => Promise<void>;
  work: (fn: () => Promise<void>) => Promise<void>;
  message: (text: string, error?: boolean) => void;
  resolveConflict: (conflict: Conflict) => Promise<ConflictChoice>;
  display?: () => DisplaySettings;
  mergeDisplay?: (settings: DisplaySettings) => void;
  profileDraft?: (id: string) => Record<string, string | boolean> | undefined;
  quotaTime?: (id: string) => number | undefined;
};
function syncError(error: unknown) {
  const text = error instanceof Error ? error.message : String(error);
  return text
    .replace('AUTH_CREDENTIALS_CHANGED', '确认后凭据已改变，请重新预检')
    .replace('SNAPSHOT_STALE', '设备额度时间更新或同一时间的数值冲突，请在电脑重新查询')
    .replace('SNAPSHOT_INCOMPLETE', '额度不完整，已保留设备原有结果')
    .replace('OTA_BUSY', '设备正在升级，完成后可重新检查')
    .replace('RECORD_CORRUPT', '设备记录损坏或不完整。请先恢复相关记录，再重新同步。')
    .replace('DEVICE_ID_MISMATCH', '目标设备已改变；已停止，重新连接并核对设备后可重试')
    .replace('HID_ACK_TIMEOUT', '等待设备确认 HID 报文超时')
    .replace('LAN_REQUEST_BODY_TIMEOUT', '设备接收请求超时，这条请求未执行')
    .replace('LAN_UNCERTAIN_RESULT_READ_REVISION_BEFORE_RETRY', '局域网请求中断，结果未确认。请先读取设备状态再重试')
    .replace('LAN_OFFLINE', '无法连接局域网设备');
}
function syncCode(error: unknown): string | undefined {
  const cause = error instanceof Error ? syncCode(error.cause) : undefined;
  const code = error instanceof Error ? error.message : typeof error === 'string' ? error : '';
  return cause ?? (/^[A-Z][A-Z0-9_]{1,63}$/.test(code) ? code : undefined);
}
function remoteSnapshot(metadata: any, record: any, card: CardRecord): RemoteSnapshot | undefined {
  if (!record?.value) return undefined;
  const bundle = record.value;
  if (!metadata || !providers.includes(metadata.provider) || typeof metadata.id !== 'string' || !/^[A-Za-z0-9_-]{1,48}$/.test(metadata.id) || typeof metadata.account_name !== 'string' || typeof metadata.remark !== 'string' || typeof metadata.enabled !== 'boolean' || !Number.isSafeInteger(metadata.revision) || metadata.revision < 1 || !Number.isSafeInteger(record.revision) || record.revision < 1 || bundle.runtime_abi !== 2 || typeof bundle.script !== 'string' || !Array.isArray(bundle.hosts) || !bundle.hosts.every((host: unknown) => typeof host === 'string') || !Number.isInteger(bundle.interval_seconds) || bundle.interval_seconds < 60 || bundle.interval_seconds > 86400) throw Error('REMOTE_CONFIG_SCHEMA');
  if (metadata.device_display_name !== undefined && (typeof metadata.device_display_name !== 'string' || !metadata.device_display_name.trim() || new TextEncoder().encode(metadata.device_display_name).length > 192)) throw Error('REMOTE_CONFIG_SCHEMA');
  const cards = card.value ?? resolveDraftLayouts(metadata.provider, {});
  const layout = cards.side;
  validateLayout(layout);
  return { metadata: accountValue({ ...metadata, deploy_enabled: true }), bundle: { ...(bundle.snapshot_only === true ? {snapshot_only:true} : {}), runtime_abi: bundle.runtime_abi, script: bundle.script, layout, hosts: bundle.hosts, interval_seconds: bundle.interval_seconds }, accountRevision: metadata.revision, bundleRevision: record.revision,
    cards, cardsRevision: card.revision };
}
function stamp(remote: RemoteSnapshot): SyncStamp { return { signature: snapshotSignature(remote), accountRevision: remote.accountRevision, bundleRevision: remote.bundleRevision }; }
function requireFeatures(hello: any, snapshot: AccountSnapshot) {
  if (!supportsDevice(snapshot.metadata.provider)) throw Error('仅桌面，本轮未适配设备');
  const cap = hello.capabilities ?? {};
  if (!cap.account_registry || !cap.query_runtime || !cap.card_layout_v3) throw Error('设备不支持账号配置与共享渲染，请先升级固件');
  if (extendedProvider(snapshot.metadata.provider) && !cap.extended_providers) throw Error('设备尚未支持扩展平台，请先升级固件');
  const {bundle, sample} = snapshot;
  const bytes = (value: unknown) => new TextEncoder().encode(typeof value === 'string' ? value : JSON.stringify(value)).length;
  if (bundle.snapshot_only) {
    if (!cap.quota_snapshots) throw Error('请先升级至支持额度快照的固件');
    if (!sample) throw Error('请先在电脑成功查询额度，再下发快照');
  }
  if (!bundle.script.trim() || bytes(bundle.script) > 8192) throw Error('查询脚本为空或超过设备 8 KiB 限制');
  if (!Number.isInteger(bundle.interval_seconds) || bundle.interval_seconds < 60 || bundle.interval_seconds > 86400) throw Error('刷新间隔须为 60 至 86400 秒的整数');
  if (!bundle.hosts.length || bundle.hosts.length > 8 || bundle.hosts.some(host => !/^(?=.{1,253}$)(?:[a-z0-9-]+\.)+[a-z0-9-]+$/.test(host))) throw Error('请检查查询域名，设备支持 1 至 8 个不含端口的主机名');
  const limit = hello.max_message ?? 32000;
  if ([snapshot.cards, runtimeValue(bundle), sample].some(v => v && bytes(v) + 256 > limit)) throw Error('单账号配置或快照超过设备消息容量');
  if (!snapshot.cards) throw Error('此账号缺少两套卡片布局，请重新保存卡片布局');
  validateDeviceLayouts(snapshot.cards);
  const layouts = [snapshot.cards.side, snapshot.cards.stack];
  if (layouts.some(isLargeLayout) && !cap.large_card_layout) throw Error('设备不支持加大卡片尺寸，请先升级固件');
  if (['kimi-code', 'kimi-api'].includes(snapshot.metadata.provider) && !cap.kimi_providers) throw Error('设备尚未支持该 Kimi 账号，请先升级固件');
  if (snapshot.metadata.provider === 'glm-coding-plan' && !cap.glm_coding_plan) throw Error('设备尚未支持 GLM Coding Plan，请先升级固件');
  if (snapshot.bundle.script.includes('json_select') && !cap.json_select) throw Error('设备不支持流式响应筛选，请先升级固件');
  if (layouts.some(layout => layout.widgets.some(w => w.binding === 'date_time')) && !cap.card_date_time_colon) throw Error('设备日期显示与桌面不一致，请先升级固件');
}
export function validDirectory(accounts: unknown): accounts is DeviceAccountEntry[] {
  return Array.isArray(accounts) && accounts.every(item => typeof item?.id === 'string' && /^[A-Za-z0-9_-]{1,48}$/.test(item.id))
    && new Set(accounts.map(item => item.id)).size === accounts.length;
}

export function mountSync(h: Hooks) {
  let running = false;
  const previews: Partial<Record<'push' | 'pull', { signature: string }>> = {};
  let otaGeneration = 0;
  let otaActive = false;
  async function execute(direction: 'push' | 'pull', options: { accountId?: string; accountsOnly?: boolean; displayOnly?: boolean; preview?: { current: () => boolean; reads: PreviewReads } } = {}) {
    const { accountId, preview } = options;
    const otaAtStart = otaGeneration;
    const includeDisplay = !accountId && !options.accountsOnly;
    if (running) return;
    if (!preview) { running = true; background.suspend(); }
    const items: SyncReportItem[] = [];
    let deviceId = '';
    let batchError: unknown;
    let cancelledBeforeWrite = false;
    try {
      const path = h.path(), target = h.target?.();
      deviceId = target?.id ?? '';
      if (!path) throw Error('请先连接目标设备');
      const currentPath = () => {
        if (otaActive || otaAtStart !== otaGeneration) throw Error('OTA_BUSY');
        if (preview && !preview.current()) return '';
        const current = h.target?.();
        if (target && (current?.id !== target.id || current.generation !== target.generation)) return '';
        return h.path();
      };
      if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
      const local = structuredClone(h.snapshots()).map(s => ({...s, metadata:{...s.metadata, deploy_enabled:supportsDevice(s.metadata.provider) && s.metadata.deploy_enabled !== false}}));
      const originalLocal = structuredClone(local);
      const initialDrafts = new Map(local.map(s => [s.metadata.id, structuredClone(h.profileDraft?.(s.metadata.id))]));
      const initialDisplay = includeDisplay && h.display ? canonical(normalizeDisplay(h.display())) : undefined;
      const identify = () => request(path, { op: 'hello' });
      const hello = preview ? await preview.reads.read({ op: 'hello' }, identify) : await identify();
      if (hello.protocol !== 3 || hello.capabilities?.dual_card_layout !== true ||
          hello.capabilities?.deferred_bundle_activation !== true || hello.capabilities?.account_display_privacy !== true)
        throw Error('请将设备升级至支持 0.14 管理协议的固件，再同步账号');
      if (currentPath() !== path || (target && target.id !== hello.device_id)) throw Error('DEVICE_ID_MISMATCH');
      deviceId = hello.device_id;
      if (typeof deviceId !== 'string' || !deviceId) throw Error('DEVICE_ID_REQUIRED');
      if (!Number.isSafeInteger(hello.max_accounts) || hello.max_accounts < 1 || hello.max_accounts > 256) throw Error('DEVICE_CAPACITY_SCHEMA');
      const { saved, persist } = openSyncStorage(deviceId);
      const pendingPushes = saved.pendingPushes ??= {};
      const device = new SyncDevice(path, currentPath, hello.max_message ?? 32000, deviceId);
      const inspect = (operation: Record<string, unknown>) => {
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        return preview ? preview.reads.read(operation, () => device.read(operation)) : device.read(operation);
      };
      const list = await inspect({ op: 'account.list' });
      if (!validDirectory(list?.accounts)) throw Error('ACCOUNT_LIST_SCHEMA');
      const remote = new Map<string, any>(list.accounts.map((a: any) => [a.id, a]));
      const toPush = options.displayOnly ? [] : accountId ? local.filter(a => a.metadata.id === accountId) : local;
      if (accountId && !toPush.length) throw Error('账号已变化，请重新选择');
      const capacityError = direction === 'push' && requiredCapacity(toPush, [...remote.keys()]) > hello.max_accounts
        ? `目标设备最多支持${hello.max_accounts}个账号，包含现有副本后超出容量；尚未下发` : undefined;
      if (capacityError && !preview) throw Error(capacityError);
      const targets = direction === 'push' ? toPush.map(a => a.metadata.id) : [...remote.keys()];
      // The same account records inspected here are used by the execution below.
      const plan = new Map<string, { decision?: ReturnType<typeof syncDecision>; bundle?: DeviceRecord<unknown>; card?: CardRecord; approval?: string; error?: unknown }>();
      const descriptions: string[] = [];
      for (const id of targets) {
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        const l = local.find(s => s.metadata.id === id), meta = remote.get(id);
        const name = l?.metadata.remark || l?.metadata.account_name || meta?.remark || meta?.account_name || id;
        if (l?.metadata.deploy_enabled === false) {
          descriptions.push(`${name}：${supportsDevice(l.metadata.provider) ? '未勾选下发' : '仅桌面'}，跳过${meta ? '；设备现有副本保留' : ''}`);
          continue;
        }
        try {
          if (direction === 'push' && l?.metadata.provider === 'openai-usage' && !hello.capabilities.openai_org_usage)
            throw Error('设备尚未支持 OpenAI 组织用量与费用，请先升级固件');
          const bundle = meta ? await inspect({ op: 'record.get', id, kind: 'bundle' }) : { revision: 0, value: null };
          const card = meta ? cardRecord(await inspect({ op: 'cards.get', id })) : { revision: 0, value: null };
          const r = meta ? remoteSnapshot(meta, bundle, card) : undefined;
          let approval: string | undefined, renew: boolean | undefined;
          if (direction === 'push' && l) {
            if (meta && meta.provider !== l.metadata.provider) throw Error('设备同名记录属于不同平台，请先核对账号');
            const mode = l.delivery ?? 'direct';
            const auth = mode === 'snapshot' ? {} : credentialStatus(await invoke('credential_status', {account:id}));
            if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
            const remoteAuth = meta ? await inspect({op:'record.get', id, kind:'credentials'}) : undefined;
            if (auth.device_hosts?.length && extendedProvider(l.metadata.provider)) l.bundle.hosts = auth.device_hosts;
            requireFeatures(hello, l);
            checkDelivery(auth, mode, deviceId, remoteAuth);
            approval = auth.approval_version;
            renew = auth.has_refresh_token || auth.owner === 'device' || auth.owner === 'transfer_pending';
            if (mode === 'direct' && renew && (!hello.capabilities.credential_backup || !hello.capabilities.credential_reclaim))
              throw Error('设备不支持续期备份与取回，请先升级固件');
          }
          const decision = syncDecision(direction, l, r, saved.accounts[id]);
          plan.set(id, { bundle, card, decision, approval });
          descriptions.push(describeSyncAccount(name, l?.metadata.provider ?? meta.provider, direction, decision, Object.keys(initialDrafts.get(id) ?? {}), l?.delivery, renew));
        } catch (error) {
          if (transportFailed(error)) throw error;
          plan.set(id, { error });
          descriptions.push(`${name}：预检失败，本次无法同步（${syncError(error)}）`);
        }
      }
      if (preview && direction === 'push') {
        await preview.reads.verify(() => device.verifyIdentity());
        if (!preview.current() || currentPath() !== path) return;
        const eligible: string[] = [];
        const errors: Record<string, string> = Object.create(null);
        for (const [id, entry] of plan) {
          if (entry.error) errors[id] = syncError(entry.error);
          else if (!remote.has(id) && remote.size >= hello.max_accounts) errors[id] = '设备账号已满';
          else if (entry.decision && entry.decision !== 'skip') eligible.push(id);
        }
        emitAppEvent('aqm-deployment-preview', {
          eligible, errors, ready: !capacityError && eligible.length > 0,
          summary: capacityError ?? (eligible.length ? `可下发 ${eligible.length} 个账号` : Object.values(errors)[0] ?? '暂无可下发的账号'),
        });
      }
      let plannedDisplay: unknown;
      let displayError: { detail: string; code?: string } | undefined;
      if (includeDisplay && h.display && h.mergeDisplay && hello.capabilities?.display_settings) {
        try {
          plannedDisplay = await inspect({ op: 'display.get' });
          normalizeDisplay((plannedDisplay as any)?.value);
        } catch (error) {
          if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
          if (transportFailed(error) || syncCode(error) === 'OTA_BUSY') throw error;
          plannedDisplay = undefined;
          displayError = { detail: syncError(error), code: syncCode(error) };
        }
      }
      const selected = [...plan.values()].filter(entry => entry.decision && entry.decision !== 'skip').length;
      const displayNote = !includeDisplay ? '本次不包含主页安排' : displayError
        ? `主页安排：读取失败，将跳过（${displayError.detail}）` : plannedDisplay
        ? `主页安排：${canonical(normalizeDisplay((plannedDisplay as any).value)) === initialDisplay ? '当前一致' : '两端不同，可能覆盖目标端安排'}`
        : '主页安排：设备不支持或读取不可用';
      const failedPrechecks = [...plan.values()].filter(entry => !entry.decision).length;
      const summary = capacityError ?? syncScopeSummary(deviceId, toPush, selected, targets.length - selected - failedPrechecks, displayNote, failedPrechecks);
      const fullSummary = [summary, ...descriptions].join('\n');
      const planSignature = canonical({ includeDisplay, initialDisplay, summary, descriptions, local, accounts: list.accounts, records: [...plan.entries()], display: plannedDisplay, drafts: targets.map(id => initialDrafts.get(id)) });
      if (preview) {
        // Pull publishes independently, even when every record was cached.
        if (direction === 'pull') await device.verifyIdentity();
        else await preview.reads.verify(() => device.verifyIdentity());
        if (!preview.current() || currentPath() !== path) return;
        previews[direction] = { signature: planSignature };
        const ready = !capacityError && (selected > 0 || !!plannedDisplay && failedPrechecks === 0);
        const notice = capacityError ?? (failedPrechecks ? `预检失败 ${failedPrechecks} 项` :
          displayError ? '主页安排读取失败' : direction === 'push' && selected === 0 ? '未选择要下发的账号' :
          !ready ? '暂无可同步内容' : undefined);
        emitAppEvent('aqm-sync-preview', { direction, summary, details: descriptions, ready, notice });
        return;
      }
      if ((direction === 'push' || accountId || previews[direction]?.signature !== planSignature) && !window.confirm(`${direction === 'push' ? '下发' : '读取'}前检查${options.displayOnly ? '（仅主页安排，不写入账号与凭据）' : ''}\n\n${fullSummary}\n\n继续执行？`)) {
        cancelledBeforeWrite = true;
        h.message('已取消，本次未写入任何配置');
        return;
      }
      await device.verifyIdentity();
      if (canonical(structuredClone(h.snapshots()).map(s => ({...s, metadata:{...s.metadata, deploy_enabled:supportsDevice(s.metadata.provider) && s.metadata.deploy_enabled !== false}}))) !== canonical(originalLocal)) throw Error('预检后桌面配置发生变化，尚未执行；请重新预检');
      const currentList = await device.read({ op: 'account.list' });
      if (canonical(currentList.accounts) !== canonical(list.accounts)) throw Error('预检后设备账号发生变化，尚未执行；请重新预检');
      if (targets.some(id => canonical(h.profileDraft?.(id)) !== canonical(initialDrafts.get(id)))) throw Error('预检后账号资料草稿发生变化，尚未执行；请重新预检');
      let stopped = '';
      let refreshAccounts = false;
      for (const id of targets) {
        const l = local.find(s => s.metadata.id === id), meta = remote.get(id);
        const provider = l?.metadata.provider ?? meta?.provider;
        const accountName = l?.metadata.remark || l?.metadata.account_name || meta?.remark || meta?.account_name || id;
        const name = provider ? `${provider} · ${accountName}` : accountName;
        const item: SyncReportItem = { id, name, provider, status: 'skipped', detail: '' }; items.push(item);
        if (stopped) { item.detail = stopped; continue; }
        if (h.path() !== path) { stopped = item.detail = '目标连接已改变，未执行'; continue; }
        if (l?.metadata.deploy_enabled === false) {
          item.detail = supportsDevice(l.metadata.provider) ? '未勾选下发' : '仅桌面账号';
          if (meta) item.detail += '；设备现有副本已保留';
          continue;
        }
        const label = `${direction === 'push' ? '下发' : '读取'} ${items.length}/${targets.length} · ${name}`;
        const progress = (stage: string) => {
          if (!stage.includes('等待重试')) item.stage = stage;
          h.message(`${label} · ${stage}`);
        };
        progress('核对设备配置');
        try {
          const planned = plan.get(id);
          if (planned?.error) throw planned.error;
          if (!planned?.bundle || !planned.card || !planned.decision) throw Error('预检结果不可用，请重试');
          const oldBundle = planned.bundle;
          const card = planned.card;
          if (meta) {
            const currentBundle = await device.read({ op: 'record.get', id, kind: 'bundle' });
            const currentCard = cardRecord(await device.read({ op: 'cards.get', id }));
            if (canonical(currentBundle) !== canonical(oldBundle) || canonical(currentCard) !== canonical(card)) throw Error('预检后设备配置发生变化，请重新预检');
          }
          const r = meta ? remoteSnapshot(meta, oldBundle, card) : undefined;
          let decision = planned.decision;
          if (direction === 'pull' && r && decision !== 'same' && Object.keys(initialDrafts.get(id) ?? {}).length > 0) decision = 'conflict';
          let candidate: DeviceRecord<unknown> | undefined;
          if (direction === 'push' && l && meta) {
            const pending = Object.hasOwn(pendingPushes, id) ? pendingPushes[id] : undefined;
            const matchesPending = pending && pending.accountRevision === meta.revision &&
              pending.metadata === canonical(accountValue(meta));
            if (matchesPending && r && pending.activationSignature &&
                r.bundleRevision === pending.bundleRevision + 1 &&
                configurationSignature(r) === pending.activationSignature) {
              saved.accounts[id] = stamp(r);
              delete pendingPushes[id];
              persist();
              decision = syncDecision(direction, l, r, saved.accounts[id]);
            }
            if (!r) decision = 'conflict';
            if (decision === 'conflict' && matchesPending && oldBundle.revision === pending.bundleRevision) {
              if (r && runtimeSignature(l.bundle) === runtimeSignature(r.bundle)) {
                decision = 'transfer';
              } else {
                candidate = await device.read({ op: 'record.get', id, kind: 'candidate' });
                if (candidate && (candidate.revision === pending.candidateRevision ||
                    canonical(candidate.value) === canonical(runtimeValue(l.bundle)))) decision = 'transfer';
              }
            }
            if (decision === 'conflict' && r && l.metadata.hide_name_on_device &&
                r.metadata.device_display_name === undefined && configurationSignature(l) === configurationSignature(r) &&
                card.value && canonical(l.cards) === canonical(card.value)) decision = 'transfer';
          }
          let choice: ConflictChoice | undefined;
          if (decision === 'conflict') {
            const draftFields = describeProfileDraft(Object.keys(initialDrafts.get(id) ?? {}));
            const reason = !saved.accounts[id] ? '没有与此设备的同步基线，本地与设备内容不同' : direction === 'pull' ? '本地存在尚未同步的编辑，读取会覆盖这些编辑' : '设备内容在上次同步后发生变化，下发会覆盖设备修改';
            choice = await h.resolveConflict({ direction, id, name, reason: reason + (draftFields ? `；使用设备配置将覆盖未保存的账号资料草稿：${draftFields}` : '') });
            if (choice === 'cancel') { stopped = '已取消，未执行'; item.status = 'conflict'; item.detail = '用户取消'; continue; }
            if (choice === 'skip') { item.status = 'conflict'; item.detail = '保留双方版本'; continue; }
            if (choice === 'device' && r) {
              const complete = await mergeRemote(r, item, true, true);
              item.status = complete ? 'success' : 'failed';
              item.detail = complete ? '采用设备版本' : '已采用设备配置，部分读取未完成';
              continue;
            }
            if (choice === 'local' && direction === 'pull') { item.detail = '保留本地编辑；设备数据未覆盖'; continue; }
            if (choice !== 'local') { item.status = 'conflict'; item.detail = '设备没有完整配置'; continue; }
          }
          if (decision === 'skip') { item.detail = '设备没有已启用的配置'; continue; }
          if (direction === 'pull') {
            if (!r) { item.detail = '设备没有完整配置'; continue; }
            const complete = await mergeRemote(r, item, decision !== 'same');
            item.status = complete ? (decision === 'same' ? 'same' : 'success') : 'failed';
            item.detail = complete ? '已核对配置与运行状态' : '配置已核对，认证或额度读取未完成';
          } else if (l) {
            requireFeatures(hello, l);
            refreshAccounts = true;
            if (!l.bundle.snapshot_only && planned.approval !== credentialStatus(await invoke('credential_status', {account:id})).approval_version)
              throw Error('AUTH_CREDENTIALS_CHANGED');
            await push(l, meta, r, oldBundle, candidate, card, device, hello, saved, pendingPushes, persist, progress, item, planned.approval);
          }
        } catch (error) {
          item.status = 'failed';
          item.code = syncCode(error);
          item.detail = plan.get(id)?.error ? `预检未通过，未写入此账号。${syncError(error)}` : `${syncError(error)}；此前步骤可能已生效，重新连接同一设备后可重试，重试会核对设备版本` ;
          if (transportFailed(error)) stopped = '设备通信中断，未执行；重新连接同一设备后可重试';
        }
      }
      if (includeDisplay && displayError && h.display && h.mergeDisplay) {
        items.push({ id: '__display__', name: '设备显示安排', stage: '设备显示安排', status: 'failed', ...displayError });
      } else if (includeDisplay && !stopped && h.path() === path && h.display && h.mergeDisplay) {
        try {
          if (direction === 'push' && items.some(item => item.status === 'failed' || item.status === 'conflict')) throw Error('部分账号未完全同步，主页安排未覆盖；处理失败项后可重试');
          const detail = await syncDisplay(device, hello, direction, saved, persist, local, plannedDisplay, initialDisplay);
          items.push({ id: '__display__', name: '设备显示安排', stage: '设备显示安排', status: detail?.includes('跳过') || detail?.includes('保留桌面') ? 'skipped' : 'success', detail: detail ?? '已核对' });
        }
        catch (error) {
          items.push({ id: '__display__', name: '设备显示安排', stage: '设备显示安排', status: 'failed', detail: syncError(error), code: syncCode(error) });
          if (transportFailed(error)) stopped = '设备通信中断，未执行';
        }
      }
      if (includeDisplay && h.display && h.mergeDisplay && !items.some(item => item.id === '__display__')) {
        items.push({ id: '__display__', name: '设备显示安排', stage: '设备显示安排', status: 'skipped',
          detail: stopped || '目标连接已改变，主页安排未执行' });
      }
      const success = items.filter(i => i.status === 'success' || i.status === 'same').length;
      if (refreshAccounts && !stopped && h.path() === path) {
        const refreshed = await Promise.resolve().then(() => device.read({ op: 'account.list' })).catch(() => null);
        if (validDirectory(refreshed?.accounts) && currentPath() === path) publishDirectory(refreshed.accounts);
      }
      else if (!stopped && currentPath() === path) publishDirectory(list.accounts);
      const failures = items.filter(i => i.status === 'failed');
      const conflicts = items.filter(i => i.status === 'conflict').length;
      const counts = `${success}成功／一致，${failures.length}失败，${conflicts}冲突，${items.filter(i => i.status === 'skipped').length}跳过`;
      const detail = failures[0] ? `。首个失败项：${failures[0].name} · ${failures[0].detail}` : '';
      h.message(`${direction === 'push' ? '下发' : '读取'}完成：${counts}${detail}`, failures.length > 0 || conflicts > 0);

      async function mergeRemote(r: RemoteSnapshot, item: SyncReportItem, update = true, replaceProfileDraft = false) {
        let complete = true;
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        // Recheck edits made while device reads or conflict dialogs were open.
        if (canonical(h.profileDraft?.(r.metadata.id)) !== canonical(initialDrafts.get(r.metadata.id))) throw Error('同步期间账号资料草稿发生变化，已保留；请重新预检');
        const before = originalLocal.find(s => s.metadata.id === r.metadata.id);
        const current = h.snapshots().find(s => s.metadata.id === r.metadata.id);
        if ((before && !current) || (!before && current) || (before && current && (current.metadata.deploy_enabled === false || snapshotSignature(before) !== snapshotSignature(current)))) throw Error('读取期间本地编辑再次变化，已保留；请重试');
        if (update) {
          const { device_display_name, ...metadata } = r.metadata;
          const hide_name_on_device = device_display_name !== undefined;
          await h.merge({ metadata: { ...metadata, hide_name_on_device, deploy_enabled: before?.metadata.deploy_enabled ?? true }, bundle: r.bundle, cards: r.cards }, replaceProfileDraft);
        }
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        item.configuration = update ? '已读取' : '一致';
        const prior = saved.accounts[r.metadata.id];
        const baseline = stamp(r);
        if (r.bundle.snapshot_only && prior?.snapshot && prior.signature === baseline.signature &&
            prior.accountRevision === baseline.accountRevision && prior.bundleRevision === baseline.bundleRevision) baseline.snapshot = true;
        saved.accounts[r.metadata.id] = baseline;
        persist();
        const auth = await invoke('credential_status', { account: r.metadata.id }).then(credentialStatus)
          .catch(() => credentialStatus(null));
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        if (r.bundle.snapshot_only) {
          item.authentication = '快照不包含凭据';
        } else if (auth.state === 'missing' && (!canRenew(r.metadata.provider) || extendedProvider(r.metadata.provider))) {
          item.authentication = '仅读取配置，电脑独立查询需补充密钥或完整授权资料';
        } else if (h.path() === path && (auth.owner === 'device' || auth.state === 'missing')) {
          await device.verifyIdentity();
          item.authentication = '已读取设备访问凭据';
          await invoke('credential_pull_access', { account: r.metadata.id, path, deviceId }).catch(() => {
            complete = false;
            item.authentication = '读取失败，保留原有凭据';
            emitAppEvent('aqm-task', { account: r.metadata.id, level: 'info', message: '配置已读取，未能同步设备访问凭据。若设备负责续期，可在账号设置查看历史备份和取回状态。' });
          });
        } else if (auth.state === 'unavailable' || !auth.owner && auth.state !== 'missing') {
          complete = false;
          item.authentication = '无法核验凭据归属';
          emitAppEvent('aqm-task', { account: r.metadata.id, level: 'info', message: '配置已读取，暂时无法核验桌面凭据归属。' });
        }
        item.authentication ||= '保留桌面凭据';
        emitAppEvent('aqm-auth-changed', { account: r.metadata.id });
        const result = await device.read({ op: 'query.result', id: r.metadata.id }).catch(() => null);
        if (currentPath() !== path) throw Error('DEVICE_ID_MISMATCH');
        const previousTime = h.quotaTime?.(r.metadata.id);
        const reportedTime = typeof result?.queried_at === 'number' && Number.isFinite(result.queried_at) && result.queried_at > 0 ? (result.queried_at < 1e12 ? result.queried_at * 1000 : result.queried_at) : undefined;
        if (result?.ok && (r.bundle.snapshot_only || result.source === 'desktop_snapshot')) {
          if (!previousTime && reportedTime && result.source === 'desktop_snapshot' && result.data?.metrics?.length) {
            publishQueryMetrics(r.metadata.id, result, 'desktop_snapshot');
            item.quota = '已读取历史快照，设备未独立查询';
          } else item.quota = '设备显示电脑快照，已保留电脑原有查询结果';
        } else if (result?.ok && previousTime && (!reportedTime || reportedTime < previousTime)) { item.quota = `设备额度较旧或缺少时间，保留桌面结果（${new Date(previousTime).toLocaleString()}）`; }
        else if (result?.ok) { item.quota = '已读取设备结果'; publishQueryMetrics(r.metadata.id, result, 'device'); }
        else {
          complete = false;
          item.quota = `读取失败或暂无结果，保留原有额度${previousTime ? `（${new Date(previousTime).toLocaleString()}）` : '及其时间'}`;
          emitAppEvent('aqm-task', { account: r.metadata.id, level: 'info', message: '设备额度读取失败或暂无结果，保留桌面已有额度及其时间。' });
        }
        return complete;
      }
    } catch (error) {
      if (preview) {
        if (!preview.current() || otaActive || otaGeneration !== otaAtStart) return;
        clearPreview(direction, `预检失败：${syncError(error)}`, true);
        return;
      }
      batchError = error;
      throw error;
    } finally {
      if (preview) return;
      running = false;
      const report: SyncReport = { device_id: deviceId, direction, time: Date.now(), items,
        ...(batchError ? { status: 'failed', stage: '核对设备配置', code: syncCode(batchError), message: syncError(batchError) } : {}) };
      if (!cancelledBeforeWrite) {
        appendSyncHistory(report);
        emitAppEvent('aqm-sync-report', report);
      }
      background.update(true);
    }
  }
  async function push(snapshot: AccountSnapshot, previous: any, remote: RemoteSnapshot | undefined,
                      oldBundle: DeviceRecord<unknown>, prefetchedCandidate: DeviceRecord<unknown> | undefined,
                      card: CardRecord, device: SyncDevice, hello: any, saved: DeviceBaseline,
                      pendingPushes: Record<string, PendingPush>, persist: () => void, progress: SyncProgress, item: SyncReportItem, approvalVersion?: string) {
    const { cards, bundle } = snapshot;
    const id = snapshot.metadata.id;
    if (!cards) throw Error('此账号缺少两套卡片布局，请重新保存卡片布局');
    if (new TextEncoder().encode(bundle.script).length > 8192) throw Error('查询脚本超过设备8KiB限制，尚未下发');
    if (!Number.isInteger(bundle.interval_seconds) || bundle.interval_seconds < 60 || bundle.interval_seconds > 86400 || !bundle.hosts.length)
      throw Error('请检查账号查询域名与刷新间隔');

    const metadata = deviceAccountValue(snapshot.metadata, true);
    const metadataSignature = canonical(metadata);
    const metadataChanged = !previous || canonical(accountValue(previous)) !== metadataSignature;
    const runtimeChanged = !remote || runtimeSignature(remote.bundle) !== runtimeSignature(bundle);
    let accountRevision: number = previous?.revision ?? 0;
    const candidate = runtimeChanged
      ? prefetchedCandidate ?? (previous ? await device.read({ op: 'record.get', id, kind: 'candidate' }) : { revision: 0, value: null })
      : undefined;
    if (metadataChanged || runtimeChanged) {
      pendingPushes[id] = {
        metadata: metadataSignature,
        accountRevision: accountRevision + Number(metadataChanged),
        bundleRevision: oldBundle.revision,
        candidateRevision: candidate?.revision ?? 0,
      };
      persist();
    }
    if (metadataChanged) {
      progress('写入账号资料');
      accountRevision = await device.account(id, accountRevision, metadata, progress);
      item.configuration = '账号资料已写入';
    }

    let staged: number | undefined;
    if (candidate) {
      progress('传输候选配置');
      staged = await device.stage(id, candidate, runtimeValue(bundle), progress);
      item.configuration = [item.configuration, '候选配置已暂存'].filter(Boolean).join('，');
      const pending = pendingPushes[id];
      pending.candidateRevision = staged;
      persist();
    }

    progress('同步认证');
    await device.verifyIdentity();
    let auth: { revision?: number; owner?: string; changed?: boolean };
    if (bundle.snapshot_only) {
      auth = {revision:0, changed:false};
      item.authentication = '仅显示快照，无凭据';
    } else try {
      auth = await invoke('credential_transfer', { account: id, path: device.path, deviceId: hello.device_id, accessOnly: snapshot.delivery === 'access', approvalVersion });
      item.owner = auth.owner;
      item.authentication = auth.owner === 'device' ? '已同步，由设备续期' : '已同步';
    } catch (error) {
      const latest = await invoke('credential_status', { account: id }).then(credentialStatus)
        .catch(() => credentialStatus(null));
      item.owner = latest.owner;
      item.authentication = '同步失败或结果未确认，请重试核对';
      throw error;
    } finally {
      emitAppEvent('aqm-auth-changed', { account: id });
    }
    if (typeof auth.revision !== 'number' || !Number.isSafeInteger(auth.revision) || auth.revision < (bundle.snapshot_only ? 0 : 1))
      throw Error('设备认证版本无法确认，未启用配置');

    let bundleRevision = oldBundle.revision;
    if (staged !== undefined) {
      pendingPushes[id].activationSignature = configurationSignature(snapshot);
      persist();

      progress('启用正式配置');
      const expectedRuntime = runtimeSignature(bundle);
      bundleRevision = await device.activate(id, bundleRevision, staged, accountRevision, auth.revision,
        stored => stored && runtimeSignature(stored) === expectedRuntime, progress);
      item.configuration = [item.configuration, '正式配置已启用'].filter(Boolean).join('，');
    }

    const priorCards = card.value ?? resolveDraftLayouts(snapshot.metadata.provider, {});
    saved.accounts[id] = { signature: snapshotSignature({ ...snapshot, cards: priorCards }), accountRevision, bundleRevision };
    delete pendingPushes[id];
    persist();

    progress('保存两套卡片布局');
    const cardsRevision = await device.cards(id, card, cards, progress);
    item.configuration = [item.configuration, '两套布局已确认'].filter(Boolean).join('，');
    if (bundle.snapshot_only && snapshot.sample) {
      progress('写入额度快照');
      await device.putSnapshot(id, accountRevision, bundleRevision, snapshot.sample, progress);
      item.quota = '已写入桌面额度快照，设备不联网查询';
    }
    saved.accounts[id] = { signature: snapshotSignature(snapshot), accountRevision, bundleRevision, snapshot:bundle.snapshot_only };
    persist();

    const changed = metadataChanged || runtimeChanged || auth.changed || cardsRevision !== card.revision;
    item.configuration ||= changed ? '已同步' : '一致';
    item.quota ||= snapshot.metadata.enabled ? '由设备按配置查询' : '此账号已停用，设备暂停查询';
    if (bundle.snapshot_only) {
      item.status = 'success';
      item.detail = '快照和卡片已同步，未下发凭据';
      return;
    }
    item.status = changed ? 'success' : 'same';
    item.detail = runtimeChanged ? '配置已启用，两套卡片已生效' :
      changed ? '账号配置、认证和两套卡片已同步' : '账号配置、认证和两套卡片一致';
  }
  async function syncDisplay(connection: SyncDevice, hello: any, direction: 'push' | 'pull', saved: DeviceBaseline, persist: () => void, snapshots: AccountSnapshot[], planned: unknown, initial?: string) {
    if (!h.display || !h.mergeDisplay) return;
    const original = normalizeDisplay(JSON.parse(initial ?? '{}'));
    const displayEdited = () => {
      const current = normalizeDisplay(h.display!());
      // Pulling new accounts appends them to the shell order; that is not a user edit.
      return canonical({ ...current, order: current.order.filter(id => original.order.includes(id)) }) !== canonical(original);
    };
    if (!hello.capabilities?.display_settings) throw Error('设备固件不支持显示顺序与主页选择，请升级后同步显示安排');
    const remote = await connection.read({ op: 'display.get' });
    if (canonical(remote) !== canonical(planned)) throw Error('预检后设备主页安排发生变化，请重新预检');
    if (displayEdited()) throw Error('同步期间显示安排发生变化，已保留本地编辑；请重试');
    const device = normalizeDisplay(remote.value), local = normalizeDisplay(h.display());
    const eligible = new Set(snapshots.filter(s => supportsDevice(s.metadata.provider) && s.metadata.deploy_enabled !== false).map(s => s.metadata.id));
    const desired = normalizeDisplay({ order: local.order.filter(id => eligible.has(id)), home_left: local.home_left && eligible.has(local.home_left) ? local.home_left : null, home_right: local.home_right && eligible.has(local.home_right) ? local.home_right : null });
    const l = canonical(desired), r = canonical(device);
    if (l === r) { saved.display = r; saved.displayLocal = l; persist(); return '两端一致'; }
    const targetChanged = direction === 'push' ? remote.revision > 0 && saved.display !== r : saved.display ? (saved.displayLocal ?? saved.display) !== initial : original.order.length > 0;
    let choice: ConflictChoice = direction === 'push' ? 'local' : 'device';
    if (targetChanged) choice = await h.resolveConflict({ direction, id: '__display__', name: '设备显示顺序与主页', reason: direction === 'pull' ? '读取会替换本地尚未同步的显示安排' : '设备显示安排与上次同步基线不同' });
    if (choice === 'cancel' || choice === 'skip') return '已跳过，保留两端安排';
    await connection.verifyIdentity();
    if (targetChanged && canonical(await connection.read({ op: 'display.get' })) !== canonical(remote))
      throw Error('选择冲突期间设备主页安排发生变化，请重新预检');
    if (displayEdited()) throw Error('选择冲突期间显示安排发生变化，已保留本地编辑；请重试');
    if (choice === 'device') { h.mergeDisplay(device); saved.display = r; saved.displayLocal = canonical(normalizeDisplay(h.display())); persist(); return '已读取设备安排'; }
    if (direction === 'pull') return '保留桌面安排';
    const present = await connection.read({ op: 'account.list' });
    if (displayEdited()) throw Error('下发前显示安排发生变化，已保留本地编辑；请重试');
    if (!validDirectory(present?.accounts)) throw Error('ACCOUNT_LIST_SCHEMA');
    const ids = new Set(present.accounts.map((a: any) => a.id));
    if (desired.order.some(id => !ids.has(id))) throw Error('部分账号尚未成功下发，显示安排未覆盖；修复失败项后重试');
    await connection.display(remote.revision, desired, h.message);
    saved.display = l; saved.displayLocal = l; persist();
    return '已下发设备安排';
  }
  function publishDirectory(records: DeviceAccountEntry[]) {
    emitAppEvent('aqm-device-accounts', { records });
  }

  function clearPreview(direction: 'push' | 'pull', summary: string, failed = false, keepDeployment = false) {
    delete previews[direction];
    if (direction === 'push' && !keepDeployment) emitAppEvent('aqm-deployment-preview', { ready: false, summary, eligible: [], errors: {} });
    emitAppEvent('aqm-sync-preview', { direction, summary, ready: false, notice: failed ? summary : undefined });
  }

  const background = new SyncPreview({
    key() {
      const path = h.path(), target = h.target?.();
      if (running || otaActive || !path || target && !target.id) return;
      const accounts = h.snapshots();
      // The single-canvas projection follows the editor. Only the two actual
      // card layouts, runtime and delivery options are synchronized.
      return {
        deployment: JSON.stringify([path, target, accounts.map(account => ({
          ...account, bundle: account.cards ? runtimeValue(account.bundle) : account.bundle,
        }))]),
        arrangement: JSON.stringify([h.display?.(), accounts.map(account =>
          Object.keys(h.profileDraft?.(account.metadata.id) ?? {}).sort())]),
      };
    },
    paused: () => !!h.paused?.(),
    clear(error, keepDeployment) {
      const summary = error ? `预检失败：${syncError(error)}` :
        otaActive ? '固件升级期间暂停预检' : h.path() ? '正在检查同步范围…' : '请先连接目标设备';
      for (const direction of ['push', 'pull'] as const) clearPreview(direction, summary, !!error, keepDeployment);
    },
    async check(current) {
      const target = h.target?.(), path = h.path();
      const preview = { reads: new PreviewReads(), current: () => current() && path === h.path() &&
        (!target || (h.target?.().id === target.id && h.target?.().generation === target.generation)) };
      await execute('push', { preview });
      if (preview.current() && !running) await execute('pull', { preview });
    },
  });
  const inputsChanged = () => { if (!running) background.update(); };
  const recheck = () => { if (!running) background.update(true); };
  for (const signal of ['aqm-config', 'aqm-library', 'aqm-account', 'aqm-sync-inputs'] as const)
    document.addEventListener(signal, inputsChanged);
  document.addEventListener('aqm-auth-changed', recheck);
  document.addEventListener('aqm-sync-preview-retry', recheck);
  window.addEventListener('aqm-ota-active', event => {
    const next = typeof event.detail === 'boolean' ? event.detail : event.detail.active;
    if (otaActive === next) return;
    otaActive = next;
    ++otaGeneration;
    background.update(true);
  });
  background.update();
  for (const direction of ['push', 'pull'] as const) document.addEventListener(`aqm-${direction}-all`, () => void h.work(() => execute(direction)));
  document.addEventListener('aqm-push-accounts', () => void h.work(() => execute('push', { accountsOnly: true })));
  async function refreshSnapshot(local: AccountSnapshot) {
    const target = h.target?.(), path = h.path(), id = local.metadata.id;
    if (!target?.id || !path || running || otaActive || !local.bundle.snapshot_only || !local.sample ||
        !local.metadata.enabled || local.metadata.deploy_enabled === false) return;
    const stamp = openSyncStorage(target.id).saved.accounts[id];
    if (!stamp?.snapshot || stamp.signature !== snapshotSignature(local)) return;
    const current = () => !running && !otaActive && h.target?.().generation === target.generation &&
      h.target?.().id === target.id && h.path() === path ? path : '';
    const device = new SyncDevice(path, current, 32000, target.id);
    try {
      await device.verifyIdentity();
      await device.putSnapshot(id, stamp.accountRevision, stamp.bundleRevision, local.sample, () => {});
    } catch (error) {
      if (current()) emitAppEvent('aqm-task', {account:id, level:'info', message:'额度快照未更新，请重新同步。' + syncError(error)});
    }
  }
  return { refreshSnapshot, applyHome: () => execute('push', { displayOnly:true }), pushAll: () => execute('push'), pullAll: () => execute('pull'), pushAccount: (id: string) => execute('push', { accountId: id }) };
}
