#pragma once
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#define AQM_RUNTIME_ABI 2
#define AQM_MAX_METRICS 32
#define AQM_METRIC_TAG_MAX 96
#define AQM_HTTP_MAX 65536
#define AQM_MAX_HTTP_REQUESTS 8
#define AQM_LUA_MAX (256*1024)
#define AQM_SCRIPT_MAX 8192
/* Callback returns zero on success. request/response are JSON; never log their bodies. */
typedef int (*aqm_io_fn)(void *context,const char *request,char *response,size_t capacity);
typedef uint64_t (*aqm_clock_fn)(void *context);
cJSON *aqm_json_parse(const char *text,size_t length);
int aqm_url_allowed(const char *url,const cJSON *hosts);
int aqm_data_valid(const cJSON *data);
int aqm_run(const char *script,const char *credentials,const char *hosts,int64_t now,
            aqm_io_fn io,aqm_clock_fn clock,void *context,char *output,size_t capacity);

