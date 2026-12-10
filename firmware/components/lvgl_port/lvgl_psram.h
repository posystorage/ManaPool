#pragma once
#include <stddef.h>

/* LVGL's TLSF allocator takes this pool after lvgl_port_init reserves it. */
void *aqm_lvgl_object_pool(size_t size);
