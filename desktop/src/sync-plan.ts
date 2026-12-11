import { supportsDevice, type Provider } from './model.ts';
import { canRenew, type Delivery } from './model/providers.ts';
import type { AccountSnapshot, syncDecision } from './sync-state.ts';

export function syncScopeSummary(deviceId: string, scope: AccountSnapshot[], selected: number, skipped: number, display: string, failed = 0) {
  const desktopOnly = scope.filter(account => !supportsDevice(account.metadata.provider)).length;
  const unchecked = scope.filter(account => supportsDevice(account.metadata.provider) && account.metadata.deploy_enabled === false).length;
  return [
    `目标设备：${deviceId}`, `纳入 ${selected} 项；跳过 ${skipped} 项${failed ? `；预检失败 ${failed} 项` : ''}`,
    `桌面账号库：未勾选 ${unchecked} 项，仅桌面 ${desktopOnly} 项`,
    display, '设备上的账号副本会保留。',
  ].join('\n');
}

const profileDraftLabels: Record<string, string> = { account_name: '账号名称', remark: '备注', enabled: '启用状态', hide_name_on_device: '设备隐藏账号名称' };

export function describeProfileDraft(fields: string[]) {
  return fields.map(field => profileDraftLabels[field] ?? field).join('、');
}

export function describeSyncAccount(name: string, provider: Provider, direction: 'push' | 'pull',
  decision: ReturnType<typeof syncDecision>, draftFields: string[], delivery: Delivery = 'direct', refresh?: boolean) {
  const notes: string[] = [];
  if (decision === 'skip') return `${name}：缺少已启用的配置，跳过`;
  if (decision === 'same') notes.push('配置一致');
  else notes.push(direction === 'push' ? '将下发配置' : '将读取设备配置');
  if (direction === 'push') {
    if (delivery === 'snapshot') notes.push('仅发送额度快照与显示资料，后续自动同步新额度，不发送凭据');
    else if (provider === 'openai-usage') notes.push('复制组织 Admin API Key，电脑与设备可独立查询');
    else if (provider === 'copilot') notes.push('复制 GitHub 根访问令牌，权限可能超出额度查询，失效需重新授权');
    else if (delivery === 'access') notes.push('仅复制访问凭据，失效后需重新下发，续期权留在电脑');
    else if (canRenew(provider) && refresh !== false) notes.push('检查认证，可能将续期权移交给此设备，之后由设备独占续期');
    else notes.push(canRenew(provider) ? '复制访问凭据，失效后需重新授权' : '复制查询密钥，电脑与设备可独立查询');
  }
  if (decision === 'conflict') notes.push('两端配置存在冲突，执行时需选择');
  if (draftFields.length && (decision === 'conflict' || direction === 'pull' && decision !== 'same')) notes.push(`使用设备配置将覆盖未保存的账号资料草稿：${describeProfileDraft(draftFields)}`);
  return `${name}：${notes.join('；')}`;
}
