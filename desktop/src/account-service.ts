import type { Provider } from './model.ts';
import { authHint, platformNames } from './platforms.ts';

export type ServicePolicy = { kind: 'optional' | 'required' | 'managed' | 'official-choice'; description: string; defaultUrl?: string };
export const glmPlanServices = [
  { name: '中国区', url: 'https://open.bigmodel.cn' },
  { name: '国际区', url: 'https://api.z.ai' },
] as const;

export function servicePolicy(provider: Provider): ServicePolicy {
  if (provider === 'deepseek') return { kind: 'optional', defaultUrl: 'https://api.deepseek.com', description: '默认使用 DeepSeek 官方服务；可填写兼容服务地址，留空时优先采用导入地址。' };
  if (provider === 'newapi' || provider === 'sub2api') return { kind: 'required', description: `请填写 ${platformNames[provider]} 实例的 HTTPS 地址；导入资料已有 base_url 时可留空。` };
  if (provider === 'glm-coding-plan') return {
    kind: 'official-choice', defaultUrl: glmPlanServices[0].url,
    description: '请选择套餐 API Key 的地区。留空时先使用导入资料中的服务地址，默认使用中国区。',
  };
  const descriptions: Partial<Record<Provider, string>> = {
    codex: '使用 Codex 官方服务和 OpenAI 授权地址，无需填写 API 地址。',
    claude: '使用 Claude 官方订阅服务和授权地址，无需填写 API 地址。',
    antigravity: '使用 Antigravity 官方额度服务与 Google 授权地址，无需填写 API 地址。',
  };
  return { kind: 'managed', description: descriptions[provider] ?? `${platformNames[provider]} 使用平台官方服务及认证中的产品、区域路由。${authHint(provider)}` };
}

export function resolveAccountService(provider: Provider, override: string, credentials: Record<string, unknown>): { credentials: Record<string, unknown>; baseUrl: string; hosts?: string[] } {
  const clean = { ...credentials };
  const policy = servicePolicy(provider);
  if (policy.kind === 'managed') {
    delete clean.base_url;
    return { credentials: clean, baseUrl: '' };
  }
  const imported = credentials.base_url;
  const candidate = override.trim() || (typeof imported === 'string' ? imported.trim() : '') || policy.defaultUrl;
  if (!candidate) throw Error(`请填写 ${platformNames[provider]} 实例的 HTTPS 服务地址，或导入包含 base_url 的认证资料`);
  let url: URL;
  try { url = new URL(candidate); } catch { throw Error('服务地址格式无效，请输入完整的 HTTPS 地址'); }
  if (url.protocol !== 'https:' || !url.hostname || url.username || url.password || url.search || url.hash || candidate.includes('?') || candidate.includes('#') || /[\s\\]/.test(candidate))
    throw Error('服务地址必须使用 HTTPS，且不能包含用户名、密码、查询参数或片段');
  // URL normalizes an explicit :443 away. The shared Lua runtime rejects
  // every colon in the authority, including IPv6 literals.
  if (url.port || url.hostname.includes(':'))
    throw Error('服务地址仅支持 HTTPS 默认端口 443，请使用域名或 IPv4 地址');
  if (!/^[a-z0-9.-]{1,253}$/.test(url.hostname))
    throw Error('服务地址主机名含有不支持的字符或过长');
  const baseUrl = url.toString().replace(/\/+$/, '');
  if (policy.kind === 'official-choice' && !glmPlanServices.some((service) => service.url === baseUrl))
    throw Error('请选择 GLM Coding Plan 的中国区或国际区官方服务');
  clean.base_url = baseUrl;
  return { credentials: clean, baseUrl, hosts: [url.hostname] };
}
