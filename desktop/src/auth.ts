import type { Provider } from "./model.ts";
import { loginKind } from "./platforms.ts";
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
  "login_host", "login_region", "store_region", "ai_region", "token_endpoint", "issuer", "ide_version", "device_id", "device_info", "product",
]);
const fieldName = (key: string) =>
  key
    .replace(/([A-Z]+)([A-Z][a-z])/g, "$1_$2")
    .replace(/([a-z])([A-Z])/g, "$1_$2")
    .toLowerCase()
    .replace(/[- ]/g, "_");
/** Read common exports without combining credentials belonging to different accounts. */
export function credentialCandidates(
  value: unknown,
  provider?: Provider,
): Record<string, unknown>[] {
  if (typeof value === 'string' && /^[\s]*[\[{]/.test(value)) {
    try { return credentialCandidates(JSON.parse(value), provider); } catch { return []; }
  }
  if (Array.isArray(value)) return value.flatMap(v => credentialCandidates(v, provider));
  if (!value || typeof value !== "object") return [];
  const object = value as Record<string, unknown>;
  const normalized: Record<string, unknown> = {};
  for (const [key, val] of Object.entries(object)) {
    const name = provider?.startsWith('trae') && key === 'Token' ? 'access_token' : fieldName(key);
    if (fields.has(name) && val !== "" && val !== null && val !== undefined)
      normalized[name] = val;
  }
  if (provider === 'copilot' && normalized.github_access_token) normalized.access_token = normalized.github_access_token;
  if (
    normalized.api_key ||
    normalized.access_token ||
    normalized.refresh_token || normalized.zcode_jwt_token
  ) {
    if (
      typeof normalized.expires_at === "string" &&
      /^\d+$/.test(normalized.expires_at)
    )
      normalized.expires_at = Number(normalized.expires_at);
    return [normalized];
  }
  const nested = Object.values(object).flatMap(v => credentialCandidates(v, provider)).map(child => ({ ...normalized, ...child }));
  return nested.length === 1 ? [{ ...normalized, ...nested[0] }] : nested;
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
  if (provider === 'zcode' && (!nonempty('access_token') || !nonempty('zcode_jwt_token') || !['zai','bigmodel'].includes(String(c.provider))))
    return {ok:false,message:'ZCode需要provider=zai/bigmodel、access_token和zcode_jwt_token双令牌'};
  if (provider === 'kiro' && (!nonempty('profile_arn') || !(nonempty('region') || nonempty('runtime_region')) || !nonempty('auth_method')))
    return {ok:false,message:'Kiro需要profile_arn、region和auth_method以区分社会登录与IdC'};
  if (['trae','trae-solo','trae-cn','trae-solo-cn'].includes(provider) && (!nonempty('access_token') || !nonempty('client_id')))
    return {ok:false,message:'Trae需要access_token和对应产品client_id，并保留区域/路由；设备绑定续期待适配'};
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
  if (new TextEncoder().encode(JSON.stringify(c)).length > 4096)
    return { ok: false, message: "认证资料超过 4 KiB，请移除无关字段" };
  return {
    ok: true,
    message:
      "识别成功 · " +
      Object.keys(c).join("、") +
      (['zcode','copilot','trae','trae-solo','trae-cn','trae-solo-cn'].includes(provider) ? " · 仅当前令牌查询，长期续期未确认" : c.refresh_token ? " · 可尝试续期" : " · 无自动续期凭据") +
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
