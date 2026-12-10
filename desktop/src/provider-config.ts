import { safeCode } from './diagnostics.ts';

export function antigravityHosts(value: string | undefined): string | undefined {
  if (value === undefined) return value;
  const entries = value.split(",").map(x => x.trim()).filter(Boolean).sort();
  return entries.join(",") === "cloudcode-pa.googleapis.com,oauth2.googleapis.com"
    ? "daily-cloudcode-pa.googleapis.com,cloudcode-pa.googleapis.com,oauth2.googleapis.com" : value;
}
export function queryError(error: string, transportStage?: unknown): string {
  if ((error === 'HTTP_TRANSPORT' || error === 'HTTP_TIMEOUT') && typeof transportStage === 'string') {
    const stageMessages: Record<string, string> = {
      proxy_dns: '设备无法解析代理主机，请检查代理地址和设备网络。',
      proxy_tcp: '设备无法连接代理，请检查主机、端口和局域网可达性。',
      proxy_negotiation: '设备与代理协商失败，请检查代理协议。',
      proxy_auth: '设备在代理认证阶段遇到错误，请检查代理用户名和密码。',
      proxy_tunnel: '设备未能建立代理隧道，请检查代理对服务地址的访问权限。',
      tls_certificate: '设备未能验证服务端证书，请检查设备时间和目标服务的证书。',
    };
    if (Object.hasOwn(stageMessages, transportStage)) return stageMessages[transportStage];
  }
  const messages: Record<string,string> = {
    METRICS_TRUNCATED: "额度汇总优先保留；指标超过32项，部分模型明细已省略",
    AUTH_RELOGIN_REQUIRED: "当前会话需要重新登录，请使用原平台重新授权或导入完整认证",
    AUTH_METHOD_MISMATCH: "认证方式与原会话不一致，请勿混用社会登录和企业登录",
    AUTH_BINDING_REQUIRED: "缺少原客户端或设备绑定，请重新导入该产品的完整认证",
    CLIENT_METADATA_REQUIRED: "缺少客户端编号或版本信息，请导入原客户端完整认证",
    PROVIDER_MISMATCH: "认证所属平台或产品不一致，请检查国际版、国内版及产品选择",
    PROFILE_REQUIRED: "缺少原账号配置标识，请导入包含profile_arn的完整认证",
    REGION_MISMATCH: "认证区域与所选产品不一致，请保留原会话区域与路由",
    QUERY_RANGE_REQUIRED: "查询缺少必需的时间或额度范围，请更新平台查询脚本",
    HTTP_SELECT_OPTIONS: "字段筛选规则无效，请更新查询脚本",
    HTTP_SELECT_JSON: "响应JSON不完整或不符合筛选解析限制",
    HTTP_SELECT_OUTPUT_LIMIT: "筛选后的额度数据超过脚本输出上限",
    HTTP_SELECT_DOWNLOAD_LIMIT: "完整响应超过脚本下载上限",
    HTTP_SELECT_MEMORY: "字段筛选器内存不足",
    RUNTIME_FEATURE_REQUIRED: "当前运行时不支持字段筛选，请更新上位机或设备固件",
    SUBSCRIPTION_REQUIRED: "平台要求有效许可证或订阅；模型额度可用不代表窗口汇总有权限",
    HTTP_TRANSPORT: "网络传输失败，查看分步日志可进一步定位",
    HTTP_TIMEOUT: "请求超时，请检查网络或代理连接",
    HTTP_CONNECT: "建立连接失败，请检查网络、代理或TLS连接",
    HTTP_READ: "响应读取失败",
    HTTP_READ_TIMEOUT: "读取响应超时",
    HTTP_UNAUTHORIZED: "平台拒绝认证（401），请检查授权状态",
    HTTP_FORBIDDEN: "平台返回403，需检查账号权限或平台验证要求",
    HTTP_RATE_LIMITED: "平台返回429，请稍后重试",
    HTTP_SERVER_ERROR: "供应商服务异常（5xx）",
    HTTP_CLIENT_ERROR: "供应商拒绝请求参数（4xx）",
    HTTP_REDIRECT: "接口返回重定向，当前查询不自动跟随",
    CREDENTIAL_COMMIT_FAILED: "更新认证信息写入凭据库失败",
    HTTP_RESPONSE_LIMIT: "供应商响应超过60KB运行上限",
    HTTP_RESPONSE_BUFFER_LIMIT: "响应编码后超过运行时缓冲区",
    HTTP_POLICY: "请求未通过HTTPS域名白名单检查，请检查允许的域名",
    AUTH_REQUIRED: "认证已失效，请重新授权", ACCOUNT_FORBIDDEN: "账号没有访问权限（403）",
    VALIDATION_REQUIRED: "平台要求验证账号，请到供应商页面完成验证", RATE_LIMIT: "请求过于频繁，请稍后重试",
    RESPONSE_SCHEMA: "供应商响应格式变化，请更新查询脚本", HTTP_STATUS: "供应商返回异常状态，请稍后重试",
    PROJECT_PENDING: "项目仍在初始化，请稍后再次检查", QUOTA_MISSING: "响应没有可用额度",
    DESKTOP_REQUIRED: "请使用桌面应用", AUTH_OWNED_BY_DEVICE: "认证已移交设备，请在桌面重新授权后初始化",
    ANTIGRAVITY_FORBIDDEN: "平台拒绝项目初始化（403），请检查账号权限或到平台完成验证",
    ANTIGRAVITY_RATE_LIMITED: "项目检查过于频繁，请稍后重试",
    AUTH_REFRESH_RATE_LIMITED: "认证刷新过于频繁，请稍后重试",
    AUTH_REFRESH_DEVICE_REQUIRED: "此账号由设备负责刷新认证，请连接所属设备完成刷新后重试",
    BASE_URL_REQUIRED: "请填写余额查询服务的基础地址",
    NETWORK_UNAVAILABLE: "设备网络尚未连接（NETWORK_UNAVAILABLE）",
    DEVICE_PROXY_CONFIG_UNAVAILABLE: "无法读取设备代理配置，请在设置与诊断中检查设备代理。",
    TIME_NOT_SYNCED: "设备时间尚未同步，请检查网络并稍后重试（TIME_NOT_SYNCED）",
    CACHE_NOT_SAVED: "设备未能保存本次额度，卡片保留上次已保存的数值（CACHE_NOT_SAVED）",
    ACCOUNT_UNAVAILABLE: "设备账号不存在或不可用（ACCOUNT_UNAVAILABLE）",
    CONFIG_NOT_ACTIVE: "设备上的查询配置尚未启用",
    STORAGE_READ_FAILED: "设备记录暂时无法读取",
    STORAGE_UNAVAILABLE: "设备配置存储暂不可用",
    CONFIG_OR_AUTH_MISSING: "设备缺少查询配置或认证资料（CONFIG_OR_AUTH_MISSING）",
    RUNTIME_FAILED: "设备查询运行时未能生成结果（RUNTIME_FAILED）",
    AUTH_CHANGED: "查询期间设备认证发生变化，请重新验证（AUTH_CHANGED）",
  };
  if (Object.hasOwn(messages, error)) return messages[error];
  if (error === "AUTH_OWNED_BY_DEVICE_OR_TRANSFER_PENDING") return "认证已移交设备或正在移交，请在桌面重新授权后初始化";
  if (["AUTH_ACCOUNT_CHANGED", "AUTH_CREDENTIALS_CHANGED"].includes(error)) return "账号或认证已变更，请重新检查当前账号";
  if (error.startsWith("AUTH_REFRESH_") || ["AUTH_ACCESS_TOKEN", "AUTH_ACCESS_REJECTED", "AUTH_CLIENT_REQUIRED"].includes(error)) return "认证不可用，请重新授权当前账号";
  if (error === "ANTIGRAVITY_TIER_UNAVAILABLE") return "平台未返回可用套餐，无法初始化项目";
  const code = safeCode(error);
  if (code !== 'UNKNOWN_ERROR') return `操作未完成，查询返回错误（${code}）`;
  return "操作未完成，请检查当前账号认证、网络和查询配置";
}
