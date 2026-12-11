#include "card_layout.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
typedef struct
{
  const char *tag;
  const char *const *preferred;
  const char *prefix;
  const char *suffix;
  uint32_t period_seconds;
} card_default_alias_t;

#include "../../../shared/render/device-card-aliases.inc"

static uint32_t metric_period(const card_metric_t *metric)
{
  if (metric->period_seconds)
  {
    return metric->period_seconds;
  }
  int five_hours = strcmp(metric->window, "5H");
  int five_hours_lowercase = strcmp(metric->window, "5h");
  if (five_hours == 0 || five_hours_lowercase == 0)
  {
    return 18000;
  }
  int week = strcmp(metric->window, "week");
  int weekly = strcmp(metric->window, "weekly");
  if (week == 0 || weekly == 0)
  {
    return 604800;
  }
  return 0;
}

static const card_metric_t *find_metric(const card_data_t *data, const char *tag)
{
  for (unsigned i = 0; i < data->metric_count; i++)
  {
    const card_metric_t *metric = &data->metrics[i];
    int comparison = strcmp(metric->tag, tag);
    if (comparison == 0)
    {
      return metric;
    }
  }
  return NULL;
}

static const card_metric_t *find_metric_group(const card_data_t *data,
                                              const card_default_alias_t *alias)
{
  const card_metric_t *first = NULL;
  size_t prefix_length = strlen(alias->prefix);
  size_t suffix_length = strlen(alias->suffix);
  for (unsigned i = 0; i < data->metric_count; i++)
  {
    const card_metric_t *metric = &data->metrics[i];
    size_t length = strlen(metric->tag);
    if (length <= prefix_length + suffix_length)
    {
      continue;
    }
    size_t suffix_start = length - suffix_length;
    int prefix_difference = strncmp(metric->tag, alias->prefix, prefix_length);
    int suffix_difference = strcmp(metric->tag + suffix_start, alias->suffix);
    const char *separator = memchr(metric->tag + prefix_length, '.', suffix_start - prefix_length);
    if (prefix_difference != 0 || suffix_difference != 0 || separator)
    {
      continue;
    }
    if (!first)
    {
      first = metric;
      continue;
    }
    int order = strcmp(metric->tag, first->tag);
    if (order < 0)
    {
      first = metric;
    }
  }
  return first;
}

const card_metric_t *card_layout_metric(const card_data_t *data, const char *tag)
{
  if (!data || !tag || !tag[0])
  {
    return NULL;
  }
  const card_metric_t *metric = find_metric(data, tag);
  if (metric)
  {
    return metric;
  }
  int indexed = strncmp(tag, "aqm:metric:", 11);
  if (indexed == 0 && tag[11] >= '1' && tag[11] <= '6' && tag[12] == 0)
  {
    unsigned index = (unsigned)(tag[11] - '1');
    if (index < data->metric_count)
    {
      return &data->metrics[index];
    }
    return NULL;
  }
  for (size_t i = 0; i < sizeof(device_aliases) / sizeof(device_aliases[0]); i++)
  {
    const card_default_alias_t *alias = &device_aliases[i];
    int comparison = strcmp(alias->tag, tag);
    if (comparison != 0)
    {
      continue;
    }
    for (const char *const *choice = alias->preferred; *choice; choice++)
    {
      metric = find_metric(data, *choice);
      if (metric)
      {
        if (alias->period_seconds == 0)
        {
          return metric;
        }
        uint32_t seconds = metric_period(metric);
        if (metric->available && seconds == alias->period_seconds)
        {
          return metric;
        }
      }
    }
    if (alias->prefix && alias->suffix)
    {
      metric = find_metric_group(data, alias);
      return metric;
    }
    break;
  }
  return NULL;
}

