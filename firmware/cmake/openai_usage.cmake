# Compile the same organization query into the firmware and its offline worker.
function(embed_openai_usage target)
    set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../shared/runtime/openai-usage.lua")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${script}")
    file(READ "${script}" lua_bytes HEX)
    string(REGEX REPLACE "(..)" "0x\\1," byte_list "${lua_bytes}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/openai_usage_script.h"
        CONTENT "static const char openai_usage_script[] = {@byte_list@0};\n" @ONLY)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()
