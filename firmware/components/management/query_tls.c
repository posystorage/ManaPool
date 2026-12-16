#include "query_tls.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esp_heap_caps.h"
#include "mbedtls/ssl.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define SESSION_AGE_US INT64_C(660000000)
#define SESSION_OFFERS 2

struct query_tls_entry
{
    mbedtls_ssl_session session;
    query_tls_key_t key;
    int64_t created;
    unsigned offers;
};

/* The IDF 6.1 client runs the handshake synchronously on the calling task,
 * including each continuation of an asynchronous perform(). Other clients
 * and other tasks always see a null scope. */
static _Thread_local query_tls_scope_t *current;

void query_tls_drop(query_tls_entry_t **entry)
{
    query_tls_entry_t *old = *entry;
    *entry = NULL;
    if (old)
    {
        mbedtls_ssl_session_free(&old->session);
        free(old);
    }
}

void query_tls_set_route(query_tls_scope_t *scope, bool proxied, uint32_t revision)
{
    scope->proxied = proxied;
    scope->key.proxy_revision = revision;
    if (proxied || (scope->entry && scope->entry->key.proxy_revision != revision))
    {
        query_tls_drop(&scope->entry);
    }
}

int64_t query_tls_expire(query_tls_entry_t **entry, int64_t now, uint32_t network)
{
    query_tls_entry_t *saved = *entry;
    if (!saved)
    {
        return INT64_MAX;
    }
    if (now < saved->created || now - saved->created >= SESSION_AGE_US ||
        saved->offers >= SESSION_OFFERS || saved->key.network != network)
    {
        query_tls_drop(entry);
        return INT64_MAX;
    }
    return (saved->created + SESSION_AGE_US + 999) / 1000;
}

void query_tls_enter(query_tls_scope_t *scope)
{
    scope->started = false;
    scope->finished = false;
    current = scope;
}

static void finish(query_tls_scope_t *scope)
{
    if (scope->started && !scope->finished)
    {
        scope->finished = true;
        scope->power(scope->user, false);
    }
}

void query_tls_leave(void)
{
    query_tls_scope_t *scope = current;
    current = NULL;
    if (scope)
    {
        finish(scope);
    }
}

static int offer(query_tls_scope_t *scope, mbedtls_ssl_context *ssl)
{
    int64_t now = esp_timer_get_time();
    int64_t deadline = query_tls_expire(&scope->entry, now, scope->key.network);
    query_tls_entry_t *entry = scope->entry;
    if (deadline == INT64_MAX)
    {
        return 0;
    }
    /* Match the verified authority and credentials before offering a ticket. */
    const query_tls_key_t *a = &entry->key;
    const query_tls_key_t *b = &scope->key;
    int host = strcmp(a->host, b->host);
    int identity = strcmp(a->identity, b->identity);
    int headers = memcmp(a->headers, b->headers, sizeof(a->headers));
    if (!scope->cacheable || !ssl || host || identity || headers || a->post != b->post ||
        a->auth != b->auth || a->bundle != b->bundle)
    {
        query_tls_drop(&scope->entry);
        return 0;
    }
    /* set_session copies the state. Call it only once, never per EAGAIN. */
    scope->cacheable = false;
    int result = mbedtls_ssl_set_session(ssl, &entry->session);
    entry->offers++;
    if (result != 0 || entry->offers >= SESSION_OFFERS)
    {
        query_tls_drop(&scope->entry);
    }
    return result;
}

static void remember(query_tls_scope_t *scope, mbedtls_ssl_context *ssl)
{
    if (!scope->cacheable || !ssl)
    {
        return;
    }
    uint32_t flags = mbedtls_ssl_get_verify_result(ssl);
    mbedtls_ssl_protocol_version version = mbedtls_ssl_get_version_number(ssl);
    if (flags || version != MBEDTLS_SSL_VERSION_TLS1_2)
    {
        return;
    }
    query_tls_entry_t *entry = heap_caps_calloc(1, sizeof(*entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!entry)
    {
        return;
    }
    mbedtls_ssl_session_init(&entry->session);
    int saved = mbedtls_ssl_get_session(ssl, &entry->session);
    if (saved != 0)
    {
        query_tls_drop(&entry);
        return;
    }
    entry->key = scope->key;
    entry->created = esp_timer_get_time();
    scope->entry = entry;
}

extern int __real_esp_mbedtls_handshake(esp_tls_t *tls, const esp_tls_cfg_t *cfg);

int __wrap_esp_mbedtls_handshake(esp_tls_t *tls, const esp_tls_cfg_t *cfg)
{
    query_tls_scope_t *scope = current;
    if (!scope || scope->finished)
    {
        int direct = __real_esp_mbedtls_handshake(tls, cfg);
        return direct;
    }
    if (!scope->started)
    {
        scope->started = true;
        scope->power(scope->user, true);
        if (scope->cacheable)
        {
            mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
            int loaded = offer(scope, ssl);
            if (loaded != 0)
            {
                /* A partially copied SSL context cannot be used. No request
                 * replay. The next scheduled attempt uses the normal path. */
                finish(scope);
                return -1;
            }
        }
    }
    int rc = __real_esp_mbedtls_handshake(tls, cfg);
    int saved_errno = errno;
    if (rc != 0)
    {
        if (rc == 1 && scope->cacheable)
        {
            mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
            remember(scope, ssl);
        }
        if (rc < 0)
        {
            query_tls_drop(&scope->entry);
        }
        finish(scope);
    }
    errno = saved_errno;
    return rc;
}
