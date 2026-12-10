import type { Account } from './accounts.ts';
import type { CredentialStatus } from './credential-ownership.ts';
import { loginKind } from './platforms.ts';
import { supportsDevice } from './model/providers.ts';

export function credentialLabel(account: Account, status?: CredentialStatus): string | undefined {
  if (status?.state === 'missing') return '未配置认证';
  if (status?.state === 'unavailable') return '认证状态不可读';
  // Desktop-only providers do not participate in device credential handoff.
  // Credential fields alone cannot establish their provider-specific renewal capability.
  if (!supportsDevice(account.provider)) return undefined;
  if (loginKind(account.provider) === 'key') return 'API Key 无需续期';
  if (!status) return '续期状态读取中';
  switch (status.owner) {
    case 'device': return status.device_refresh_bound ? '设备续期' : '续期归属未确认';
    case 'transfer_pending': return '续期移交待确认';
    case 'reclaim_pending': return '续期取回待确认';
    case 'device_removed': return '设备续期凭据已移除';
    case 'desktop':
      if (!status.has_refresh_token) return '无桌面续期凭据';
      return '桌面可尝试续期';
    default: return '续期归属未确认';
  }
}
