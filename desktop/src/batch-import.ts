import { inspectCredentials, safeAuthError } from './auth.ts';
import { createWizardDraft, type WizardDraft } from './wizard.ts';
import type { Provider } from './model.ts';
export const batchLimit = 100;
export type BatchItem = { draft: WizardDraft; selected: boolean; status: 'ready' | 'verified' | 'saved' | 'failed' | 'duplicate'; message: string; duplicateReason?: 'credentials' | 'name' };
export function renameBatchItem(item: BatchItem, name: string) {
  if (item.status === 'saved') return;
  item.draft.name = name.trim(); item.draft.tested = false;
  if (item.duplicateReason === 'credentials') return;
  item.duplicateReason = undefined; item.status = 'ready'; item.selected = true;
  item.message = '名称已更新，请重新验证';
}
const accountName = (draft: WizardDraft) => draft.name || draft.account?.account_name || '';
export function importBatch(text: string, provider: Provider): BatchItem[] {
  const result = inspectCredentials(text, provider);
  const values = result.candidates ?? (result.credentials ? [result.credentials] : []);
  if (!values.length) throw Error(result.message);
  if (values.length > batchLimit) throw Error(`单次最多导入${batchLimit}项，请拆分文件`);
  const seen = new Set<string>();
  return values.map(value => {
    const inspection = inspectCredentials(JSON.stringify(value), provider);
    const displayFields = ['name', 'account_name', 'email', 'remark'];
    // Each account owns its refresh rotation. Never create two owners of the same
    // refresh token, even when the export uses different names or account routes.
    const refresh = typeof value.refresh_token === 'string' && value.refresh_token.trim() ? value.refresh_token : undefined;
    const fingerprint = refresh ? JSON.stringify(['refresh_token', refresh])
      : JSON.stringify(Object.entries(value).filter(([key]) => !displayFields.includes(key)).sort(([a], [b]) => a.localeCompare(b)));
    const duplicate = inspection.ok && seen.has(fingerprint);
    if (inspection.ok) seen.add(fingerprint);
    const draft = createWizardDraft(provider);
    draft.method = 'paste'; draft.input = JSON.stringify(value);
    draft.name = [value.account_name, value.email, value.name, value.account_id].find(v => typeof v === 'string' && !!v.trim()) as string || '';
    draft.remark = typeof value.remark === 'string' ? value.remark : '';
    draft.baseUrl = typeof value.base_url === 'string' ? value.base_url : '';
    return { draft, selected: inspection.ok && !duplicate, status: duplicate ? 'duplicate' : inspection.ok ? 'ready' : 'failed', duplicateReason: duplicate ? 'credentials' : undefined, message: duplicate ? (refresh ? '重复刷新认证，已跳过；修改名称或账号路由不会解除重复' : '重复认证项，已跳过；改名不会解除凭据重复') : inspection.ok ? '待真实查询验证' : inspection.message };
  });
}
export async function processBatch(items: BatchItem[], commit: boolean,
  query: (draft: WizardDraft, commit: boolean) => Promise<{ account: any; report: any }>,
  duplicate: (draft: WizardDraft) => boolean, changed: () => void = () => {}, cancelled: () => boolean = () => false) {
  for (const item of items) {
    if (cancelled()) break;
    if (!item.selected || item.status === 'saved' || item.duplicateReason === 'credentials') continue;
    if (commit && (!item.draft.tested || item.status !== 'verified')) continue;
    if (duplicate(item.draft) || items.some(other => other !== item && other.status === 'saved' && other.draft.provider === item.draft.provider && !!accountName(item.draft) && accountName(other.draft) === accountName(item.draft))) { item.status = 'duplicate'; item.duplicateReason = 'name'; item.selected = false; item.message = '已有同平台同名账号，请修改名称后重新验证；不会覆盖'; changed(); continue; }
    item.duplicateReason = undefined;
    item.draft.tested = false;
    try {
      item.message = commit ? '正在保存前复验…' : '正在真实查询…'; changed();
      const result = await query(item.draft, commit);
      if (!result.report?.ok || !result.report?.data?.metrics?.length) throw Error('未返回有效额度，请检查认证和数据源');
      item.draft.account = result.account; item.draft.tested = true;
      item.status = commit ? 'saved' : 'verified';
      item.message = commit ? '已保存' : '验证成功，等待确认保存';
    } catch (error) { item.status = 'failed'; item.message = safeAuthError(error); }
    changed();
  }
}
