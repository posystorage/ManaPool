idf_component_register(SRCS "management.c" "management_json.c" "management_record_store.c"
 "management_credential.c" "management_cache.c" "wifi_management.c" "security.c"
 "query_service.c" "query_tls.c" "query_proxy_transport.c" "device_proxy.c" "query_evidence.c"
 "lan_service.c" "card_capture.c" "desktop_session.c" INCLUDE_DIRS "include"
 REQUIRES fatfs ota_service card_layout cjson device_storage usb_device esp_hw_support esp_timer esp_app_format query_core network esp_http_client esp_http_server mbedtls nvs_flash lwip bootloader_support
 PRIV_REQUIRES esp-tls tcp_transport display_st7305 touch_cst836u board esp_pm esp_wifi ui_events)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/openai_usage.cmake")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_mbedtls_handshake")
embed_openai_usage(${COMPONENT_LIB})

