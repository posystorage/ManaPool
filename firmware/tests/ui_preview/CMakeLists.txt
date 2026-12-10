cmake_minimum_required(VERSION 3.20)
project(aqm_ui_preview C CXX)
set(CMAKE_C_STANDARD 11)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(AQM_MANAGED_COMPONENTS_DIR "${ROOT}/managed_components" CACHE PATH "ESP-IDF managed components")
set(CJSON_DIR "${AQM_MANAGED_COMPONENTS_DIR}/espressif__cjson/cJSON")
add_subdirectory("${AQM_MANAGED_COMPONENTS_DIR}/lvgl__lvgl" lvgl)
add_executable(ui_preview preview.c
 "${ROOT}/../shared/render/aqm_card.c"
 "${ROOT}/../shared/render/aqm_preview.c" "${ROOT}/../shared/runtime/aqm_json.c"
 "${ROOT}/components/card_layout/card_layout.c" "${CJSON_DIR}/cJSON.c"
 "${ROOT}/components/ui/aqm_ui.c" "${ROOT}/components/ui/home_cards.c"
 "${ROOT}/components/ui/ui_font_10.c" "${ROOT}/components/ui/ui_font_12.c"
 "${ROOT}/components/ui/ui_font_14.c" "${ROOT}/components/ui/ui_font_18.c"
 "${ROOT}/components/ui/ui_font_24.c" "${ROOT}/components/ui/ui_font_40.c")
target_include_directories(ui_preview PRIVATE "${ROOT}/components/ui/include" "${ROOT}/components/card_layout/include" "${ROOT}/../shared/render" "${ROOT}/../shared/runtime" "${CJSON_DIR}")
target_link_libraries(ui_preview PRIVATE lvgl)
if(MSVC)
 target_compile_options(lvgl PRIVATE /utf-8)
 target_compile_options(ui_preview PRIVATE /utf-8 /UNDEBUG)
 target_sources(ui_preview PRIVATE "$<$<CONFIG:Debug>:${ROOT}/components/ui/home_data.c>")
 target_include_directories(ui_preview PRIVATE "${ROOT}/components/management/include" "${ROOT}/tests/management_host/stubs")
else()
 target_compile_options(ui_preview PRIVATE -UNDEBUG)
endif()

option(AQM_PREVIEW_STANDBY_ICON "Show standby debug indicator" ON)
if(AQM_PREVIEW_STANDBY_ICON)
 target_compile_definitions(ui_preview PRIVATE CONFIG_AQM_STANDBY_ICON=1)
endif()

# The cold-boot replay starts from the real quota worker and on-disk records,
# then uses the same home snapshot collector and renderer as the firmware.
add_subdirectory(../management_host management_host EXCLUDE_FROM_ALL)
target_sources(offline_tests PRIVATE ../management_host/cold_home_frame.c
 "${ROOT}/../shared/render/aqm_card.c"
 "${ROOT}/components/ui/home_data.c" "${ROOT}/components/ui/aqm_ui.c" "${ROOT}/components/ui/home_cards.c"
 "${ROOT}/components/ui/ui_font_10.c" "${ROOT}/components/ui/ui_font_12.c"
 "${ROOT}/components/ui/ui_font_14.c" "${ROOT}/components/ui/ui_font_18.c"
 "${ROOT}/components/ui/ui_font_24.c" "${ROOT}/components/ui/ui_font_40.c")
target_include_directories(offline_tests PRIVATE "${ROOT}/components/ui/include")
target_compile_definitions(offline_tests PRIVATE AQM_COLD_HOME_FRAME_TEST=1)
target_link_libraries(offline_tests PRIVATE lvgl)
