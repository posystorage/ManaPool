cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
set(PROJECT_VER "1.6.11")
project(manapool)
include(cmake/tinyusb_hid_overlay.cmake)
include(cmake/lvgl_i1_fill.cmake)
include(cmake/http_body_sent.cmake)

# Keep the LVGL object pool in PSRAM, including when an existing sdkconfig
# still contains the old 64 KiB default.
idf_component_get_property(aqm_lvgl_lib lvgl__lvgl COMPONENT_LIB)
idf_component_get_property(aqm_lvgl_port_lib lvgl_port COMPONENT_LIB)
set(aqm_lvgl_pool_kib 128)
if(CONFIG_LV_MEM_SIZE_KILOBYTES GREATER aqm_lvgl_pool_kib)
    set(aqm_lvgl_pool_kib ${CONFIG_LV_MEM_SIZE_KILOBYTES})
endif()
math(EXPR aqm_lvgl_pool_bytes "${aqm_lvgl_pool_kib} * 1024")
target_include_directories(${aqm_lvgl_lib} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/components/lvgl_port")
target_compile_definitions(${aqm_lvgl_lib} PRIVATE
    LV_MEM_SIZE=${aqm_lvgl_pool_bytes}U
    LV_MEM_ADR=0
    LV_MEM_POOL_INCLUDE="lvgl_psram.h"
    LV_MEM_POOL_ALLOC=aqm_lvgl_object_pool)
target_compile_definitions(${aqm_lvgl_port_lib} PRIVATE LV_MEM_SIZE=${aqm_lvgl_pool_bytes}U)

# No MSC interfaces: the legacy MSC overlay is intentionally no longer linked.