static void utf8_copy(char *out,size_t size,const char *s) {
  size_t n=strlen(s); if(n>=size) { n=size-1; while(n && ((unsigned char)s[n]&0xc0)==0x80) n--; }
  memcpy(out,s,n); out[n]=0;
}
static bool reset_epoch(const char *s,int64_t *out) {
  if(!s||!*s) return false;
  char *end; long long epoch=strtoll(s,&end,10);
  if(end!=s&&!*end&&epoch>=0&&epoch<=253402300799LL) {*out=(int64_t)epoch;return true;}
  int y,m,d,h,min,sec,n=0;
  if(sscanf(s,"%4d-%2d-%2dT%2d:%2d:%2d%n",&y,&m,&d,&h,&min,&sec,&n)!=6||n!=19||
     y<1970||y>9999||m<1||m>12||h<0||h>23||min<0||min>59||sec<0||sec>59) return false;
  const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  bool leap=y%4==0&&(y%100!=0||y%400==0);
  if(d<1||d>days[m-1]+(m==2&&leap)) return false;
  const char *zone=s+n;
  if(*zone=='.'){zone++;if(!isdigit((unsigned char)*zone))return false;while(isdigit((unsigned char)*zone))zone++;}
  int offset=0;
  if(*zone=='Z'&&!zone[1]) offset=0;
  else if(*zone=='+'||*zone=='-') {
    int zh,zm,used=0;
    if(sscanf(zone+1,"%2d:%2d%n",&zh,&zm,&used)!=2||used!=5||zone[used+1]||zh<0||zh>23||zm<0||zm>59)return false;
    offset=(zh*60+zm)*60*(*zone=='+'?1:-1);
  } else return false;
  int adjusted=y-(m<=2),era=adjusted/400,year=adjusted-era*400;
  int doy=(153*(m+(m>2?-3:9))+2)/5+d-1;
  int64_t date=(int64_t)era*146097+year*365+year/4-year/100+doy-719468;
  *out=date*86400+h*3600+min*60+sec-offset;
  return *out>=0;
}
void card_reset_in(const char *reset,int64_t now,char *out,size_t capacity) {
  if(!out||!capacity)return;
  int64_t epoch;
  if(now<=0||!reset_epoch(reset,&epoch)){snprintf(out,capacity,"--");return;}
  if(epoch<=now){snprintf(out,capacity,"已到重置时间");return;}
  int64_t minutes=(epoch-now+59)/60;
  if(minutes>=1440) snprintf(out,capacity,"%lldd %lldh",(long long)(minutes/1440),(long long)(minutes%1440/60));
  else if(minutes>=60) snprintf(out,capacity,"%lldh %lldm",(long long)(minutes/60),(long long)(minutes%60));
  else snprintf(out,capacity,"%lldm",(long long)minutes);
}
bool card_date_time(const char *value,int offset_minutes,const char *prefix,char *out,size_t capacity) {
  if(!out||!capacity)return false;
  out[0]=0;
  int64_t epoch;
  if(offset_minutes < -840 || offset_minutes > 840 || !reset_epoch(value,&epoch)||epoch>253402300799LL)return false;
  /* Civil date from integer days, independent of libc/time_t and local TZ. */
  int64_t local=epoch+(int64_t)offset_minutes*60;
  int64_t days=local/86400,seconds=local%86400;
  if(seconds<0){seconds+=86400;days--;}
  int64_t z=days+719468,era=(z>=0?z:z-146096)/146097;
  unsigned doe=(unsigned)(z-era*146097);
  unsigned yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
  unsigned doy=doe-(365*yoe+yoe/4-yoe/100);
  unsigned mp=(5*doy+2)/153;
  unsigned day=doy-(153*mp+2)/5+1;
  unsigned month=mp<10?mp+3:mp-9;
  snprintf(out,capacity,"%s%02u/%02u %02u:%02u",prefix?prefix:"",month,day,(unsigned)(seconds/3600),(unsigned)(seconds%3600/60));
  return true;
}
void card_reset_in_zh(const char *reset,int64_t now,char *out,size_t capacity) {
  if(!out||!capacity)return;
  int64_t epoch;
  if(now<=0||!reset_epoch(reset,&epoch)){out[0]=0;return;}
  if(epoch<=now){snprintf(out,capacity,"待刷新");return;}
  int64_t minutes=(epoch-now+59)/60;
  if(minutes>=1440)snprintf(out,capacity,"%lld天%lld时",(long long)(minutes/1440),(long long)(minutes%1440/60));
  else if(minutes>=60)snprintf(out,capacity,"%lld时%lld分",(long long)(minutes/60),(long long)(minutes%60));
  else snprintf(out,capacity,"%lld分",(long long)minutes);
}
const char *card_brand_name(const char *provider)
{
    static const struct { const char *id; const char *name; } brands[] = {
        {"codex", "Codex"},
        {"antigravity", "Antigravity"},
        {"claude", "Claude"},
        {"deepseek", "DeepSeek"},
        {"newapi", "New API"},
        {"sub2api", "Sub2API"},
        {"copilot", "GitHub Copilot"},
        {"kiro", "Kiro"},
        {"grok", "Grok CLI"},
        {"codebuddy", "CodeBuddy 国际"},
        {"codebuddy-cn", "CodeBuddy 国内"},
        {"workbuddy", "WorkBuddy"},
        {"zcode", "ZCode Start Plan"},
        {"trae", "Trae 国际"},
        {"trae-solo", "Trae SOLO 国际"},
        {"trae-cn", "Trae 国内"},
        {"trae-solo-cn", "Trae SOLO 国内"},
        {"kimi-code", "Kimi Code"},
        {"kimi-api", "Kimi 开放平台"},
        {"glm-coding-plan", "GLM Coding Plan"},
        {"openai-usage", "OpenAI"},
    };
    if (!provider)
    {
        return "";
    }
    for (size_t i = 0; i < sizeof(brands) / sizeof(brands[0]); i++)
    {
        int match = strcmp(provider, brands[i].id);
        if (match == 0)
        {
            return brands[i].name;
        }
    }
    return provider;
}

