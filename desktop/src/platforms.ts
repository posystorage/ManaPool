import type { Provider } from './model.ts';
export const platformNames: Record<Provider, string> = {
  deepseek:'DeepSeek', codex:'Codex', claude:'Claude', antigravity:'Antigravity', newapi:'New API', sub2api:'Sub2API',
  copilot:'GitHub Copilot', kiro:'Kiro', grok:'Grok CLI', codebuddy:'CodeBuddy 国际', 'codebuddy-cn':'CodeBuddy 国内',
  workbuddy:'WorkBuddy', zcode:'ZCode Start Plan', trae:'Trae 国际', 'trae-solo':'Trae SOLO 国际', 'trae-cn':'Trae 国内', 'trae-solo-cn':'Trae SOLO 国内',
  'kimi-code':'Kimi Code', 'kimi-api':'Kimi 开放平台',
  'glm-coding-plan':'GLM Coding Plan',
  'openai-usage':'OpenAI 组织用量与费用',
};
export function loginKind(p: Provider): 'oauth' | 'provider' | 'import' | 'key' {
  if (['deepseek','newapi','sub2api','kimi-code','kimi-api','glm-coding-plan','openai-usage'].includes(p)) return 'key';
  if (['codex','claude','antigravity'].includes(p)) return 'oauth';
  if (['grok','codebuddy','codebuddy-cn','workbuddy'].includes(p)) return 'provider';
  return 'import';
}
export function authHint(p: Provider): string {
  const hint: Partial<Record<Provider,string>> = {
    copilot:'导入GitHub根访问令牌（github_access_token/access_token），根令牌可能有其他 GitHub 权限，下发会在设备保存副本。失效后需重新导入。',
    kiro:'导入认证并保留auth_method、runtime_region和profile_arn。Builder ID/企业续期还需原idc_region、client_id/client_secret及注册有效期；社会登录与IdC不可混用。',
    grok:'Grok CLI订阅认证使用Device Code；普通xAI API Key不代表CLI额度。导入时保留AT/RT、client_id与client_version。',
    codebuddy:'国际版独立认证，保留uid、enterprise_id和domain；专用浏览器登录/轮询，不能混用国内版会话。',
    'codebuddy-cn':'国内版独立认证，保留uid、enterprise_id和domain；与国际版和WorkBuddy分开。',
    workbuddy:'WorkBuddy独立产品认证，保留uid、enterprise_id和domain；不能直接使用CodeBuddy会话。',
    zcode:'导入个人版 ZCode Start Plan 的 zcode_jwt_token 和 app_version。只保存额度 JWT，失效后需重新导入。',
    trae:'导入国际IDE完整认证及路由；AT可查额度，续期受DeviceProof/原设备密钥绑定，失效后需在原设备重新认证。',
    'trae-solo':'选择国际SOLO会话，保留client_id/路由；与IDE或国内版分开。访问令牌失效后需在原设备重新认证。',
    'trae-cn':'选择国内IDE会话及国内路由；不要用国际版令牌，访问令牌失效后需在原设备重新认证。',
    'trae-solo-cn':'选择国内SOLO独立会话；不能用国内IDE或国际版额度替代，访问令牌失效后需在原设备重新认证。',
    'kimi-code':'使用中国区 Kimi Code 控制台的 API Key 查询订阅额度。',
    'kimi-api':'使用中国区 Kimi 开放平台的 API Key 查询现金与代金券余额。',
    'glm-coding-plan':'使用 GLM Coding Plan 对应地区的套餐 API Key 查询实时额度。',
    'openai-usage':'使用组织 Admin API Key 查询 UTC 本月费用和 Completions 用量。下发后，电脑和设备各自保留一份 Key，可独立查询。',
  };
  return hint[p] ?? '导入正确认证后先验证真实查询，再保存账号。';
}
export const platformHosts: Partial<Record<Provider,string[]>> = {
  copilot:['api.github.com'], kiro:[],
  grok:['cli-chat-proxy.grok.com','auth.x.ai'], codebuddy:['www.codebuddy.ai'], 'codebuddy-cn':['www.codebuddy.cn'], workbuddy:['copilot.tencent.com'],
  zcode:['zcode.z.ai'], trae:['grow-normal.trae.ai','growsg-normal.trae.ai','grow-normal.traeapi.us'], 'trae-solo':['grow-normal.trae.ai','growsg-normal.trae.ai','grow-normal.traeapi.us'],
  'trae-cn':['api.trae.cn','api.trae.com.cn'], 'trae-solo-cn':['api.trae.cn','api.trae.com.cn'],
  'kimi-code':['api.kimi.com'], 'kimi-api':['api.moonshot.cn'],
  'openai-usage':['api.openai.com'],
};
const kiroLegacy: Record<string, string> = {
  'us-east-1':'q.us-east-1.amazonaws.com', 'eu-central-1':'q.eu-central-1.amazonaws.com',
  'us-gov-east-1':'q-fips.us-gov-east-1.amazonaws.com', 'us-gov-west-1':'q-fips.us-gov-west-1.amazonaws.com',
  'us-iso-east-1':'q.us-iso-east-1.c2s.ic.gov', 'us-isob-east-1':'q.us-isob-east-1.sc2s.sgov.gov',
  'us-isof-south-1':'q.us-isof-south-1.csp.hci.ic.gov', 'us-isof-east-1':'q.us-isof-east-1.csp.hci.ic.gov',
};
const kiroRegions = new Set([
  'us-east-1','us-east-2','us-west-1','us-west-2','eu-central-1','eu-west-1','eu-west-2','eu-west-3',
  'eu-north-1','ap-southeast-1','ap-southeast-2','ap-northeast-1','ap-northeast-2','ap-south-1','ca-central-1','sa-east-1',
]);
const traeRoutes: Record<string, string> = {
  CN:'api.trae.cn', 'CN-ICUBE':'api.trae.com.cn', NORMAL:'grow-normal.trae.ai',
  SG:'growsg-normal.trae.ai', US:'growsg-normal.trae.ai', USTTP:'grow-normal.traeapi.us',
};
export function credentialHosts(provider: Provider, c: Record<string,unknown>, hosts: string[]): string[] {
  if (provider.startsWith('trae')) {
    const region = String(c.routing_region ?? c.login_region ?? c.store_region ?? '').toUpperCase().replace('CN_ICUBE','CN-ICUBE');
    const host = traeRoutes[region];
    return host && platformHosts[provider]?.includes(host) ? [host] : [];
  }
  if (provider !== 'kiro') return hosts;
  const arn = String(c.profile_arn ?? '').split(':');
  const arnRegion = arn[0] === 'arn' ? arn[3] : undefined;
  const region = String(c.runtime_region ?? arnRegion ?? '');
  if (arnRegion && arnRegion !== region) return [];
  const result: string[] = [];
  if (kiroRegions.has(region)) result.push(`management.${region}.kiro.dev`);
  if (Object.hasOwn(kiroLegacy, region)) result.push(kiroLegacy[region]);
  if (!region && hosts.length === 1 && Object.values(kiroLegacy).includes(hosts[0])) result.push(hosts[0]);
  if (!result.length) return [];
  if (String(c.auth_method).toLowerCase() === 'social') result.push('prod.us-east-1.auth.desktop.kiro.dev');
  else if (String(c.auth_method).toLowerCase() === 'idc') {
    const idc = String(c.idc_region ?? c.auth_region ?? c.region ?? '');
    if (kiroRegions.has(idc)) result.push(`oidc.${idc}.amazonaws.com`);
  }
  return result;
}
