#include "management_json.h"
#include "aqm_frame.h"
#include "management_internal.h"
#include <math.h>
#include <string.h>

const char *management_json_string(const cJSON *object, const char *key)
{
  const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
  bool is_string = cJSON_IsString(value);
  return is_string ? value->valuestring : "";
}

static bool unique_keys(const cJSON *value)
{
  bool is_object = cJSON_IsObject(value);
  if (is_object)
  {
    for (const cJSON *first = value->child; first; first = first->next)
    {
      for (const cJSON *other = first->next; other; other = other->next)
      {
        int match = strcmp(first->string, other->string);
        if (match == 0)
        {
          return false;
        }
      }
    }
  }
  for (const cJSON *child = value->child; child; child = child->next)
  {
    bool unique = unique_keys(child);
    if (!unique)
    {
      return false;
    }
  }
  return true;
}

cJSON *management_json_parse(const char *bytes, size_t length, bool *allocation_failed)
{
  if (allocation_failed)
  {
    *allocation_failed = false;
  }
  if (length > AQM_MESSAGE_MAX)
  {
    return NULL;
  }
  const void *embedded_null = memchr(bytes, 0, length);
  const char *escaped_null = strstr(bytes, "\\u0000");
  if (embedded_null || escaped_null)
  {
    return NULL;
  }
  int depth = 0;
  bool quoted = false;
  bool escaped = false;
  for (size_t i = 0; i < length; i++)
  {
    char character = bytes[i];
    if (quoted)
    {
      if (escaped)
      {
        escaped = false;
      }
      else if (character == '\\')
      {
        escaped = true;
      }
      else if (character == '"')
      {
        quoted = false;
      }
      continue;
    }
    if (character == '"')
    {
      quoted = true;
    }
    else if (character == '{' || character == '[')
    {
      if (++depth > 16)
      {
        return NULL;
      }
    }
    else if (character == '}' || character == ']')
    {
      if (--depth < 0)
      {
        return NULL;
      }
    }
  }
  if (depth || quoted)
  {
    return NULL;
  }
  cJSON *value = NULL;
  if (allocation_failed)
  {
    value = management_parse_record_json(bytes, length + 1, allocation_failed);
  }
  else
  {
    value = cJSON_ParseWithLengthOpts(bytes, length + 1, NULL, true);
  }
  if (value)
  {
    bool unique = unique_keys(value);
    if (!unique)
    {
      cJSON_Delete(value);
      value = NULL;
    }
  }
  return value;
}

bool management_json_revision(const cJSON *value, uint32_t *revision)
{
  bool number = cJSON_IsNumber(value);
  if (!number || value->valuedouble < 1 || value->valuedouble > 2147483646.0)
  {
    return false;
  }
  double integral = floor(value->valuedouble);
  if (integral != value->valuedouble)
  {
    return false;
  }
  *revision = (uint32_t)value->valuedouble;
  return true;
}
