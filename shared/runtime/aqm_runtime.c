#include "aqm_runtime.h"
#include "aqm_json_select.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const uint64_t RUN_BUDGET_MS = 30000;
static const unsigned LUA_INSTRUCTION_BUDGET = 2000000;
static const unsigned LUA_NATIVE_WORK_BUDGET = 4 * AQM_LUA_MAX;

typedef struct {
  size_t used, peak;
  unsigned instructions, requests, native_work;
  uint64_t start;
  aqm_io_fn io;
  aqm_clock_fn clock;
  void *context;
  const cJSON *hosts;
  const char *error;
  char *response;
  cJSON *trace, *pending;
#ifdef ESP_PLATFORM
  bool lua_uses_psram;
#endif
} runtime;
static void *allocate(void *ud, void *p, size_t old, size_t size)
{
  runtime *r = ud;
  if (!p)
  {
    old = 0;
  }
  if (!size)
  {
    free(p);
    r->used -= old;
    return NULL;
  }
  if (size > AQM_LUA_MAX || r->used - old > AQM_LUA_MAX - size)
  {
    r->error = "LUA_MEMORY_LIMIT";
    return NULL;
  }
  void *q;
#ifdef ESP_PLATFORM
  if (r->lua_uses_psram)
  {
    q = heap_caps_realloc(p, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  else
#endif
  {
    q = realloc(p, size);
  }
  if (q)
  {
    r->used = r->used - old + size;
    if (r->used > r->peak)
    {
      r->peak = r->used;
    }
  }
  return q;
}
static runtime *state(lua_State *L) {
  return *(runtime **)lua_getextraspace(L);
}
static int fail(lua_State *L, const char *code) {
  state(L)->error = code;
  return luaL_error(L, "execution stopped");
}
static uint64_t run_elapsed_ms(const runtime *r)
{
  if (!r->clock)
  {
    return 0;
  }
  uint64_t now = r->clock(r->context);
  return now - r->start;
}

static void charge_native_work(lua_State *L, unsigned work)
{
  runtime *r = state(L);
  if (work > LUA_NATIVE_WORK_BUDGET - r->native_work)
  {
    fail(L, "LUA_INSTRUCTION_LIMIT");
  }
  r->native_work += work;
  uint64_t spent_ms = run_elapsed_ms(r);
  if (spent_ms >= RUN_BUDGET_MS)
  {
    fail(L, "RUN_TIMEOUT");
  }
}

/* The work in these native loops can grow without consuming Lua heap or
 * executing VM instructions. Keep the standard functions behind the checks. */
static int sandbox_string_rep(lua_State *L)
{
  int arguments = lua_gettop(L);
  size_t length, separator_length;
  const char *string = luaL_checklstring(L, 1, &length);
  lua_Integer copies = luaL_checkinteger(L, 2);
  const char *separator = luaL_optlstring(L, 3, "", &separator_length);
  (void)string;
  (void)separator;
  if (copies <= 0 || (length == 0 && separator_length == 0))
  {
    lua_pushliteral(L, "");
    return 1;
  }
  if (copies > AQM_LUA_MAX)
  {
    int result = fail(L, "LUA_MEMORY_LIMIT");
    return result;
  }
  if (length > AQM_LUA_MAX / (size_t)copies ||
      (copies > 1 && separator_length > AQM_LUA_MAX / (size_t)(copies - 1)))
  {
    int result = fail(L, "LUA_MEMORY_LIMIT");
    return result;
  }
  size_t output_length = (size_t)copies * length + (size_t)(copies - 1) * separator_length;
  if (output_length > AQM_LUA_MAX)
  {
    int result = fail(L, "LUA_MEMORY_LIMIT");
    return result;
  }
  charge_native_work(L, (unsigned)copies + (unsigned)output_length);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, arguments, 1);
  return 1;
}

static int sandbox_table_move(lua_State *L)
{
  int arguments = lua_gettop(L);
  lua_Integer first = luaL_checkinteger(L, 2);
  lua_Integer last = luaL_checkinteger(L, 3);
  if (last >= first)
  {
    uint64_t span = (uint64_t)last - (uint64_t)first;
    if (span >= AQM_LUA_MAX / sizeof(lua_Integer))
    {
      int result = fail(L, "LUA_INSTRUCTION_LIMIT");
      return result;
    }
    charge_native_work(L, (unsigned)span + 1);
  }
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, arguments, 1);
  return 1;
}

static int sandbox_sort_compare(lua_State *L)
{
  int less;
  bool default_compare = lua_isnil(L, lua_upvalueindex(1));
  if (default_compare)
  {
    unsigned work = 1;
    int left = lua_type(L, 1);
    int right = lua_type(L, 2);
    if (left == LUA_TSTRING && right == LUA_TSTRING)
    {
      size_t left_length = lua_rawlen(L, 1);
      size_t right_length = lua_rawlen(L, 2);
      work += (unsigned)(left_length < right_length ? left_length : right_length);
    }
    charge_native_work(L, work);
    less = lua_compare(L, 1, 2, LUA_OPLT);
    lua_pushboolean(L, less);
  }
  else
  {
    charge_native_work(L, 1);
    luaL_checktype(L, lua_upvalueindex(1), LUA_TFUNCTION);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, 2, 1);
  }
  return 1;
}