static void normalize_plan(const char *plan, char *out, size_t capacity)
{
    if (!plan)
    {
        out[0] = 0;
        return;
    }
    int space = isspace((unsigned char)*plan);
    while (space)
    {
        plan++;
        space = isspace((unsigned char)*plan);
    }
    size_t n = strlen(plan);
    while (n > 0)
    {
        space = isspace((unsigned char)plan[n - 1]);
        if (!space)
        {
            break;
        }
        n--;
    }
    if (n >= capacity)
    {
        out[0] = 0;
        return;
    }
    for (size_t i = 0; i < n; i++)
    {
        space = isspace((unsigned char)plan[i]);
        if (plan[i] == '_' || space)
        {
            out[i] = '-';
        }
        else
        {
            int lower = tolower((unsigned char)plan[i]);
            out[i] = (char)lower;
        }
    }
    out[n] = 0;
}

const char *card_plan_tag(const char *provider, const char *plan)
{
    static const struct { const char *provider; const char *alias; const char *label; } aliases[] = {
        {"codex", "free", "FREE"},
        {"codex", "plus", "PLUS"},
        {"codex", "k12", "K12"},
        {"codex", "team", "TEAM"},
        {"codex", "pro100", "PRO100"},
        {"codex", "prolite", "PRO100"},
        {"codex", "pro-lite", "PRO100"},
        {"codex", "pro-5x", "PRO100"},
        {"codex", "codex-pro-5x", "PRO100"},
        {"codex", "pro-100", "PRO100"},
        {"codex", "chatgptprolite", "PRO100"},
        {"codex", "pro200", "PRO200"},
        {"codex", "pro", "PRO200"},
        {"codex", "pro-20x", "PRO200"},
        {"codex", "codex-pro-20x", "PRO200"},
        {"codex", "pro-200", "PRO200"},
        {"codex", "chatgptpro", "PRO200"},
        {"codex", "pro500", "PRO500"},
        {"codex", "promax", "PRO500"},
        {"codex", "pro-max", "PRO500"},
        {"codex", "pro-500", "PRO500"},
        {"codex", "chatgptpromax", "PRO500"},
        {"antigravity", "free", "FREE"},
        {"antigravity", "free-tier", "FREE"},
        {"antigravity", "standard-tier", "FREE"},
        {"antigravity", "legacy", "FREE"},
        {"antigravity", "plus", "PLUS"},
        {"antigravity", "g1-plus", "PLUS"},
        {"antigravity", "g1-plus-tier", "PLUS"},
        {"antigravity", "pro", "PRO"},
        {"antigravity", "g1-pro", "PRO"},
        {"antigravity", "g1-pro-tier", "PRO"},
        {"antigravity", "ultra", "ULTRA"},
        {"antigravity", "g1-ultra", "ULTRA"},
        {"antigravity", "g1-ultra-tier", "ULTRA"},
        {"claude", "free", "FREE"},
        {"claude", "pro", "PRO"},
        {"claude", "max", "MAX"},
        {"claude", "max5x", "MAX5X"},
        {"claude", "max-5x", "MAX5X"},
        {"claude", "max20x", "MAX20X"},
        {"claude", "max-20x", "MAX20X"},
    };
    static const char *const raw_providers[] = {
        "copilot", "kiro", "trae", "trae-solo", "trae-cn", "trae-solo-cn", "kimi-code", "zcode", "glm-coding-plan"
    };
    char normalized[97];
    normalize_plan(plan, normalized, sizeof(normalized));
    if (!provider || !normalized[0])
    {
        return "";
    }
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++)
    {
        int provider_match = strcmp(provider, aliases[i].provider);
        int alias_match = strcmp(normalized, aliases[i].alias);
        if (provider_match == 0 && alias_match == 0)
        {
            return aliases[i].label;
        }
    }
    for (size_t i = 0; i < sizeof(raw_providers) / sizeof(raw_providers[0]); i++)
    {
        int provider_match = strcmp(provider, raw_providers[i]);
        if (provider_match == 0)
        {
            for (const unsigned char *p = (const unsigned char *)plan; *p; p++)
            {
                if (*p < 0x20 || *p == 0x7f)
                {
                    return "";
                }
            }
            return plan;
        }
    }
    return "";
}
void card_value_unit(const char *value,const char *unit,bool available,char *out,size_t capacity) {
  if(!out||!capacity)return;
  if(!available||!value||!value[0]){snprintf(out,capacity,"--");return;}
  if(!unit||!unit[0])snprintf(out,capacity,"%s",value);
  else if(!strcmp(unit,"%")) {
    char *end;
    double number=strtod(value,&end);
    /* Match Math.round(value * 10) in the editor; round display text only.
       Keep non-numeric strings and unsafe magnitudes in their original form. */
    if(end!=value&&!*end&&isfinite(number)&&fabs(number)<=900719925474099.0) {
      double scaled=number*10.0,rounded=floor(scaled);
      if(scaled-rounded>=0.5)rounded+=1;
      rounded/=10.0;
      if(rounded==0)rounded=0; /* Do not display negative zero. */
      snprintf(out,capacity,rounded==floor(rounded)?"%.0f%%":"%.1f%%",rounded);
    } else snprintf(out,capacity,"%s%%",value);
  }
  else if(!strcmp(unit,"CNY")||!strcmp(unit,"RMB")||!strcmp(unit,"¥"))snprintf(out,capacity,"¥%s",value);
  else if(!strcmp(unit,"USD")||!strcmp(unit,"$"))snprintf(out,capacity,"$%s",value);
  else if(!strcmp(unit,"EUR")||!strcmp(unit,"€"))snprintf(out,capacity,"€%s",value);
  else if(!strcmp(unit,"GBP")||!strcmp(unit,"£"))snprintf(out,capacity,"£%s",value);
  else snprintf(out,capacity,"%s %s",value,unit);
}
static void data_field(char *out, size_t size, const cJSON *d,
                       const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(d, key);
  if (cJSON_IsString(v))
    utf8_copy(out, size, v->valuestring);
  else if (cJSON_IsNumber(v))
    snprintf(out, size, !strcmp(key,"reset_at") ? "%.17g" : (!strcmp(key,"value")&&isfinite(v->valuedouble)&&v->valuedouble==floor(v->valuedouble)&&fabs(v->valuedouble)<=9007199254740991.0) ? "%.0f" : "%.8g", v->valuedouble);
  else
    out[0] = 0;
}
card_status_icon_t card_status_icon_parse(const cJSON *d)
{
  const cJSON *status_icon = cJSON_GetObjectItemCaseSensitive(d, "card_status_icon");
  bool enabled = cJSON_IsTrue(status_icon);
  if (!enabled)
  {
    return CARD_STATUS_ICON_NONE;
  }
  const cJSON *left_value = cJSON_GetObjectItemCaseSensitive(d, "card_status_icon_left");
  bool left = cJSON_IsTrue(left_value);
  card_status_icon_t placement = left ? CARD_STATUS_ICON_LEFT : CARD_STATUS_ICON_RIGHT;
  return placement;
}
static bool card_metric_tags_valid(const cJSON *metrics, uint8_t *metric_count)
{
  if (metric_count)
  {
    *metric_count = 0;
  }
  if (!metrics)
  {
    return true;
  }
  bool is_array = cJSON_IsArray(metrics);
  int count = cJSON_GetArraySize(metrics);
  if (!is_array || count > CARD_MAX_METRICS)
  {
    return false;
  }
  const cJSON *entry;
  cJSON_ArrayForEach(entry, metrics)
  {
    const cJSON *tag = cJSON_GetObjectItemCaseSensitive(entry, "tag");
    bool is_string = cJSON_IsString(tag);
    if (!is_string || !tag->valuestring[0])
    {
      return false;
    }
    size_t length = strlen(tag->valuestring);
    size_t valid = strspn(tag->valuestring, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-/:");
    if (length > 96 || valid != length)
    {
      return false;
    }
    for (const cJSON *previous = metrics->child; previous != entry; previous = previous->next)
    {
      const cJSON *previous_tag = cJSON_GetObjectItemCaseSensitive(previous, "tag");
      int same_tag = strcmp(tag->valuestring, previous_tag->valuestring);
      if (same_tag == 0)
      {
        return false;
      }
    }
  }
  if (metric_count)
  {
    *metric_count = (uint8_t)count;
  }
  return true;
}

bool card_data_valid(const cJSON *data)
{
  const cJSON *validity = cJSON_GetObjectItemCaseSensitive(data, "valid");
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(data, "metrics");
  bool object = cJSON_IsObject(data);
  bool rejected = cJSON_IsFalse(validity);
  bool tags_valid = card_metric_tags_valid(metrics, NULL);
  return object && !rejected && tags_valid;
}

static void parse_card_header(const cJSON *d, card_data_header_t *out)
{
  out->status_icon = card_status_icon_parse(d);
  const cJSON *phase = cJSON_GetObjectItemCaseSensitive(d, "card_status_phase");
  bool phase_number = cJSON_IsNumber(phase);
  out->status_phase = 0;
  if (phase_number && phase->valueint >= 0 && phase->valueint < AQM_CARD_STATUS_PHASE_COUNT)
  {
    out->status_phase = (uint8_t)phase->valueint;
  }
  const cJSON *subscription = cJSON_GetObjectItemCaseSensitive(d, "subscription");
  const cJSON *now = cJSON_GetObjectItemCaseSensitive(d, "now");
  data_field(out->plan_name, sizeof(out->plan_name), subscription, "plan");
  bool time_number = cJSON_IsNumber(now);
  out->now = time_number && now->valuedouble > 0 && now->valuedouble <= 253402300799.0 ?
      (int64_t)now->valuedouble : 0;
  const cJSON *account = cJSON_GetObjectItemCaseSensitive(d, "account");
  bool account_object = cJSON_IsObject(account);
  const cJSON *meta = account_object ? account : d;
  data_field(out->id, sizeof(out->id), meta, "id");
  data_field(out->provider, sizeof(out->provider), meta, "provider");
  data_field(out->account_name, sizeof(out->account_name), meta, "account_name");
  data_field(out->remark, sizeof(out->remark), meta, "remark");
  data_field(out->provider_name, sizeof(out->provider_name), meta, "provider_name");
  if (!out->provider_name[0])
  {
    utf8_copy(out->provider_name, sizeof(out->provider_name), out->provider);
  }
  const cJSON *name = cJSON_GetObjectItemCaseSensitive(d, "name");
  if (name)
  {
    data_field(out->name, sizeof(out->name), d, "name");
  }
  data_field(out->value, sizeof(out->value), d, "value");
  data_field(out->unit, sizeof(out->unit), d, "unit");
  data_field(out->caption, sizeof(out->caption), d, "status");
  data_field(out->updated, sizeof(out->updated), d, "updated");
  const cJSON *percent = cJSON_GetObjectItemCaseSensitive(d, "remaining_percent");
  bool percent_number = cJSON_IsNumber(percent);
  out->remaining_percent = percent_number && percent->valuedouble >= 0 && percent->valuedouble <= 100 ?
      (int)percent->valuedouble : -1;
  const cJSON *validity = cJSON_GetObjectItemCaseSensitive(d, "valid");
  bool rejected = cJSON_IsFalse(validity);
  out->valid = !rejected;
}

static void parse_card_metrics(const cJSON *metrics, card_metric_t *out)
{
  const cJSON *m;
  cJSON_ArrayForEach(m, metrics)
  {
    card_metric_t *v = out++;
    memset(v, 0, sizeof(*v));
    data_field(v->tag, sizeof(v->tag), m, "tag");
    data_field(v->label, sizeof(v->label), m, "label");
    data_field(v->value, sizeof(v->value), m, "value");
    data_field(v->unit, sizeof(v->unit), m, "unit");
    data_field(v->reset_at, sizeof(v->reset_at), m, "reset_at");
    data_field(v->status, sizeof(v->status), m, "status");
    data_field(v->pool, sizeof(v->pool), m, "pool");
    data_field(v->window, sizeof(v->window), m, "window");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(m, "value");
    const cJSON *percent = cJSON_GetObjectItemCaseSensitive(m, "remaining_percent");
    bool percent_number = cJSON_IsNumber(percent);
    bool has_percent = percent_number && isfinite(percent->valuedouble) &&
                       percent->valuedouble >= 0 && percent->valuedouble <= 100;
    v->remaining_percent = has_percent ? (int)percent->valuedouble : -1;
    bool value_string = cJSON_IsString(value);
    bool value_number = cJSON_IsNumber(value);
    bool has_amount = value_string || (value_number && isfinite(value->valuedouble));
    const cJSON *period = cJSON_GetObjectItemCaseSensitive(m, "period_seconds");
    bool has_period = cJSON_IsNumber(period);
    if (has_period && period->valuedouble >= 1 && period->valuedouble <= UINT32_MAX)
    {
      double seconds = floor(period->valuedouble);
      if (seconds == period->valuedouble)
      {
        v->period_seconds = (uint32_t)seconds;
      }
    }
    int unavailable = strcmp(v->status, "unavailable");
    int error = strcmp(v->status, "error");
    v->available = (has_amount || has_percent) && unavailable != 0 && error != 0;
  }
}

void card_data_parse(const cJSON *d, card_data_t *out)
{
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(d, "metrics");
  bool tags_valid = card_metric_tags_valid(metrics, &out->data.metric_count);
  parse_card_header(d, &out->data);
  if (tags_valid)
  {
    parse_card_metrics(metrics, out->metrics);
  }
  else
  {
    out->valid = false;
  }
}

static bool resize_compact_metrics(card_compact_t *card, uint8_t count)
{
  if (count == card->data.metric_count)
  {
    return true;
  }
  card_metric_t *metrics = NULL;
  if (count)
  {
    size_t bytes = (size_t)count * sizeof(*metrics);
#ifdef ESP_PLATFORM
    metrics = heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT);
#else
    metrics = malloc(bytes);
#endif
    if (!metrics)
    {
      return false;
    }
  }
  free(card->metrics);
  card->metrics = metrics;
  card->data.metric_count = count;
  return true;
}

