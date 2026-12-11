import type { Provider } from "./model.ts";
import { credentialHosts, loginKind, platformNames } from "./platforms.ts";
export type CredentialInspection = {
  ok: boolean;
  message: string;
  credentials?: Record<string, unknown>;
  candidates?: Record<string, unknown>[];
};
const fields = new Set([
  "api_key",
  "access_token",
  "refresh_token",
  "expires_at",
  "client_id",
  "client_secret",
  "account_id",
  "project_id",
  "base_url",
  "data_source",
  "refresh_owner",
  "account_name",
  "name",
  "email",
  "remark",
  "github_access_token", "zcode_jwt_token", "provider", "auth_method", "region", "runtime_region", "idc_region", "client_version", "app_version", "auth_region", "profile_arn",
  "client_id_hash", "client_secret_expires_at", "client_registration_expires_at", "start_url", "uid", "enterprise_id", "tenant_id", "domain",
  "login_host", "login_region", "store_region", "ai_region", "token_endpoint", "issuer", "ide_version", "product", "routing_region", "registration_expires_at", "login_provider", "auth_provider", "platform",
  "upstream_provider", "client_language", "client_timezone", "os_category", "os_version", "device_mid",
  "github_expires_at", "zcode_jwt_expires_at", "utc_offset_minutes",
]);
const fieldName = (key: string) =>
  key
    .replace(/([A-Z]+)([A-Z][a-z])/g, "$1_$2")
    .replace(/([a-z])([A-Z])/g, "$1_$2")
    .toLowerCase()
    .replace(/[- ]/g, "_");
