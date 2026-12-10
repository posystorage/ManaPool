#include "query_evidence.h"
#include <string.h>
static bool allowed(const char *key) {
  const char *keys[] = {"balance_infos",
                        "plan_type",
                        "currency",
                        "total_balance",
                        "granted_balance", "topped_up_balance", "reset_after_seconds",
                        "is_available",
                        "rate_limit",
                        "code_review_rate_limit", "additional_rate_limits", "limit_name", "metered_feature",
                        "rate_limit_reset_credits", "available_count", "limit_window_seconds",
                        "primary_window",
                        "secondary_window",
                        "used_percent",
                        "reset_at",
                        "five_hour",
                        "seven_day",
                        "utilization",
                        "extra_usage", "is_enabled", "monthly_limit", "used_credits",
                        "resets_at",
                        "models",
                        "quotaInfo",
                        "displayName", "paidTier", "availableCredits", "creditType", "creditAmount",
                        "groups", "buckets", "bucketId", "currentTier", "allowedTiers", "usesGcpTos", "isDefault",
                        "error", "details", "reason",
                        "remainingFraction",
                        "resetTime",
                        "cloudaicompanionProject",
                        "id",
                        "access_token",
                        "refresh_token",
                        "expires_in",
                        NULL};
  for (int i = 0; keys[i]; i++)
    if (!strcmp(key, keys[i]))
      return true;
  return false;
}
typedef enum { EVIDENCE_NORMAL, EVIDENCE_PROJECT, EVIDENCE_TIER,
               EVIDENCE_ERROR, EVIDENCE_ERROR_DETAIL } evidence_context_t;
static bool safe_reason(const cJSON *value) {
  const char *reasons[] = {"VALIDATION_REQUIRED", "ACCOUNT_FORBIDDEN", "AUTH_REQUIRED",
                          "RATE_LIMIT", "PERMISSION_DENIED", "PROJECT_REQUIRED",
                          "QUOTA_EXCEEDED", "SERVICE_DISABLED", NULL};
  if (!cJSON_IsString(value)) return false;
  for (unsigned i = 0; reasons[i]; i++)
    if (!strcmp(value->valuestring, reasons[i])) return true;
  return false;
}
static cJSON *project_fixture(const cJSON *value) {
  if (cJSON_IsObject(value)) {
    cJSON *o=cJSON_CreateObject();
    const cJSON *id=cJSON_GetObjectItemCaseSensitive(value,"id");
    if (id) cJSON_AddItemToObject(o,"id",project_fixture(id));
    return o;
  }
  if (!cJSON_IsString(value)) return cJSON_CreateNull();
  const char *start=value->valuestring,*end=start+strlen(start);
  while(start<end&&(unsigned char)*start<=32)start++;
  while(end>start&&(unsigned char)end[-1]<=32)end--;
  if (start==end) return cJSON_CreateString("");
  if ((size_t)(end-start)==sizeof("aicode-consumers")-1 && !strncmp(start,"aicode-consumers",sizeof("aicode-consumers")-1))
    return cJSON_CreateString("aicode-consumers");
  return cJSON_CreateString("fixture-redacted");
}
static cJSON *evidence_body(const cJSON *v, bool model_map, evidence_context_t context) {
  if ((context==EVIDENCE_ERROR&&!cJSON_IsObject(v)) ||
      (context==EVIDENCE_ERROR_DETAIL&&!cJSON_IsObject(v)&&!cJSON_IsArray(v)))
    return cJSON_CreateObject();
  if (cJSON_IsArray(v)) {
    cJSON *a = cJSON_CreateArray();
    for (const cJSON *p = v->child; p; p = p->next)
      cJSON_AddItemToArray(a, evidence_body(p, false, context));
    return a;
  }
  if (cJSON_IsObject(v)) {
    cJSON *o = cJSON_CreateObject();
    for (const cJSON *p = v->child; p; p = p->next) {
      if (!p->string) continue;
      if ((!strcmp(p->string,"usesGcpTos") || !strcmp(p->string,"isDefault")) && !cJSON_IsBool(p)) continue;
      if (context == EVIDENCE_ERROR && strcmp(p->string,"details")) continue;
      if (context == EVIDENCE_ERROR_DETAIL && strcmp(p->string,"reason")) continue;
      if (!strcmp(p->string,"reason") && (context != EVIDENCE_ERROR_DETAIL || !safe_reason(p))) continue;
      if (!strcmp(p->string,"details") && context != EVIDENCE_ERROR) continue;
      bool quota_window=cJSON_IsObject(p)&&
        (cJSON_GetObjectItemCaseSensitive(p,"utilization")||cJSON_GetObjectItemCaseSensitive(p,"resets_at"));
      if (!model_map && !allowed(p->string) && !quota_window)
        continue;
      if (!strcmp(p->string, "access_token") ||
          !strcmp(p->string, "refresh_token")) {
        cJSON_AddStringToObject(o, p->string, "fixture-redacted");
      } else if (!strcmp(p->string,"id")) {
        cJSON_AddItemToObject(o,p->string,context == EVIDENCE_TIER && cJSON_IsString(p) ? evidence_body(p,false,EVIDENCE_NORMAL) : project_fixture(p));
      } else if (!strcmp(p->string,"cloudaicompanionProject") && !cJSON_IsObject(p)) {
        cJSON_AddItemToObject(o,p->string,project_fixture(p));
      } else {
        evidence_context_t next_context = EVIDENCE_NORMAL;
        if (!strcmp(p->string,"cloudaicompanionProject")) next_context = EVIDENCE_PROJECT;
        else if (!strcmp(p->string,"paidTier") || !strcmp(p->string,"currentTier") || !strcmp(p->string,"allowedTiers")) next_context = EVIDENCE_TIER;
        else if (!strcmp(p->string,"error")) next_context = EVIDENCE_ERROR;
        else if (!strcmp(p->string,"details")) next_context = EVIDENCE_ERROR_DETAIL;
        cJSON_AddItemToObject(
            o, p->string, evidence_body(p, !strcmp(p->string, "models"), next_context));
      }
    }
    return o;
  }
  if (cJSON_IsString(v) && strlen(v->valuestring) > 200)
    return cJSON_CreateString("fixture-truncated");
  return cJSON_Duplicate(v, true);
}
cJSON *query_evidence_body(const cJSON *v, bool model_map) {
  return evidence_body(v, model_map, EVIDENCE_NORMAL);
}
cJSON *query_evidence_credentials(const cJSON *v) {
  cJSON *o = cJSON_CreateObject();
  for (const cJSON *p = v ? v->child : NULL; p; p = p->next) {
    const char *key = p->string;
    if (!strcmp(key, "currency") || !strcmp(key, "window") ||
        !strcmp(key, "model_id") || !strcmp(key, "expires_at"))
      cJSON_AddItemToObject(o, key, cJSON_Duplicate(p, true));
    else if (!strcmp(key,"is_gcp_tos") && cJSON_IsBool(p))
      cJSON_AddItemToObject(o,key,cJSON_Duplicate(p,true));
    else if (!strcmp(key,"project_id"))
      cJSON_AddItemToObject(o,key,project_fixture(p));
    else if (!strcmp(key, "api_key") || !strcmp(key, "access_token") ||
             !strcmp(key, "refresh_token") || !strcmp(key, "client_id") ||
             !strcmp(key, "client_secret") ||
             !strcmp(key, "account_id"))
      cJSON_AddStringToObject(o, key, "fixture-redacted");
  }
  return o;
}
