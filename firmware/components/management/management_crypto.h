#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool management_hash(const void *bytes, size_t size, uint8_t out[32]);
void management_hex(const uint8_t *bytes, size_t size, char *out);
bool management_unhex(const char *text, uint8_t *out, size_t size);