bool card_compact_can_parse_without_allocation(const cJSON *d, const card_compact_t *card)
{
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(d, "metrics");
  bool array = cJSON_IsArray(metrics);
  if (!array)
  {
    return true;
  }
  int count = cJSON_GetArraySize(metrics);
  return count == 0 || count == card->data.metric_count;
}

bool card_compact_parse(const cJSON *d, card_compact_t *out)
{
  const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(d, "metrics");
  uint8_t count = 0;
  bool tags_valid = card_metric_tags_valid(metrics, &count);
  bool resized = resize_compact_metrics(out, count);
  if (!resized)
  {
    return false;
  }
  parse_card_header(d, &out->data);
  if (tags_valid)
  {
    parse_card_metrics(metrics, out->metrics);
  }
  else
  {
    out->data.valid = false;
  }
  return true;
}

bool card_compact_store(card_compact_t *out, const card_data_header_t *data, const card_metric_t *metrics)
{
  uint8_t count = data->metric_count;
  if (count > CARD_MAX_METRICS || (count && !metrics))
  {
    return false;
  }
  bool resized = resize_compact_metrics(out, count);
  if (!resized)
  {
    return false;
  }
  out->data = *data;
  if (count && out->metrics != metrics)
  {
    memcpy(out->metrics, metrics, (size_t)count * sizeof(*metrics));
  }
  return true;
}

