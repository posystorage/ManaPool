idf_component_register(SRCS "network.c" "network_portal.c" "network_store.c" INCLUDE_DIRS "include"
 REQUIRES board fatfs ota_service esp_wifi esp_event esp_netif esp_http_server nvs_flash esp_timer esp_system device_storage freertos lwip
 PRIV_REQUIRES ui_events esp_hw_support soc
 EMBED_TXTFILES "portal.html")
