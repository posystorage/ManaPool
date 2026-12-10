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
    copilot:'导入GitHub根访问令牌（github_access_token/access_token），不要使用派生Copilot短效token。当前仅提供导入。',
    kiro:'导入认证并保留auth_method、runtime_region和profile_arn。Builder ID/企业续期还需原idc_region、client_id/client_secret及注册有效期；社会登录与IdC不可混用。',
    grok:'Grok CLI订阅认证使用Device Code；普通xAI API Key不代表CLI额度。导入时保留AT/RT、client_id与client_version。',
    codebuddy:'国际版独立认证，保留uid、enterprise_id和domain；专用浏览器登录/轮询，不能混用国内版会话。',
    'codebuddy-cn':'国内版独立认证，保留uid、enterprise_id和domain；与国际版和WorkBuddy分开。',
    workbuddy:'WorkBuddy独立产品认证，保留uid、enterprise_id和domain；不能直接使用CodeBuddy会话。',
    zcode:'导入 ZCode Start Plan 的原账号认证，包括 provider、app_version、access_token 和 zcode_jwt_token。JWT 失效后重新导入。',
    trae:'导入国际IDE完整认证及路由；AT可查额度，续期受DeviceProof/原设备密钥绑定，本轮不承诺自动续期。',
    'trae-solo':'选择国际SOLO会话，保留client_id/路由；与IDE或国内版分开。设备绑定续期尚未适配。',
    'trae-cn':'选择国内IDE会话及国内路由；不要用国际版令牌，设备绑定续期尚未适配。',
    'trae-solo-cn':'选择国内SOLO独立会话；不能用国内IDE或国际版额度替代，设备绑定续期尚未适配。',
    'kimi-code':'使用中国区 Kimi Code 控制台的 API Key 查询订阅额度。',
    'kimi-api':'使用中国区 Kimi 开放平台的 API Key 查询现金与代金券余额。',
    'glm-coding-plan':'使用 GLM Coding Plan 对应地区的套餐 API Key 查询实时额度。',
    'openai-usage':'使用 OpenAI 组织管理员 Admin API Key；显示 UTC 本月费用和 Completions 用量，不是账户余额或 Codex 订阅额度。仅桌面使用。',
  };
  return hint[p] ?? '导入正确认证后先验证真实查询，再保存账号。';
}
export const platformHosts: Partial<Record<Provider,string[]>> = {
  copilot:['api.github.com'], kiro:['q.us-east-1.amazonaws.com','q.eu-central-1.amazonaws.com','q-fips.us-gov-east-1.amazonaws.com','q-fips.us-gov-west-1.amazonaws.com','q.us-iso-east-1.c2s.ic.gov','q.us-isob-east-1.sc2s.sgov.gov','q.us-isof-south-1.csp.hci.ic.gov','q.us-isof-east-1.csp.hci.ic.gov','prod.us-east-1.auth.desktop.kiro.dev','oidc.us-east-1.amazonaws.com','oidc.eu-central-1.amazonaws.com'],
  grok:['cli-chat-proxy.grok.com','auth.x.ai'], codebuddy:['www.codebuddy.ai'], 'codebuddy-cn':['www.codebuddy.cn'], workbuddy:['copilot.tencent.com'],
  zcode:['zcode.z.ai'], trae:['grow-normal.trae.ai','growsg-normal.trae.ai','grow-normal.traeapi.us'], 'trae-solo':['grow-normal.trae.ai','growsg-normal.trae.ai','grow-normal.traeapi.us'],
  'trae-cn':['api.trae.cn','api.trae.com.cn'], 'trae-solo-cn':['api.trae.cn','api.trae.com.cn'],
  'kimi-code':['api.kimi.com'], 'kimi-api':['api.moonshot.cn'],
  'openai-usage':['api.openai.com'],
};
export function credentialHosts(provider: Provider, credentials: Record<string,unknown>, hosts: string[]): string[] {
  const region = String(credentials.idc_region ?? credentials.auth_region ?? credentials.region ?? '');
  if (provider === 'kiro' && credentials.auth_method === 'idc' && /^(?:us|eu|ap|sa|ca|me|af|il|mx)-(?:[a-z]+-)?[a-z]+-\d$/.test(region))
    return [...new Set([...hosts, `oidc.${region}.amazonaws.com`])];
  return hosts;
}
