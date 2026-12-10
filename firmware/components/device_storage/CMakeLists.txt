idf_component_register(SRCS "device_storage.c" "config_volume.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES board esp_partition esp_timer fatfs freertos nvs_flash sdcard spi_flash ui_events wear_levelling
)