const aliases: Record<string, string> = {
  client_secret_expires_at: 'registration_expires_at',
  client_registration_expires_at: 'registration_expires_at',
  token_expire_at: 'expires_at',
  user_id: 'uid',
  jwt_token: 'zcode_jwt_token',
  auth_client_id: 'client_id',
  oidc_client_id: 'client_id',
  oidc_issuer: 'issuer',
  token_url: 'token_endpoint',
};
const wrappers = new Set(['credentials','auth_raw','kiro_auth_token_raw','auth_token','trae_auth_raw','client_registration','registration']);
const tokenFields = ['api_key', 'access_token', 'refresh_token', 'github_access_token', 'zcode_jwt_token'];
function mergeFields(parent: Record<string, unknown>, child: Record<string, unknown>) {
  for (const [key, value] of Object.entries(child)) {
    if (Object.hasOwn(parent, key) && parent[key] !== value) throw Error('AUTH_FIELD_CONFLICT');
    parent[key] = value;
  }
}
/** Only merge named same-account envelopes. Arbitrary children remain separate candidates. */
function collect(value: unknown, provider?: Provider, depth = 0): Record<string, unknown>[] {
  if (depth > 16) throw Error('AUTH_DEPTH');
  if (typeof value === 'string' && /^[\s]*[\[{]/.test(value)) {
    let parsed: unknown;
    try { parsed = JSON.parse(value); } catch { return []; }
    return collect(parsed, provider, depth + 1);
  }
  if (Array.isArray(value)) return value.flatMap(v => collect(v, provider, depth + 1));
  if (!value || typeof value !== 'object') return [];
  const normalized: Record<string, unknown> = {};
  const nested: Record<string, unknown>[] = [];
  const accounts: Record<string, unknown>[] = [];
  const envelopes: Record<string, unknown>[] = [];
  for (const [key, val] of Object.entries(value)) {
    if (val === '' || val === null || val === undefined) continue;
    const name = fieldName(key);
    if (name === 'accounts' && Array.isArray(val)) {
      accounts.push(...collect(val, provider, depth + 1));
      continue;
    }
    if (wrappers.has(name)) {
      const parts = collect(val, provider, depth + 1);
      if (!Array.isArray(val) && parts.length === 1) envelopes.push(parts[0]);
      else nested.push(...parts);
      continue;
    }
    const field = provider?.startsWith('trae') && name === 'token' ? 'access_token' : (aliases[name] ?? name);
    if (fields.has(field)) {
      let v: unknown = val;
      if (field.endsWith('expires_at')) {
        if (typeof v === 'string' && /^\d+$/.test(v)) v = Number(v);
        if (typeof v === 'string' && /^\d{4}-\d{2}-\d{2}T.*(?:Z|[+-]\d{2}:\d{2})$/.test(v)) v = Date.parse(v);
        if (typeof v === 'number' && v > 100_000_000_000) v = Math.floor(v / 1000);
      }
      mergeFields(normalized, { [field]: v });
    } else if (typeof val === 'object' || typeof val === 'string') nested.push(...collect(val, provider, depth + 1));
  }
  for (const child of envelopes) {
    const overlapping = tokenFields.some(k => normalized[k] && child[k] === normalized[k]);
    const parentHasToken = tokenFields.some(k => normalized[k]);
    const childHasToken = tokenFields.some(k => child[k]);
    const sameUser = ['account_id','uid'].some(k => normalized[k] && child[k] === normalized[k]);
    if (parentHasToken && childHasToken && !overlapping && !sameUser &&
        provider !== 'zcode' && provider !== 'copilot') throw Error('AUTH_FIELD_CONFLICT');
    mergeFields(normalized, child);
  }
  if (provider === 'copilot' && normalized.github_access_token) {
    if (normalized.access_token && normalized.access_token !== normalized.github_access_token) delete normalized.expires_at;
    normalized.access_token = normalized.github_access_token;
    delete normalized.github_access_token;
    if (normalized.github_expires_at) normalized.expires_at = normalized.github_expires_at;
  }
  if (provider === 'zcode' && normalized.zcode_jwt_token) {
    if (normalized.access_token && normalized.access_token !== normalized.zcode_jwt_token) delete normalized.expires_at;
    delete normalized.access_token;
    if (normalized.zcode_jwt_expires_at) normalized.expires_at = normalized.zcode_jwt_expires_at;
  }
  if (provider === 'copilot' || provider === 'zcode' || provider?.startsWith('trae')) {
    delete normalized.refresh_token;
    delete normalized.client_secret;
  }
  // A batch may declare the shared public OAuth application ID once. Keep
  // personal bindings and secrets on each account, including client overrides.
  if (typeof normalized.client_id === 'string' && !tokenFields.some(k => normalized[k])) {
    for (const child of accounts) child.client_id ??= normalized.client_id;
  }
  nested.push(...accounts);
  if (Object.keys(normalized).length) nested.unshift(normalized);
  return nested;
}
export function credentialCandidates(value: unknown, provider?: Provider): Record<string, unknown>[] {
  try { return collect(value, provider).filter(c => tokenFields.some(key => c[key])); }
  catch { return []; }
}
export function inspectCredentials(
  text: string,
  provider: Provider,
  bareKind: "access_token" | "refresh_token" = "access_token",
): CredentialInspection {
  const source = text.trim().replace(/^Bearer\s+/i, "");
  if (!source) return { ok: false, message: "请输入认证 JSON 后校验并导入" };
  let parsed: unknown;
  try {
    parsed = JSON.parse(source);
  } catch {
    const lines = source
      .split(/\r?\n/)
      .map((line) => line.trim())
      .filter(Boolean);
    try {
      parsed = lines.map((line) => JSON.parse(line));
    } catch {
      const pairs = [
        ...source.matchAll(
          /(?:^|[\n;,&])\s*([\w-]+)\s*[:=]\s*["']?([^\n;,&"']+)["']?/g,
        ),
      ];
      if (pairs.length)
        parsed = Object.fromEntries(
          pairs.map((match) => [match[1], match[2].trim()]),
        );
      else if (!/[\s{}\[\]"]/.test(source))
        parsed = {
          [loginKind(provider) === "key" ? "api_key" : bareKind]: source.replace(
            /^Bearer\s+/i,
            "",
          ),
        };
      else
        return {
          ok: false,
          message: "无法识别认证资料，请检查 JSON、JSONL 或字段名文本",
        };
    }
  }
  const candidates = credentialCandidates(parsed, provider);
  if (candidates.length > 1)
    return {
      ok: false,
      message: "检测到多个账号，请逐项选择，避免混用令牌",
      candidates,
    };
  const c = candidates[0];
  if (!c)
    return {
      ok: false,
      message: "未找到 api_key、access_token 或 refresh_token",
    };
  const nonempty = (key: string) =>
    typeof c[key] === "string" && !!(c[key] as string).trim();
  for (const key of ['provider','platform']) {
    const sourceProvider = String(c[key] ?? '').replaceAll('_','-');
    if (Object.hasOwn(platformNames, sourceProvider) && sourceProvider !== provider)
      return {ok:false,message:'认证所属平台不匹配，请检查登录产品和地区'};
  }
  if (provider === 'grok' && ((c.token_endpoint && c.token_endpoint !== 'https://auth.x.ai/oauth2/token') ||
      (c.issuer && c.issuer !== 'https://auth.x.ai')))
    return {ok:false,message:'Grok CLI 认证服务地址不匹配，请重新授权'};
  if (provider === 'zcode' && !nonempty('zcode_jwt_token'))
    return {ok:false,message:'ZCode 个人版需要 zcode_jwt_token 额度凭据'};
  if (provider === 'kiro') {
    const method = String(c.auth_method ?? '').toLowerCase();
    c.auth_method = ['identitycenter','identity_center','builderid','enterprise'].includes(method) ? 'idc' : method;
    if (!['social','idc'].includes(String(c.auth_method)) || !nonempty('profile_arn'))
      return {ok:false,message:'Kiro 需要 profile_arn 和 auth_method（Social 或 IdC）'};
    if (c.auth_method === 'social' && (c.client_secret || c.idc_region || c.client_id_hash))
      return {ok:false,message:'Kiro 社会登录与 IdC 注册凭据不能混用'};
    if (!credentialHosts(provider,c,[]).length)
      return {ok:false,message:'Kiro 查询区域无效，请核对 runtime_region 与 profile_arn'};
    if (c.auth_method === 'idc' && c.refresh_token && (!nonempty('client_id') || !nonempty('client_secret') ||
        !credentialHosts(provider,c,[]).some(host => host.startsWith('oidc.'))))
      return {ok:false,message:'IdC 续期需要原始注册区域 idc_region、client_id 和 client_secret'};
    if ('registration_expires_at' in c && (typeof c.registration_expires_at !== 'number' || !Number.isSafeInteger(c.registration_expires_at) || c.registration_expires_at < 0))
      return {ok:false,message:'请检查 Kiro 客户端注册有效期 registration_expires_at'};
  }
  if (provider.startsWith('trae')) {
    const solo = provider.includes('solo');
    if (!nonempty('access_token') || !nonempty('client_id') || !credentialHosts(provider,c,[]).length)
      return {ok:false,message:'Trae 需要访问令牌、对应产品的 client_id 及有效路由 routing_region、login_region 或 store_region'};
    if ((c.product && c.product !== (solo ? 'solo' : 'trae')) || c.client_id === (solo ? 'ono9krqynydwx5' : 'en1oxy7wnw8j9n'))
      return {ok:false,message:'Trae 登录产品和客户端不匹配，请核对 IDE 或 SOLO'};
  }
  if (['codebuddy', 'codebuddy-cn', 'workbuddy'].includes(provider)) {
    if (!nonempty('access_token')) return {ok:false,message:'Buddy 系列续期也需要当前的访问令牌'};
    c.utc_offset_minutes ??= -new Date().getTimezoneOffset();
  }
  if (loginKind(provider) === "key") {
    if (c.access_token || c.refresh_token)
      return {
        ok: false,
        message: "此账号类型使用 API key，请填写相应产品的密钥",
      };
    if (!nonempty("api_key"))
      return { ok: false, message: "此账号类型需要非空 api_key 字段" };
  } else if (c.api_key)
    return {
      ok: false,
      message: "订阅额度需要 OAuth 令牌；API key 请选择中转数据源",
    };
  else if (
    !nonempty("access_token") &&
    !nonempty("refresh_token") &&
    !(provider === "zcode" && nonempty("zcode_jwt_token")) &&
    !nonempty("api_key")
  )
    return { ok: false, message: "需要非空访问凭据" };
  for (const key of ["refresh_token", "client_id", "client_secret"])
    if (key in c && !nonempty(key))
      return { ok: false, message: key + " 应为非空字符串" };
  if (
    "expires_at" in c &&
    (typeof c.expires_at !== "number" ||
      !Number.isFinite(c.expires_at) ||
      c.expires_at < 0)
  )
    return { ok: false, message: "expires_at 应为 Unix 时间数字" };
  if (loginKind(provider) === 'provider' || loginKind(provider) === 'import') {
    if (provider !== 'kiro' || !c.refresh_token) delete c.client_secret;
    if (provider !== 'zcode') delete c.zcode_jwt_token;
    if (provider !== 'copilot') delete c.github_access_token;
  }
  if (new TextEncoder().encode(JSON.stringify(c)).length > 4096)
    return { ok: false, message: "认证资料超过 4 KiB，请移除无关字段" };
  return {
    ok: true,
    message:
      "识别成功 · " +
      Object.keys(c).join("、") +
      (['zcode','copilot','trae','trae-solo','trae-cn','trae-solo-cn'].includes(provider) ? " · 仅在令牌有效期内查询，失效后需重新导入" : c.refresh_token ? " · 可尝试续期" : " · 无自动续期凭据") +
      "（尚未导入）",
    credentials: c,
  };
}
export function authOwnershipError(error: unknown): string | undefined {
  const code = String(error);
  if (code.includes('AUTH_REFRESH_OWNED_BY_DEVICE')) return '这份续期凭据由设备持有。请在账号设置先取回续期凭据，或通过浏览器独立授权。';
  if (code.includes('AUTH_OWNERSHIP_UNVERIFIABLE')) return '已保存的凭据损坏，无法核验续期归属。请通过浏览器独立授权。';
  if (code.includes('IMPORT_REFRESH_ALREADY_OWNED')) return '这份刷新认证已属于现有账号，请使用该账号或重新授权；不能重复添加独立续期账号';
  if (code.includes('IMPORT_REFRESH_PENDING_RECOVERY')) return '这份认证已有未保存草稿，请关闭向导并使用“恢复未保存认证”继续';
  if (code.includes('IMPORT_REFRESH_BINDING_CHANGED')) return '此认证的账号、客户端或区域绑定已改变，请保留原绑定并从“恢复未保存认证”继续';
}
export function safeAuthError(error: unknown): string {
  const ownership = authOwnershipError(error);
  if (ownership) return ownership;
  const code = String(error);
  if (
    code.includes("AUTH_METHOD_MISMATCH") ||
    code.includes("CREDENTIAL_SCHEMA")
  )
    return "认证格式与当前平台不一致，请检查必需字段";
  if (code.includes("ACCOUNT_NOT_FOUND"))
    return "目标账号已删除，请重新选择账号";
  if (code.includes("VAULT") || code.includes("AUTH_BUSY"))
    return "系统凭据库保存失败或被锁定；输入已保留，请稍后重试";
  return "认证导入失败，输入已保留；请检查桌面应用和系统凭据库";
}
