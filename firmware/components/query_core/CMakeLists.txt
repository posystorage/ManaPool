set(AQM_SHARED "${CMAKE_CURRENT_LIST_DIR}/../../../shared")
file(GLOB LUA_SRC "${AQM_SHARED}/vendor/lua/*.c")
list(FILTER LUA_SRC EXCLUDE REGEX "/(lua|luac|onelua)\\.c$")
idf_component_register(SRCS ${LUA_SRC} "${AQM_SHARED}/runtime/aqm_runtime.c" "${AQM_SHARED}/runtime/aqm_json.c" "${AQM_SHARED}/runtime/aqm_json_select.c"
 INCLUDE_DIRS "${AQM_SHARED}/runtime" "${AQM_SHARED}/vendor/lua" REQUIRES cjson
 PRIV_REQUIRES heap)

