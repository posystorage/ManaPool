#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <assert.h>
static inline void esp_fill_random(void *out,size_t n){assert(BCryptGenRandom(NULL,out,(ULONG)n,BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0);}
