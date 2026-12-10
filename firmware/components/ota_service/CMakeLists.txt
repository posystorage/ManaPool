idf_component_register(SRCS "ota_service.c" "ota_hid.c" INCLUDE_DIRS "include"
 REQUIRES nvs_flash cjson app_update esp_timer esp_hw_support mbedtls bootloader_support
 PRIV_REQUIRES esp_rom display_st7305 ui_events usb_device)

set(MANAPOOL_OTA_PUBLIC_KEY_FILE "" CACHE FILEPATH "Uncompressed P-256 publisher public key, in SEC1 hex format")
set(MANAPOOL_OTA_PUBLIC_KEY_HEX "")
if(MANAPOOL_OTA_PUBLIC_KEY_FILE)
    get_filename_component(manapool_ota_public_key "${MANAPOOL_OTA_PUBLIC_KEY_FILE}" ABSOLUTE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manapool_ota_public_key}")
    file(READ "${manapool_ota_public_key}" MANAPOOL_OTA_PUBLIC_KEY_HEX)
    string(STRIP "${MANAPOOL_OTA_PUBLIC_KEY_HEX}" MANAPOOL_OTA_PUBLIC_KEY_HEX)
    string(TOLOWER "${MANAPOOL_OTA_PUBLIC_KEY_HEX}" MANAPOOL_OTA_PUBLIC_KEY_HEX)
    string(LENGTH "${MANAPOOL_OTA_PUBLIC_KEY_HEX}" manapool_ota_key_length)
    if(NOT manapool_ota_key_length EQUAL 130 OR NOT MANAPOOL_OTA_PUBLIC_KEY_HEX MATCHES "^04[0-9a-f]+$")
        message(FATAL_ERROR "MANAPOOL_OTA_PUBLIC_KEY_FILE must contain one 65-byte uncompressed P-256 public key in hex")
    endif()
endif()
configure_file(ota_public_key.h.in ota_public_key.h @ONLY)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