static int sandbox_table_sort(lua_State *L)
{
  lua_settop(L, 2);
  lua_pushcclosure(L, sandbox_sort_compare, 1);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, 2, 0);
  return 0;
}

static int sandbox_setmetatable(lua_State *L)
{
  int metatable_type = lua_type(L, 2);
  if (metatable_type == LUA_TTABLE)
  {
    /* Lua disables hooks while running a registered GC finalizer. */
    lua_pushliteral(L, "__gc");
    int finalizer_type = lua_rawget(L, 2);
    lua_pop(L, 1);
    if (finalizer_type != LUA_TNIL)
    {
      int result = fail(L, "LUA_FINALIZER_DISABLED");
      return result;
    }
  }
  int arguments = lua_gettop(L);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, arguments, 1);
  return 1;
}

static void wrap_field(lua_State *L, const char *field, lua_CFunction wrapper)
{
  lua_getfield(L, -1, field);
  lua_pushcclosure(L, wrapper, 1);
  lua_setfield(L, -2, field);
}
static int script_fail(lua_State *L)
{
  const char *code = luaL_checkstring(L, 1);
  const char *codes[] = {"AUTH_REQUIRED",
                         "AUTH_RELOGIN_REQUIRED",
                         "AUTH_METHOD_MISMATCH",
                         "AUTH_BINDING_REQUIRED",
                         "CLIENT_METADATA_REQUIRED",
                         "PROVIDER_MISMATCH",
                         "PROFILE_REQUIRED",
                         "REGION_MISMATCH",
                         "QUERY_RANGE_REQUIRED",
                         "AUTH_REFRESH_DEVICE_REQUIRED",
                         "AUTH_REFRESH_RATE_LIMITED",
                         "BASE_URL_REQUIRED",
                         "RUNTIME_FEATURE_REQUIRED",
                         "SUBSCRIPTION_REQUIRED",
                         "ACCOUNT_FORBIDDEN",
                         "VALIDATION_REQUIRED",
                         "RATE_LIMIT",
                         "HTTP_TRANSPORT",
                         "HTTP_TIMEOUT",
                         "HTTP_STATUS",
                         "RESPONSE_SCHEMA",
                         "QUOTA_MISSING",
                         "PROJECT_REQUIRED",
                         "MODEL_REQUIRED",
                         "WINDOW_INVALID",
                         "BALANCE_INVALID",
                         "CURRENCY_MISSING",
                         NULL};
  for (int i = 0; codes[i]; i++)
  {
    int compared = strcmp(code, codes[i]);
    if (compared == 0)
    {
      int failure = fail(L, codes[i]);
      return failure;
    }
  }
  int failure = fail(L, "SCRIPT_FAILED");
  return failure;
}
static void hook(lua_State *L, lua_Debug *ar) {
  (void)ar;
  runtime *r = state(L);
  r->instructions += 1000;
  if (r->instructions > LUA_INSTRUCTION_BUDGET)
    fail(L, "LUA_INSTRUCTION_LIMIT");
  uint64_t spent_ms = run_elapsed_ms(r);
  if (spent_ms >= RUN_BUDGET_MS)
    fail(L, "RUN_TIMEOUT");
}
static void push_json(lua_State *L, const cJSON *v, int depth) {
  if (!lua_checkstack(L, 4)) {
    fail(L, "LUA_STACK_LIMIT");
    return;
  }
  if (depth > 16) {
    lua_pushnil(L);
    return;
  }
  if (cJSON_IsString(v))
    lua_pushstring(L, v->valuestring);
  else if (cJSON_IsNumber(v))
    lua_pushnumber(L, v->valuedouble);
  else if (cJSON_IsBool(v))
    lua_pushboolean(L, cJSON_IsTrue(v));
  else if (cJSON_IsArray(v) || cJSON_IsObject(v)) {
    lua_newtable(L);
    unsigned i = 1;
    for (const cJSON *p = v->child; p; p = p->next) {
      push_json(L, p, depth + 1);
      if (cJSON_IsArray(v))
        lua_rawseti(L, -2, i++);
      else
        lua_setfield(L, -2, p->string);
    }
  } else
    lua_pushnil(L);
}
/* cJSON takes ownership only after a successful append. */
static bool add_owned(cJSON *parent, const char *key, cJSON *child)
{
  bool attached = cJSON_AddItemToObject(parent, key, child);
  if (!attached)
  {
    cJSON_Delete(child);
  }
  return attached;
}

