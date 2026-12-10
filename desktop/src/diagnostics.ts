import { providers } from './model.ts';
import { appVersion } from './app-version.ts';
// Export a whitelist projection, never the account, script, credentials or response data.
const codes = new Set(('HTTP_TRANSPORT HTTP_TIMEOUT HTTP_CONNECT HTTP_READ HTTP_RESPONSE_LIMIT HTTP_RESPONSE_BUFFER_LIMIT HTTP_RESPONSE_JSON HTTP_RESPONSE_SCHEMA HTTP_POLICY HTTP_HEADERS HTTP_COUNT_LIMIT HTTP_BODY_LIMIT HTTP_CLIENT HTTP_METHOD HTTP_URL HTTP_STATUS AUTH_REQUIRED ACCOUNT_FORBIDDEN VALIDATION_REQUIRED RATE_LIMIT RESPONSE_SCHEMA QUOTA_MISSING SCRIPT_FAILED OUTPUT_SCHEMA OUTPUT_LIMIT INPUT_SCHEMA RUN_TIMEOUT LUA_MEMORY_LIMIT LUA_INSTRUCTION_LIMIT CREDENTIAL_COMMIT_FAILED CREDENTIALS_COMMIT_FAILED REPLAY_MISMATCH REPLAY_UNUSED_RESPONSES CORE_OUTPUT CORE_JSON QUERY_FAILED').split(' '));
export const safeCode = (v: unknown) => typeof v === 'string' && codes.has(v) ? v : 'UNKNOWN_ERROR';
for (const code of ['HTTP_READ_TIMEOUT','HTTP_UNAUTHORIZED','HTTP_FORBIDDEN','HTTP_RATE_LIMITED','HTTP_CLIENT_ERROR','HTTP_SERVER_ERROR','HTTP_REDIRECT','BRIDGE_REQUEST_JSON','BRIDGE_SERIALIZE','REPLAY_EXHAUSTED']) codes.add(code);
for (const code of ['HTTP_SELECT_OPTIONS','HTTP_SELECT_JSON','HTTP_SELECT_OUTPUT_LIMIT','HTTP_SELECT_DOWNLOAD_LIMIT','HTTP_SELECT_MEMORY','RUNTIME_FEATURE_REQUIRED','SUBSCRIPTION_REQUIRED']) codes.add(code);
for (const code of [
  'NETWORK_UNAVAILABLE', 'DEVICE_PROXY_CONFIG_UNAVAILABLE', 'TIME_NOT_SYNCED', 'ACCOUNT_UNAVAILABLE', 'CONFIG_OR_AUTH_MISSING', 'RUNTIME_FAILED', 'AUTH_CHANGED', 'CACHE_NOT_SAVED',
  'PROJECT_REQUIRED', 'MODEL_REQUIRED', 'WINDOW_INVALID', 'BALANCE_INVALID', 'CURRENCY_MISSING',
  'SCRIPT_SYNTAX', 'SCRIPT_ENTRY', 'OUT_OF_MEMORY', 'LUA_STACK_LIMIT', 'HTTP_BODY', 'CREDENTIAL_SCHEMA', 'CREDENTIAL_LIMIT',
]) codes.add(code);
const operations = new Set(['loadCodeAssist','fetchAvailableModels','retrieveUserQuotaSummary','onboardUser','oauth_token','user_balance','wham_usage','wham_reset_credits','oauth_usage','custom_request','credentials_commit']);
const hosts = new Set(['daily-cloudcode-pa.googleapis.com','cloudcode-pa.googleapis.com','oauth2.googleapis.com','api.deepseek.com','chatgpt.com','auth.openai.com','api.anthropic.com','platform.claude.com']);
function numbers(v: any, keys: string[]) {
  return Object.fromEntries(keys.filter(k => typeof v?.[k] === 'number' && Number.isFinite(v[k]) && v[k] >= 0).map(k => [k, v[k]]));
}
export function diagnosticReport(report: any, provider: string) {
  const steps = Array.isArray(report?.diagnostics) ? report.diagnostics : [];
  const status = report?.data?.status;
  const partial = typeof status === 'string' ? /^(?:SUMMARY_|MODELS_|RESET_CREDITS_)(.+)$/.exec(status) : null;
  return {
    schema: 'aqm.diagnostic/v1', app_version: appVersion,
    provider: (providers as readonly string[]).includes(provider) ? provider : 'unknown',
    exported_at: new Date().toISOString(),
    source: ['desktop_live','replay'].includes(report?.source) ? report.source : 'unknown',
    ok: report?.ok === true, error: report?.error ? safeCode(report.error) : null,
    partial_error: status === 'METRICS_TRUNCATED' ? status : partial ? safeCode(partial[1]) : null,
    ...numbers(report, ['queried_at','runtime_abi']),
    script_sha256: /^[a-f0-9]{64}$/.test(report?.script_sha256 ?? '') ? report.script_sha256 : undefined,
    metrics: numbers(report?.metrics, ['elapsed_ms','requests','instructions','lua_peak_bytes']),
    trace: (Array.isArray(report?.trace) ? report.trace : []).slice(0,8).map((v: any) => numbers(v,['step','status','elapsed_ms'])),
    diagnostics: steps.slice(0,8).map((v: any) => ({
      ...numbers(v,['step','status','elapsed_ms','response_bytes','filtered_bytes']),
      selection: v?.selection === true,
      operation: operations.has(v?.operation) ? v.operation : 'custom_request',
      host: hosts.has(v?.host) ? v.host : 'custom_host',
      method: ['GET','POST','NONE'].includes(v?.method) ? v.method : 'OTHER',
      error: v?.error ? safeCode(v.error) : null,
    })),
  };
}
