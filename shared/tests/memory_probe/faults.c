#include "aqm_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t allocations;
static size_t live;
static size_t fail_at;

static void *allocate(size_t bytes)
{
    ++allocations;
    if (allocations == fail_at)
    {
        return NULL;
    }
    void *p = malloc(bytes);
    if (p)
    {
        ++live;
    }
    return p;
}

static void release(void *p)
{
    if (p)
    {
        --live;
    }
    free(p);
}

static int reply(void *ctx, const char *request, char *out, size_t size)
{
    (void)ctx;
    (void)request;
    snprintf(out, size, "{\"status\":200,\"body\":{\"balance\":3}}");
    return 0;
}

int run_allocation_faults(void)
{
    cJSON_Hooks hooks = {allocate, release};
    cJSON_InitHooks(&hooks);
    const char *script = "return function(c) local b=c.get('https://fixture.invalid/',{test='ok'});"
                         "c.commit_credentials({api_key='fixture'});return {metrics={{tag='balance',"
                         "label='Balance',value=b.balance,unit='USD'}}} end";
    char out[4096];
    size_t limit = 0;
    for (size_t i = 0; i <= limit; ++i)
    {
        allocations = 0;
        fail_at = i;
        int code = aqm_run(script, "{}", "[\"fixture.invalid\"]", 1, reply, NULL, NULL, out, sizeof(out));
        char *success = strstr(out, "\"ok\":true");
        if (live || (i == 0 && (code || !success)) || (i > 0 && success))
        {
            fprintf(stderr, "allocation %zu: live=%zu, result=%s\n", i, live, out);
            return 1;
        }
        if (i == 0)
        {
            limit = allocations;
        }
    }
    printf("%zu individual cJSON allocation failures returned errors without leaking\n", limit);
    return 0;
}
