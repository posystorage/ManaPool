idf_component_get_property(aqm_hid_tusb_dir espressif__tinyusb COMPONENT_DIR)
idf_component_get_property(aqm_hid_tusb_lib espressif__tinyusb COMPONENT_LIB)
set(aqm_hid_patch "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_tinyusb_hid.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${aqm_hid_patch}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_tinyusb.py")

function(aqm_overlay_tinyusb relative_source)
    get_filename_component(filename "${relative_source}" NAME)
    set(source "${aqm_hid_tusb_dir}/src/${relative_source}")
    set(output "${CMAKE_BINARY_DIR}/aqm_tinyusb/${filename}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    execute_process(COMMAND "${PYTHON}" -B "${aqm_hid_patch}"
        --source "${source}" --output "${output}" ${ARGN}
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Reviewed TinyUSB overlay could not be applied to ${relative_source}")
    endif()
    get_target_property(sources ${aqm_hid_tusb_lib} SOURCES)
    list(FIND sources "${source}" index)
    if(index EQUAL -1)
        message(FATAL_ERROR "TinyUSB source missing from component: ${relative_source}")
    endif()
    list(REMOVE_AT sources ${index})
    list(INSERT sources ${index} "${output}")
    set_property(TARGET ${aqm_hid_tusb_lib} PROPERTY SOURCES ${sources})
endfunction()

aqm_overlay_tinyusb(class/hid/hid_device.c)
aqm_overlay_tinyusb(device/usbd.c --control-length)
