#include "aqm_runtime.h"
#include <string.h>
static int unique_json(const cJSON *v) {
  if (cJSON_IsObject(v))
    for (const cJSON *p = v->child; p; p = p->next)
      for (const cJSON *q = p->next; q; q = q->next)
        if (!strcmp(p->string, q->string))
          return 0;
  for (const cJSON *p = v->child; p; p = p->next)
    if (!unique_json(p))
      return 0;
  return 1;
}
cJSON *aqm_json_parse(const char *s, size_t n) {
  if (!s || n > AQM_HTTP_MAX || memchr(s, 0, n) || strstr(s, "\\u0000"))
    return NULL;
  int depth = 0;
  unsigned nodes = 0;
  int quoted = 0, escape = 0;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (quoted) {
      if (escape)
        escape = 0;
      else if (c == '\\')
        escape = 1;
      else if (c == '"')
        quoted = 0;
      continue;
    }
    if (c == '"') {
      quoted = 1;
      if (++nodes > 4096)
        return NULL;
    }
    if (c == '{' || c == '[') {
      if (++depth > 16)
        return NULL;
    } else if (c == '}' || c == ']') {
      if (--depth < 0)
        return NULL;
    }
  }
  if (depth || quoted)
    return NULL;
  cJSON *v = cJSON_ParseWithLengthOpts(s, n + 1, NULL, 1);
  if (v && !unique_json(v)) {
    cJSON_Delete(v);
    return NULL;
  }
  return v;
}
