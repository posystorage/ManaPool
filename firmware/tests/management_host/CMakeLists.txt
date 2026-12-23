cmake_minimum_required(VERSION 3.20)
project(aqm_management_tests C)
set(CMAKE_C_STANDARD 11)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
get_filename_component(SHARED "${ROOT}/../shared" ABSOLUTE)
set(AQM_MANAGED_COMPONENTS_DIR "${ROOT}/managed_components" CACHE PATH "ESP-IDF managed components")
set(CJSON_DIR "${AQM_MANAGED_COMPONENTS_DIR}/espressif__cjson/cJSON")
add_executable(management_tests test.c ota_stub.c nvs_stub.c
 "${ROOT}/components/management/device_proxy.c"
 "${ROOT}/components/management/security.c"
 "${ROOT}/components/management/query_evidence.c"
 "${ROOT}/components/card_layout/card_layout.c"
 "${CJSON_DIR}/cJSON.c")
target_include_directories(management_tests PRIVATE stubs "${SHARED}/runtime" "${SHARED}/render" "${ROOT}/components/ota_service/include"
 "${ROOT}/components/board/include"
 "${ROOT}/components/management/include" "${ROOT}/components/card_layout/include"
 "${ROOT}/components/network/include" "${ROOT}/components/device_storage/include"
 "${ROOT}/components/usb_device/include" "${CJSON_DIR}")
target_compile_definitions(management_tests PRIVATE _CRT_SECURE_NO_WARNINGS AQM_STORAGE_TEST=1)
if(MSVC)
 target_link_libraries(management_tests PRIVATE bcrypt ws2_32)
 target_compile_options(management_tests PRIVATE /utf-8 /UNDEBUG)
endif()

file(GLOB OFFLINE_LUA "${SHARED}/vendor/lua/*.c")
list(FILTER OFFLINE_LUA EXCLUDE REGEX "/(lua|luac|onelua)\\.c$")
add_executable(offline_tests offline_test.c ota_stub.c nvs_stub.c ${OFFLINE_LUA}
 "${ROOT}/components/management/device_proxy.c"
 "${SHARED}/runtime/aqm_runtime.c" "${SHARED}/runtime/aqm_json.c" "${SHARED}/runtime/aqm_json_select.c"
 "${ROOT}/components/management/security.c" "${ROOT}/components/management/query_evidence.c"
 "${ROOT}/components/card_layout/card_layout.c" "${CJSON_DIR}/cJSON.c")
include("${ROOT}/cmake/openai_usage.cmake")
embed_openai_usage(offline_tests)
target_include_directories(offline_tests PRIVATE stubs "${ROOT}/components/ota_service/include" "${SHARED}/runtime" "${SHARED}/render" "${SHARED}/vendor/lua"
 "${ROOT}/components/board/include"
 "${ROOT}/components/management/include" "${ROOT}/components/card_layout/include"
 "${ROOT}/components/network/include" "${ROOT}/components/usb_device/include" "${CJSON_DIR}")
target_include_directories(offline_tests PRIVATE "${ROOT}/components/device_storage/include")
target_compile_definitions(offline_tests PRIVATE _CRT_SECURE_NO_WARNINGS AQM_STORAGE_TEST=1
 "AQM_ANTIGRAVITY_SCRIPT=\"${ROOT}/../desktop/providers/antigravity.lua\"")
if(MSVC)
 target_link_libraries(offline_tests PRIVATE bcrypt ws2_32)
 target_compile_options(offline_tests PRIVATE /utf-8 /UNDEBUG /experimental:c11atomics)
endif()
add_executable(capture_tests capture_test.c "${ROOT}/components/management/card_capture.c"
 "${CJSON_DIR}/cJSON.c")
target_include_directories(capture_tests PRIVATE stubs "${ROOT}/components/management/include" "${SHARED}/render"
 "${ROOT}/components/card_layout/include" "${ROOT}/components/usb_device/include"
 "${CJSON_DIR}")
if(MSVC)
 target_compile_options(capture_tests PRIVATE /utf-8 /UNDEBUG)
endif()

