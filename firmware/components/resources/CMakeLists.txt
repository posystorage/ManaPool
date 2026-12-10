set(resource_output "${CMAKE_BINARY_DIR}/resources")
file(MAKE_DIRECTORY "${resource_output}")
execute_process(COMMAND "${PYTHON}" "${PROJECT_DIR}/tools/build_resources.py"
    --root "${PROJECT_DIR}" --output "${resource_output}"
    RESULT_VARIABLE resource_result)
if(NOT resource_result EQUAL 0)
    message(FATAL_ERROR "Shared resource image generation failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PROJECT_DIR}/tools/build_resources.py"
    "${PROJECT_DIR}/components/ui/ui_font_12.c"
    "${PROJECT_DIR}/components/ui/ui_font_14.c"
    "${PROJECT_DIR}/components/ui/ui_font_18.c"
    "${PROJECT_DIR}/components/ui/ui_font_24.c"
    "${PROJECT_DIR}/components/ui/ui_font_40.c")
idf_component_register(SRCS "aqm_resources.c" INCLUDE_DIRS "include" "${resource_output}"
    REQUIRES esp_partition mbedtls)
