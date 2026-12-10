#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    char ssid[33], password[65];
} network_credentials_t;
static inline int net_hex(unsigned char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}
static inline bool net_utf8(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = p[i++], count = 0, min = 0, value = 0;
        if (c < 0x80) {
            if (c < 32 || c == 127)
                return false;
            continue;
        }
        if ((c & 0xe0) == 0xc0) {
            count = 1;
            value = c & 31;
            min = 0x80;
        } else if ((c & 0xf0) == 0xe0) {
            count = 2;
            value = c & 15;
            min = 0x800;
        } else if ((c & 0xf8) == 0xf0) {
            count = 3;
            value = c & 7;
            min = 0x10000;
        } else
            return false;
        if (i + count > n)
            return false;
        while (count--) {
            unsigned b = p[i++];
            if ((b & 0xc0) != 0x80)
                return false;
            value = (value << 6) | (b & 63);
        }
        if (value < min || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
            return false;
    }
    return true;
}
static inline bool net_credentials_valid(const network_credentials_t *c) {
    size_t sn = strnlen(c->ssid, sizeof(c->ssid)), pn = strnlen(c->password, sizeof(c->password));
    if (!sn || sn > 32 || !net_utf8((const unsigned char *)c->ssid, sn))
        return false;
    if (!pn)
        return true;
    if (pn == 64) {
        for (size_t i = 0; i < pn; i++)
            if (net_hex(c->password[i]) < 0)
                return false;
        return true;
    }
    return pn >= 8 && pn <= 63 && net_utf8((const unsigned char *)c->password, pn);
}
static inline bool net_decode_field(const char *p, size_t n, char *out, size_t cap) {
    size_t used = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = p[i];
        if (ch == '%') {
            if (i + 2 >= n)
                return false;
            int a = net_hex(p[i + 1]), b = net_hex(p[i + 2]);
            if (a < 0 || b < 0)
                return false;
            ch = (unsigned char)((a << 4) | b);
            i += 2;
        } else if (ch == '+')
            ch = ' ';
        if (!ch || used + 1 >= cap)
            return false;
        out[used++] = (char)ch;
    }
    out[used] = 0;
    return true;
}
static inline bool net_parse_credentials(const char *body, size_t length, network_credentials_t *out) {
    if (!body || !out || !length || length > 384)
        return false;
    memset(out, 0, sizeof(*out));
    unsigned seen = 0;
    for (size_t pos = 0; pos < length;) {
        size_t end = pos;
        while (end < length && body[end] != '&')
            end++;
        size_t eq = pos;
        while (eq < end && body[eq] != '=')
            eq++;
        if (eq == end)
            return false;
        char key[16];
        if (!net_decode_field(body + pos, eq - pos, key, sizeof(key)))
            return false;
        unsigned flag;
        char *value;
        size_t cap;
        char version[4];
        if (!strcmp(key, "ssid")) {
            flag = 1;
            value = out->ssid;
            cap = sizeof(out->ssid);
        } else if (!strcmp(key, "password")) {
            flag = 2;
            value = out->password;
            cap = sizeof(out->password);
        } else if (!strcmp(key, "version")) {
            flag = 4;
            value = version;
            cap = sizeof(version);
        } else
            return false;
        if (seen & flag)
            return false;
        seen |= flag;
        if (!net_decode_field(body + eq + 1, end - eq - 1, value, cap))
            return false;
        if (flag == 4 && strcmp(version, "1"))
            return false;
        pos = end + 1;
    }
    return (seen & 3) == 3 && net_credentials_valid(out);
}
static inline bool net_encode_credentials(const network_credentials_t *c, char *out, size_t cap) {
    if (!net_credentials_valid(c) || cap < 32)
        return false;
    size_t n = 0;
    const char *names[] = {"version=1&ssid=", "&password="};
    const char *values[] = {c->ssid, c->password};
    for (unsigned part = 0; part < 2; part++) {
        size_t prefix = strlen(names[part]);
        if (n + prefix >= cap)
            return false;
        memcpy(out + n, names[part], prefix);
        n += prefix;
        for (const unsigned char *p = (const unsigned char *)values[part]; *p; p++) {
            if (n + 3 >= cap)
                return false;
            static const char hex[] = "0123456789ABCDEF";
            out[n++] = '%';
            out[n++] = hex[*p >> 4];
            out[n++] = hex[*p & 15];
        }
    }
    out[n] = 0;
    return true;
}
static inline bool net_token_equal(const char *a, const char *b) {
    if (!a || !b || strlen(a) != 32 || strlen(b) != 32)
        return false;
    unsigned difference = 0;
    for (unsigned i = 0; i < 32; i++)
        difference |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return difference == 0;
}
static inline uint32_t net_retry_delay_ms(unsigned failures) {
    return failures > 5 ? 30000U : 1000U << failures;
}