static cJSON *to_json(lua_State *L, int index, int depth, unsigned *budget)
{
  bool stack_ready = lua_checkstack(L, 4);
  if (!stack_ready || depth > 12 || !*budget)
  {
    return NULL;
  }
  --*budget;
  index = lua_absindex(L, index);
  int type = lua_type(L, index);
  cJSON *value = NULL;
  switch (type)
  {
    case LUA_TNIL:
      value = cJSON_CreateNull();
      return value;
    case LUA_TBOOLEAN:
    {
      int flag = lua_toboolean(L, index);
      value = cJSON_CreateBool(flag);
      return value;
    }
    case LUA_TNUMBER:
    {
      double number = lua_tonumber(L, index);
      bool finite = isfinite(number);
      if (finite)
      {
        value = cJSON_CreateNumber(number);
      }
      return value;
    }
    case LUA_TSTRING:
    {
      size_t size;
      const char *text = lua_tolstring(L, index, &size);
      size_t length = strlen(text);
      if (size <= 8192 && size == length)
      {
        value = cJSON_CreateString(text);
      }
      return value;
    }
    case LUA_TTABLE:
      break;
    default:
      return NULL;
  }
  size_t length = lua_rawlen(L, index);
  if (length > *budget)
  {
    return NULL;
  }
  if (length)
  {
    value = cJSON_CreateArray();
  }
  else
  {
    value = cJSON_CreateObject();
  }
  if (!value)
  {
    return NULL;
  }
  /* Validate every array key before reading elements once, in index order. */
  lua_pushnil(L);
  int next = lua_next(L, index);
  size_t count = 0;
  while (next)
  {
    bool valid = false;
    if (length)
    {
      bool integer = lua_isinteger(L, -2);
      lua_Integer key = lua_tointeger(L, -2);
      valid = integer && key >= 1 && (size_t)key <= length;
      ++count;
    }
    else
    {
      int key_type = lua_type(L, -2);
      if (key_type == LUA_TSTRING)
      {
        const char *key = lua_tostring(L, -2);
        cJSON *child = to_json(L, -1, depth + 1, budget);
        valid = add_owned(value, key, child);
      }
    }
    lua_pop(L, 1);
    if (!valid)
    {
      lua_pop(L, 1);
      cJSON_Delete(value);
      return NULL;
    }
    next = lua_next(L, index);
  }
  if (count != length)
  {
    cJSON_Delete(value);
    return NULL;
  }
  for (size_t i = 1; i <= length; ++i)
  {
    lua_rawgeti(L, index, i);
    cJSON *child = to_json(L, -1, depth + 1, budget);
    lua_pop(L, 1);
    bool added = cJSON_AddItemToArray(value, child);
    if (!added)
    {
      cJSON_Delete(child);
      cJSON_Delete(value);
      return NULL;
    }
  }
  return value;
}
int aqm_url_allowed(const char *url, const cJSON *hosts) {
  if (!url || strlen(url) > 2048 || strncmp(url, "https://", 8) ||
      !cJSON_IsArray(hosts))
    return 0;
  const char *p = url + 8;
  size_t n = strcspn(p, "/?#");
  if (n == 0 || n > 253 || strchr(url, '#') || strchr(url, '\\'))
    return 0;
  for (size_t i = 0; i < strlen(url); i++)
    if ((unsigned char)url[i] <= 32 || (unsigned char)url[i] >= 127)
      return 0;
  for (size_t i = 0; i < n; i++)
    if (!(isalnum((unsigned char)p[i]) || p[i] == '.' || p[i] == '-'))
      return 0;
  const cJSON *h;
  cJSON_ArrayForEach(h, hosts) if (cJSON_IsString(h) &&
                                   strlen(h->valuestring) == n &&
                                   !strncmp(h->valuestring, p, n)) return 1;
  return 0;
}
static int headers_valid(const cJSON *h) {
  if (!cJSON_IsObject(h) || cJSON_GetArraySize(h) > 16)
    return 0;
  for (const cJSON *p = h->child; p; p = p->next) {
    if (!p->string[0] || strlen(p->string) > 64 || !cJSON_IsString(p) ||
        strlen(p->valuestring) > 4096 || strpbrk(p->valuestring, "\r\n"))
      return 0;
    char lower[65];
    size_t i;
    for (i = 0; p->string[i]; i++) {
      unsigned char c = p->string[i];
      if (!(isalnum(c) || c == '-'))
        return 0;
      lower[i] = tolower(c);
    }
    lower[i] = 0;
    if (!strcmp(lower, "host") || !strcmp(lower, "content-length") ||
        !strcmp(lower, "connection") || !strcmp(lower, "transfer-encoding"))
      return 0;
  }
  return 1;
}
static int optional_request_error(lua_State *L, const char *error)
{
  lua_pushnil(L);
  lua_pushstring(L, error);
  return 2;
}