void card_compact_expand(const card_compact_t *source, card_data_t *out)
{
  out->data = source->data;
  uint8_t count = source->data.metric_count;
  if (count)
  {
    memcpy(out->metrics, source->metrics, (size_t)count * sizeof(*source->metrics));
  }
}

void card_compact_clear(card_compact_t *card)
{
  free(card->metrics);
  memset(card, 0, sizeof(*card));
}

static const char *str(const cJSON *a, const char *k) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(a, k);
  return cJSON_IsString(v) ? v->valuestring : NULL;
}
static int integer(const cJSON *a, const char *k, int min, int max) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(a, k);
  if (!cJSON_IsNumber(v) || v->valuedouble < min || v->valuedouble > max ||
      v->valuedouble != floor(v->valuedouble))
    return -1;
  return (int)v->valuedouble;
}
static int choice(const char *s, const char *const *list, int n) {
  if (s)
    for (int i = 0; i < n; i++)
      if (!strcmp(s, list[i]))
        return i;
  return -1;
}
static bool keys(const cJSON *o, const char *const *names, int n) {
  if (!cJSON_IsObject(o))
    return false;
  for (const cJSON *p = o->child; p; p = p->next)
    if (choice(p->string, names, n) < 0)
      return false;
  return true;
}
bool card_layout_parse(const cJSON *a, card_layout_t *out) {
  memset(out, 0, sizeof(*out));
  const char *root_keys[] = {"schema", "width", "height", "widgets"};
  const char *widget_keys[] = {"id",     "type", "x",    "y",      "width",
                               "height", "font", "text", "binding", "metric_tag", "visible", "utc_offset_minutes", "visible_when_positive", "hide_when_unavailable"};
  if (!keys(a, root_keys, 4))
    return false;
  const char *schema = str(a, "schema");
  if (!schema)
  {
    return false;
  }
  int schema_v1 = strcmp(schema, "aqm.card/v1");
  int schema_v2 = strcmp(schema, "aqm.card/v2");
  int schema_v3 = strcmp(schema, "aqm.card/v3");
  int width = integer(a, "width", 1, 400),
      height = integer(a, "height", 1, 300);
  cJSON *widgets = cJSON_GetObjectItemCaseSensitive(a, "widgets");
  bool legacy_size = (width == AQM_CARD_LEGACY_NARROW_WIDTH && height == AQM_CARD_LEGACY_NARROW_HEIGHT) ||
      (width == AQM_CARD_LEGACY_WIDE_WIDTH && height == AQM_CARD_LEGACY_WIDE_HEIGHT);
  bool current_size = (width == AQM_CARD_NARROW_WIDTH && height == AQM_CARD_NARROW_HEIGHT) ||
      (width == AQM_CARD_WIDE_WIDTH && height == AQM_CARD_WIDE_HEIGHT);
  bool modern = schema_v3 == 0;
  bool widgets_valid = cJSON_IsArray(widgets);
  int widget_count = cJSON_GetArraySize(widgets);
  if ((!modern && schema_v1 && schema_v2) ||
      (!legacy_size && !(modern && current_size)) || !widgets_valid || widget_count > CARD_MAX_WIDGETS)
  {
    return false;
  }
  out->width = width;
  out->height = height;
  out->schema_version = modern ? 3 : schema_v2 == 0 ? 2 : 1;
  const char *types[] = {"text", "value", "bar", "line", "badge"};
  const char *bindings[] = {
      "", "name", "value", "unit", "status", "updated", "remaining_percent", "account_name", "remark", "provider_name", "metric_label", "reset_at", "plan_name", "reset_in", "display_name", "value_unit", "date_time"};
  const cJSON *w;
  cJSON_ArrayForEach(w, widgets) {
    if (!keys(w, widget_keys, out->schema_version>=3?14:11))
      return false;
    const char *id = str(w, "id"), *text = str(w, "text");
    int type = choice(str(w, "type"), types, out->schema_version>=3?5:4),
        binding = choice(str(w, "binding"), bindings, out->schema_version>=3?17:14);
    const cJSON *tag=cJSON_GetObjectItemCaseSensitive(w,"metric_tag"), *visible=cJSON_GetObjectItemCaseSensitive(w,"visible");
    if((tag&&(!cJSON_IsString(tag)||strlen(tag->valuestring)>96)) || (visible&&!cJSON_IsBool(visible))) return false;
    if(tag) for(const char *s=tag->valuestring;*s;s++) if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||strchr("._-/:",*s))) return false;
    const cJSON *hide = cJSON_GetObjectItemCaseSensitive(w, "hide_when_unavailable");
    bool hide_flag = cJSON_IsBool(hide);
    bool hide_when_unavailable = cJSON_IsTrue(hide);
    if ((hide && !hide_flag) || (hide_when_unavailable && (!tag || !tag->valuestring[0])))
    {
      return false;
    }
    const cJSON *guard=cJSON_GetObjectItemCaseSensitive(w,"visible_when_positive"),*offset=cJSON_GetObjectItemCaseSensitive(w,"utc_offset_minutes");
    if(guard&&(!cJSON_IsString(guard)||!guard->valuestring[0]||strlen(guard->valuestring)>96))return false;
    if(guard)for(const char *s=guard->valuestring;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||strchr("._-/:",*s)))return false;
    if(offset&&(!cJSON_IsNumber(offset)||!isfinite(offset->valuedouble)||offset->valuedouble < -840||offset->valuedouble>840||offset->valuedouble!=floor(offset->valuedouble)))return false;
    int x = integer(w, "x", 0, width), y = integer(w, "y", 0, height);
    int ww = integer(w, "width", 1, width),
        hh = integer(w, "height", 1, height);
    int font = integer(w, "font", out->schema_version>=3?10:14, 40);
    if (!id || !id[0] || strlen(id) > 32 || !text || strlen(text) > 96 ||
        type < 0 || binding < 0 || x < 0 || y < 0 || ww < 0 || hh < 0 ||
        x + ww > width || y + hh > height ||
        (font != 14 && font != 18 && font != 24 && font != 40 && !(out->schema_version>=3&&(font==10||font==12))))
      return false;
    if ((type == CARD_BAR && binding != CARD_PERCENT) ||
        (type == CARD_LINE && binding != CARD_STATIC))
      return false;
    /* The compact badge font deliberately contains ASCII only. */
    if(out->schema_version>=3 && font==10 && type!=CARD_BAR && type!=CARD_LINE) {
      if(binding!=CARD_STATIC && binding!=CARD_PROVIDER_NAME && binding!=CARD_PLAN_NAME &&
         binding!=CARD_PERCENT) return false;
      if(binding==CARD_STATIC)for(const unsigned char *s=(const unsigned char *)text;*s;s++)if(*s<32||*s>126)return false;
    }
    for (const char *s = id; *s; s++)
      if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
            (*s >= '0' && *s <= '9') || *s == '_' || *s == '-'))
        return false;
    for (int i = 0; i < out->count; i++)
      if (!strcmp(out->widgets[i].id, id))
        return false;
    card_widget_t *v = &out->widgets[out->count++];
    strcpy(v->id, id);
    strcpy(v->text, text);
    v->type = type;
    v->binding = binding;
    v->x = x;
    v->y = y;
    v->width = ww;
    v->height = hh;
    v->font = font;
    v->visible=!cJSON_IsFalse(visible);
    v->hide_when_unavailable = hide_when_unavailable;
    if(tag) strcpy(v->metric_tag,tag->valuestring);
    if(guard)strcpy(v->visible_when_positive,guard->valuestring);
    v->utc_offset_minutes=offset?(int16_t)offset->valuedouble:0;
  }
  out->valid = true;
  return true;
}

bool card_layout_parse_device(const cJSON *json, bool stacked, card_layout_t *out)
{
  if (!out)
  {
    return false;
  }
  memset(out, 0, sizeof(*out));
  const char *schema = str(json, "schema");
  if (!schema)
  {
    return false;
  }
  int schema_difference = strcmp(schema, AQM_CARD_DEVICE_SCHEMA);
  int width = integer(json, "width", 1, AQM_CARD_PAGE_WIDTH);
  int height = integer(json, "height", 1, AQM_CARD_PAGE_HEIGHT);
  int expected_width = stacked ? AQM_CARD_WIDE_WIDTH : AQM_CARD_NARROW_WIDTH;
  int expected_height = stacked ? AQM_CARD_WIDE_HEIGHT : AQM_CARD_NARROW_HEIGHT;
  if (schema_difference != 0 || width != expected_width || height != expected_height)
  {
    return false;
  }
  bool parsed = card_layout_parse(json, out);
  return parsed;
}
