idf_component_get_property(aqm_lvgl_i1_dir lvgl__lvgl COMPONENT_DIR)
idf_component_get_property(aqm_lvgl_i1_lib lvgl__lvgl COMPONENT_LIB)

set(aqm_lvgl_i1_source "${aqm_lvgl_i1_dir}/src/draw/sw/blend/lv_draw_sw_blend_to_i1.c")
set(aqm_lvgl_i1_header "${CMAKE_CURRENT_LIST_DIR}/../components/lvgl_port/lvgl_i1_fill.h")
get_target_property(aqm_lvgl_i1_sources ${aqm_lvgl_i1_lib} SOURCES)
if(NOT aqm_lvgl_i1_source IN_LIST aqm_lvgl_i1_sources)
    message(FATAL_ERROR "LVGL I1 blend source is missing from the component")
endif()

# Enable LVGL's custom blend hook for the I1 software renderer only.
set_property(SOURCE "${aqm_lvgl_i1_source}" TARGET_DIRECTORY ${aqm_lvgl_i1_lib}
    APPEND PROPERTY COMPILE_DEFINITIONS
    LV_USE_DRAW_SW_ASM=LV_DRAW_SW_ASM_CUSTOM
    "LV_DRAW_SW_ASM_CUSTOM_INCLUDE=\"${aqm_lvgl_i1_header}\"")