static int request_with_policy(lua_State *L, bool optional)
{
  runtime *r = state(L);
  if (++r->requests > AQM_MAX_HTTP_REQUESTS)
    return fail(L, "HTTP_COUNT_LIMIT");
  uint64_t elapsed = run_elapsed_ms(r);
  if (elapsed >= RUN_BUDGET_MS)
    return fail(L, "RUN_TIMEOUT");
  const char *method = luaL_checkstring(L, 1), *url = luaL_checkstring(L, 2);
  if ((strcmp(method, "GET") && strcmp(method, "POST")) ||
      !aqm_url_allowed(url, r->hosts))
    return fail(L, "HTTP_POLICY");
  unsigned budget = 256;
  cJSON *headers =
      lua_isnoneornil(L, 3) ? cJSON_CreateObject() : to_json(L, 3, 0, &budget);
  if (!headers_valid(headers)) {
    cJSON_Delete(headers);
    return fail(L, "HTTP_HEADERS");
  }
  cJSON *q = cJSON_CreateObject();
  bool attached = add_owned(q, "headers", headers);
  cJSON *kind_field = cJSON_AddStringToObject(q, "kind", "http");
  cJSON *method_field = cJSON_AddStringToObject(q, "method", method);
  cJSON *url_field = cJSON_AddStringToObject(q, "url", url);
  if (!attached || !kind_field || !method_field || !url_field)
  {
    cJSON_Delete(q);
    int result = fail(L, "OUT_OF_MEMORY");
    return result;
  }
  if (!lua_isnoneornil(L, 4)) {
    budget = 1024;
    cJSON *body = to_json(L, 4, 0, &budget);
    if (!body) {
      cJSON_Delete(q);
      return fail(L, "HTTP_BODY");
    }
    bool body_added = add_owned(q, "body", body);
    if (!body_added)
    {
      cJSON_Delete(q);
      int result = fail(L, "OUT_OF_MEMORY");
      return result;
    }
  }
  if (!lua_isnoneornil(L, 5)) {
    budget = 256;
    cJSON *options = to_json(L, 5, 0, &budget);
    cJSON *selection = options ? cJSON_GetObjectItemCaseSensitive(options, "response") : NULL;
    char *settings = selection ? cJSON_PrintUnformatted(selection) : NULL;
    aqm_json_selector *selector = settings ? aqm_select_create(settings) : NULL;
    cJSON_free(settings);
    if (!selector || !cJSON_IsObject(options) || cJSON_GetArraySize(options) != 1) {
      aqm_select_destroy(selector); cJSON_Delete(options); cJSON_Delete(q);
      return fail(L, "HTTP_SELECT_OPTIONS");
    }
    aqm_select_destroy(selector);
    cJSON *response = cJSON_DetachItemFromObjectCaseSensitive(options, "response");
    bool added = add_owned(q, "response", response);
    cJSON_Delete(options);
    if (!added)
    {
      cJSON_Delete(q);
      int result = fail(L, "OUT_OF_MEMORY");
      return result;
    }
  }
  elapsed = run_elapsed_ms(r);
  const uint64_t optional_reserve_ms = 250;
  if (elapsed >= RUN_BUDGET_MS)
  {
    cJSON_Delete(q);
    int result = fail(L, "RUN_TIMEOUT");
    return result;
  }
  if (optional && elapsed >= RUN_BUDGET_MS - optional_reserve_ms)
  {
    cJSON_Delete(q);
    int result = optional_request_error(L, "HTTP_TIMEOUT");
    return result;
  }
  uint64_t remaining = RUN_BUDGET_MS - elapsed;
  if (optional)
  {
    remaining -= optional_reserve_ms;
  }
  cJSON *timeout = cJSON_AddNumberToObject(q, "timeout_ms", remaining < 10000 ? remaining : 10000);
  if (!timeout)
  {
    cJSON_Delete(q);
    int result = fail(L, "OUT_OF_MEMORY");
    return result;
  }
  char *bytes = cJSON_PrintUnformatted(q);
  cJSON_Delete(q);
  if (!bytes || strlen(bytes) > 16384) {
    cJSON_free(bytes);
    return fail(L, "HTTP_BODY_LIMIT");
  }
  uint64_t before = r->clock ? r->clock(r->context) : 0;
  memset(r->response, 0, AQM_HTTP_MAX + 1);
  int code =
      r->io ? r->io(r->context, bytes, r->response, AQM_HTTP_MAX + 1) : -1;
  memset(bytes, 0, strlen(bytes));
  cJSON_free(bytes);
  if (code) {
    const char *safe[] = {"HTTP_SELECT_OPTIONS", "HTTP_SELECT_JSON", "HTTP_SELECT_OUTPUT_LIMIT",
                         "HTTP_SELECT_DOWNLOAD_LIMIT", "HTTP_SELECT_MEMORY", "HTTP_TIMEOUT",
                         "HTTP_COUNT_LIMIT", "HTTP_TRANSPORT", "HTTP_RESPONSE_LIMIT", NULL};
    size_t response_length = strlen(r->response);
    cJSON *failure = aqm_json_parse(r->response, response_length);
    const cJSON *error = cJSON_GetObjectItemCaseSensitive(failure,"error");
    const char *mapped = NULL;
    bool has_error = cJSON_IsString(error);
    if (has_error)
    {
      for (int i = 0; safe[i]; i++)
      {
        int match = strcmp(error->valuestring, safe[i]);
        if (match == 0)
        {
          mapped = safe[i];
          break;
        }
      }
    }
    cJSON_Delete(failure);
    memset(r->response, 0, AQM_HTTP_MAX + 1);
    elapsed = run_elapsed_ms(r);
    if (optional && code == 1 && mapped && elapsed < RUN_BUDGET_MS)
    {
      int timeout = strcmp(mapped, "HTTP_TIMEOUT");
      int transport = strcmp(mapped, "HTTP_TRANSPORT");
      if (timeout == 0 || transport == 0)
      {
        int result = optional_request_error(L, mapped);
        return result;
      }
    }
    const char *reason = code == 2 ? "REPLAY_MISMATCH" : mapped ? mapped : "HTTP_TRANSPORT";
    if (optional && code == 1 && elapsed >= RUN_BUDGET_MS)
    {
      reason = "RUN_TIMEOUT";
    }
    int result = fail(L, reason);
    return result;
  }
  cJSON *v = aqm_json_parse(r->response, strlen(r->response));
  if (!cJSON_IsObject(v)) {
    cJSON_Delete(v);
    return fail(L, "HTTP_RESPONSE_JSON");
  }
  cJSON *status = cJSON_GetObjectItemCaseSensitive(v, "status"),
        *body = cJSON_GetObjectItemCaseSensitive(v, "body");
  if (!cJSON_IsNumber(status) || status->valueint < 100 ||
      status->valueint > 599 || !body) {
    cJSON_Delete(v);
    return fail(L, "HTTP_RESPONSE_SCHEMA");
  }
  cJSON *t = cJSON_CreateObject();
  uint64_t finished = r->clock ? r->clock(r->context) : before;
  cJSON *step = cJSON_AddNumberToObject(t, "step", r->requests);
  cJSON *http_status = cJSON_AddNumberToObject(t, "status", status->valueint);
  cJSON *elapsed_field = cJSON_AddNumberToObject(t, "elapsed_ms", finished - before);
  if (!step || !http_status || !elapsed_field)
  {
    cJSON_Delete(t);
    cJSON_Delete(v);
    int result = fail(L, "OUT_OF_MEMORY");
    return result;
  }
  cJSON_AddItemToArray(r->trace, t);
  r->pending = v;
  push_json(L, v, 0);
  cJSON_Delete(v);
  r->pending = NULL;
  memset(r->response, 0, AQM_HTTP_MAX + 1);
  elapsed = run_elapsed_ms(r);
  if (elapsed >= RUN_BUDGET_MS)
    return fail(L, "RUN_TIMEOUT");
  return 1;
}
static int request(lua_State *L)
{
  int result = request_with_policy(L, false);
  return result;
}
static int optional_request(lua_State *L)
{
  int result = request_with_policy(L, true);
  return result;
}
static int oauth_error(lua_State *L)
{
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_getfield(L, 1, "status");
  lua_Integer status = lua_tointeger(L, -1);
  const char *error = "HTTP_STATUS";
  if (status == 429)
  {
    error = "RATE_LIMIT";
  }
  else if (status == 400 || status == 401)
  {
    lua_getfield(L, 1, "body");
    bool has_body = lua_istable(L, -1);
    if (has_body)
    {
      lua_getfield(L, -1, "error");
      bool nested_error = lua_istable(L, -1);
      if (nested_error)
      {
        lua_getfield(L, -1, "code");
      }
      const char *code = lua_tostring(L, -1);
      const char *const invalid_grants[] = {"invalid_grant", "refresh_token_expired",
                                            "refresh_token_reused", "refresh_token_invalidated", NULL};
      if (code)
      {
        for (size_t i = 0; invalid_grants[i]; i++)
        {
          int match = strcmp(code, invalid_grants[i]);
          if (match == 0)
          {
            error = "AUTH_REQUIRED";
            break;
          }
        }
      }
    }
  }
  else if (status == 200)
  {
    error = "RESPONSE_SCHEMA";
  }
  lua_pushstring(L, error);
  return 1;
}
static int get(lua_State *L) {
  int n = lua_gettop(L);
  lua_pushliteral(L, "GET");
  lua_insert(L, 1);
  request(L);
  lua_replace(L, 1);
  lua_settop(L, 1);
  lua_getfield(L, 1, "status");
  int status = (int)lua_tointeger(L, -1);
  lua_pop(L, 1);
  if (status < 200 || status >= 300)
    return fail(L, status == 401   ? "AUTH_REQUIRED"
                   : status == 429 ? "RATE_LIMIT"
                                   : "HTTP_STATUS");
  lua_getfield(L, 1, "body");
  (void)n;
  return 1;
}
static int post(lua_State *L) {
  lua_pushliteral(L, "POST");
  lua_insert(L, 1);
  request(L);
  lua_replace(L, 1);
  lua_settop(L, 1);
  lua_getfield(L, 1, "status");
  int status = (int)lua_tointeger(L, -1);
  lua_pop(L, 1);
  if (status < 200 || status >= 300)
    return fail(L, status == 401   ? "AUTH_REQUIRED"
                   : status == 429 ? "RATE_LIMIT"
                                   : "HTTP_STATUS");
  lua_getfield(L, 1, "body");
  return 1;
}
static int save_credentials(lua_State *L) {
  runtime *r = state(L);
  uint64_t elapsed = run_elapsed_ms(r);
  if (elapsed >= RUN_BUDGET_MS)
  {
    int result = fail(L, "RUN_TIMEOUT");
    return result;
  }
  unsigned budget = 128;
  cJSON *v = to_json(L, 1, 0, &budget);
  if (!cJSON_IsObject(v)) {
    cJSON_Delete(v);
    return fail(L, "CREDENTIAL_SCHEMA");
  }
  cJSON *q = cJSON_CreateObject();
  cJSON *kind = cJSON_AddStringToObject(q, "kind", "credentials");
  bool attached = add_owned(q, "value", v);
  if (!kind || !attached)
  {
    cJSON_Delete(q);
    int result = fail(L, "OUT_OF_MEMORY");
    return result;
  }
  char *bytes = cJSON_PrintUnformatted(q);
  cJSON_Delete(q);
  if (!bytes || strlen(bytes) > 8192) {
    cJSON_free(bytes);
    return fail(L, "CREDENTIAL_LIMIT");
  }
  char answer[64] = {0};
  elapsed = run_elapsed_ms(r);
  if (elapsed >= RUN_BUDGET_MS)
  {
    size_t length = strlen(bytes);
    memset(bytes, 0, length);
    cJSON_free(bytes);
    int result = fail(L, "RUN_TIMEOUT");
    return result;
  }
  int code = r->io ? r->io(r->context, bytes, answer, sizeof(answer)) : -1;
  memset(bytes, 0, strlen(bytes));
  cJSON_free(bytes);
  if (code)
    return fail(L, "CREDENTIAL_COMMIT_FAILED");
  return 0;
}
static int metric_tag_valid(const char *s) {
  if (!s || !*s || strlen(s) > AQM_METRIC_TAG_MAX) return 0;
  for (; *s; s++)
    if (!( (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
           (*s >= '0' && *s <= '9') || strchr("._-/:", *s))) return 0;
  return 1;
}
static int metric_valid(const cJSON *v) {
  const cJSON *tag=cJSON_GetObjectItemCaseSensitive(v,"tag"),
    *label=cJSON_GetObjectItemCaseSensitive(v,"label"),
    *value=cJSON_GetObjectItemCaseSensitive(v,"value"),
    *unit=cJSON_GetObjectItemCaseSensitive(v,"unit");
  if (!cJSON_IsObject(v) || !cJSON_IsString(tag) || !metric_tag_valid(tag->valuestring) ||
      !cJSON_IsString(label) || strlen(label->valuestring)>96 ||
      !( !value || cJSON_IsNull(value) || (cJSON_IsNumber(value)&&isfinite(value->valuedouble)) ||
         (cJSON_IsString(value)&&strlen(value->valuestring)<=48)) ||
      !cJSON_IsString(unit) || strlen(unit->valuestring)>48) return 0;
  for(const cJSON *p=v->child;p;p=p->next) {
    const char *k=p->string;
    if(!strcmp(k,"tag")||!strcmp(k,"label")||!strcmp(k,"value")||!strcmp(k,"unit")) continue;
    if(!strcmp(k,"remaining_percent")) {
      if(!cJSON_IsNumber(p)||!isfinite(p->valuedouble)||p->valuedouble<0||p->valuedouble>100) return 0;
    } else if(!strcmp(k,"period_seconds")) {
      if(!cJSON_IsNumber(p)||!isfinite(p->valuedouble)||p->valuedouble<=0||floor(p->valuedouble)!=p->valuedouble) return 0;
    } else if(!strcmp(k,"reset_at")) {
      if(!((cJSON_IsString(p)&&strlen(p->valuestring)<=96)||(cJSON_IsNumber(p)&&isfinite(p->valuedouble)))) return 0;
    } else if(!strcmp(k,"pool")||!strcmp(k,"window")||!strcmp(k,"status")) {
      if(!cJSON_IsString(p)||strlen(p->valuestring)>96) return 0;
    } else return 0;
  }
  return 1;
}
int aqm_data_valid(const cJSON *v) {
  if (!cJSON_IsObject(v))
    return 0;
  const cJSON *metrics=cJSON_GetObjectItemCaseSensitive(v,"metrics");
  if(metrics) {
    if(!cJSON_IsArray(metrics)||cJSON_GetArraySize(metrics)>AQM_MAX_METRICS) return 0;
    for(const cJSON *m=metrics->child;m;m=m->next) {
      if(!metric_valid(m)) return 0;
      const char *tag=cJSON_GetObjectItemCaseSensitive(m,"tag")->valuestring;
      for(const cJSON *n=m->next;n;n=n->next) {
        const cJSON *t=cJSON_GetObjectItemCaseSensitive(n,"tag");
        if(cJSON_IsString(t)&&!strcmp(tag,t->valuestring)) return 0;
      }
    }
  }
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(v, "value"),
              *unit = cJSON_GetObjectItemCaseSensitive(v, "unit");
  const cJSON *percent =
      cJSON_GetObjectItemCaseSensitive(v, "remaining_percent");
  if ((!metrics || value || unit) && (!((cJSON_IsNumber(value) && isfinite(value->valuedouble)) ||
        (cJSON_IsString(value) && strlen(value->valuestring) <= 48)) ||
      !cJSON_IsString(unit) || strlen(unit->valuestring) > 48))
    return 0;
  if (percent && (!cJSON_IsNumber(percent) || !isfinite(percent->valuedouble) ||
                  (percent->valuedouble != -1 &&
                   (percent->valuedouble < 0 || percent->valuedouble > 100))))
    return 0;
  for (const cJSON *p = v->child; p; p = p->next) {
    const char *k = p->string;
    if(!strcmp(k,"subscription")) {
      const cJSON *plan=cJSON_GetObjectItemCaseSensitive(p,"plan");
      if(!cJSON_IsObject(p)||!cJSON_IsString(plan)||strlen(plan->valuestring)>96||p->child!=plan||plan->next) return 0;
      continue;
    }
    if (!strcmp(k,"metrics") || !strcmp(k, "value") || !strcmp(k, "unit") ||
        !strcmp(k, "remaining_percent"))
      continue;
    if (!strcmp(k, "status") || !strcmp(k, "updated")) {
      if (!cJSON_IsString(p) || strlen(p->valuestring) > 96)
        return 0;
    } else if (!strcmp(k, "reset_at")) {
      if (!((cJSON_IsString(p) && strlen(p->valuestring) <= 96) ||
            (cJSON_IsNumber(p) && isfinite(p->valuedouble))))
        return 0;
    } else
      return 0;
  }
  return 1;
}
typedef struct {
  const char *script;
  size_t script_length;
  const cJSON *credentials;
  int64_t now;
} setup;
static int execute(lua_State *L) {
  setup *s = lua_touserdata(L, 1);
  luaL_requiref(L, "_G", luaopen_base, 1);
  wrap_field(L, "setmetatable", sandbox_setmetatable);
  lua_pop(L, 1);
  luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
  wrap_field(L, "move", sandbox_table_move);
  wrap_field(L, "sort", sandbox_table_sort);
  lua_pop(L, 1);
  luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
  wrap_field(L, "rep", sandbox_string_rep);
  lua_pop(L, 1);
  luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
  lua_pop(L, 1);
  luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
  lua_pop(L, 1);
  const char *blocked[] = {"dofile",         "loadfile", "load",
                           "collectgarbage", "print",    "warn",
                           "pcall",          "xpcall",   NULL};
  for (int i = 0; blocked[i]; i++) {
    lua_pushnil(L);
    lua_setglobal(L, blocked[i]);
  }
  lua_getglobal(L, "string");
  const char *patterns[] = {"find", "match", "gmatch", "gsub", "dump", NULL};
  for (int i = 0; patterns[i]; i++) {
    lua_pushnil(L);
    lua_setfield(L, -2, patterns[i]);
  }
  lua_pop(L, 1);
  int loaded = luaL_loadbufferx(L, s->script, s->script_length, "query", "t");
  if (loaded != LUA_OK)
    return fail(L, "SCRIPT_SYNTAX");
  /* Queries are replayable; platform entropy is not exposed to scripts. */
  lua_getglobal(L,"math");lua_pushnil(L);lua_setfield(L,-2,"random");lua_pushnil(L);lua_setfield(L,-2,"randomseed");lua_pop(L,1);
  if (!lua_isfunction(L,-1))
    return fail(L, "SCRIPT_SYNTAX");
  lua_call(L, 0, 1);
  if (!lua_isfunction(L, -1))
    return fail(L, "SCRIPT_ENTRY");
  lua_newtable(L);
  lua_pushcfunction(L, script_fail);
  lua_setfield(L, -2, "fail");
  push_json(L, s->credentials, 0);
  lua_setfield(L, -2, "credentials");
  lua_pushinteger(L, s->now);
  lua_setfield(L, -2, "now");
  lua_newtable(L);
  lua_pushboolean(L, 1);
  lua_setfield(L, -2, "json_select");
  lua_setfield(L, -2, "features");
  lua_pushcfunction(L, request);
  lua_setfield(L, -2, "request");
  lua_pushcfunction(L, optional_request);
  lua_setfield(L, -2, "optional_request");
  lua_pushcfunction(L, oauth_error);
  lua_setfield(L, -2, "oauth_error");
  lua_pushcfunction(L, get);
  lua_setfield(L, -2, "get");
  lua_pushcfunction(L, post);
  lua_setfield(L, -2, "post");
  lua_pushcfunction(L, save_credentials);
  lua_setfield(L, -2, "commit_credentials");
  lua_call(L, 1, 1);
  return 1;
}
int aqm_run(const char *script, const char *credentials, const char *hosts,
            int64_t now, aqm_io_fn io, aqm_clock_fn clock, void *context,
            char *out, size_t cap) {
  if (!out || cap < 128)
    return -1;
  runtime r = {.io = io, .clock = clock, .context = context};
#ifdef ESP_PLATFORM
  /* Lua makes many small allocations. Keep them out of the internal heap
   * used by Wi-Fi while a PSRAM heap is registered. */
  size_t psram_size = heap_caps_get_total_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  r.lua_uses_psram = psram_size > 0;
#endif
  r.start = clock ? clock(context) : 0;
  r.trace = cJSON_CreateArray();
  cJSON *cred = NULL, *h = NULL, *data = NULL;
  size_t script_length = 0;
  if (script && credentials && hosts)
  {
    script_length = strlen(script);
    if (script_length <= AQM_SCRIPT_MAX)
    {
      size_t credentials_length = strlen(credentials);
      size_t hosts_length = strlen(hosts);
      cred = aqm_json_parse(credentials, credentials_length);
      h = aqm_json_parse(hosts, hosts_length);
    }
  }
  r.hosts = h;
  lua_State *L = NULL;
  bool valid_credentials = cJSON_IsObject(cred);
  bool valid_hosts = cJSON_IsArray(h);
  if (!valid_credentials || !valid_hosts)
  {
    r.error = "INPUT_SCHEMA";
  }
  else
  {
    r.response = calloc(1, AQM_HTTP_MAX + 1);
  }
  if (!r.error && (!r.response || !r.trace))
  {
    r.error = "OUT_OF_MEMORY";
  }
  if (!r.error) {
    L = lua_newstate(allocate, &r);
    if (!L)
      r.error = "OUT_OF_MEMORY";
    else {
      *(runtime **)lua_getextraspace(L) = &r;
      lua_sethook(L, hook, LUA_MASKCOUNT, 1000);
      setup s = {script, script_length, cred, now};
      lua_pushcfunction(L, execute);
      lua_pushlightuserdata(L, &s);
      if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        if (!r.error)
          r.error = "SCRIPT_FAILED";
      } else {
        unsigned budget = 1024;
        data = to_json(L, -1, 0, &budget);
        if (!aqm_data_valid(data))
          r.error = "OUTPUT_SCHEMA";
      }
    }
  }
  if (L)
  {
    lua_close(L);
  }
  cJSON_Delete(cred);
  cJSON_Delete(h);
  cJSON_Delete(r.pending);
  if (r.response)
  {
    memset(r.response, 0, AQM_HTTP_MAX + 1);
    free(r.response);
  }
  uint64_t spent_ms = run_elapsed_ms(&r);
  if (!r.error && spent_ms >= RUN_BUDGET_MS)
  {
    r.error = "RUN_TIMEOUT";
  }
  cJSON *result = cJSON_CreateObject();
  cJSON *ok = cJSON_AddBoolToObject(result, "ok", r.error == NULL);
  cJSON *abi = cJSON_AddNumberToObject(result, "runtime_abi", AQM_RUNTIME_ABI);
  bool payload_added;
  if (r.error)
  {
    cJSON *error = cJSON_AddStringToObject(result, "error", r.error);
    payload_added = error != NULL;
    cJSON_Delete(data);
  }
  else
  {
    payload_added = add_owned(result, "data", data);
  }
  bool trace_added = add_owned(result, "trace", r.trace);
  cJSON *metrics = cJSON_AddObjectToObject(result, "metrics");
  cJSON *peak = cJSON_AddNumberToObject(metrics, "lua_peak_bytes", r.peak);
  cJSON *instructions = cJSON_AddNumberToObject(metrics, "instructions", r.instructions);
  cJSON *requests = cJSON_AddNumberToObject(metrics, "requests", r.requests);
  cJSON *elapsed = cJSON_AddNumberToObject(metrics, "elapsed_ms", spent_ms);
  bool complete = ok && abi && payload_added && trace_added && peak && instructions && requests && elapsed;
  char *bytes = NULL;
  if (complete)
  {
    bytes = cJSON_PrintUnformatted(result);
  }
  cJSON_Delete(result);
  int code = bytes && strlen(bytes) < cap ? 0 : -1;
  if (!code)
    strcpy(out, bytes);
  else
  {
    const char *reason = bytes ? "OUTPUT_LIMIT" : "OUT_OF_MEMORY";
    snprintf(out, cap, "{\"ok\":false,\"error\":\"%s\"}", reason);
  }
  cJSON_free(bytes);
  return code;
}
