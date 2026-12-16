#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct query_tls_entry query_tls_entry_t;

/* One entry per account slot. No raw tokens, HTTP bodies or sockets. */
typedef struct
{
    char host[254];
    char identity[65];
    uint8_t headers[32];
    uint32_t auth, bundle, network;
    bool post;
} query_tls_key_t;

typedef struct
{
    query_tls_entry_t *entry;
    query_tls_key_t key;
    void (*power)(void *user, bool begin);
    void *user;
    bool cacheable, started, finished;
} query_tls_scope_t;

void query_tls_enter(query_tls_scope_t *scope);
void query_tls_leave(void);
void query_tls_drop(query_tls_entry_t **entry);
void query_tls_expire(query_tls_entry_t **entry, int64_t now, uint32_t network);
