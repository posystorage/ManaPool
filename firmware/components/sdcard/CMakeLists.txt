idf_component_register(
    SRCS "sdcard.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES fatfs esp_driver_sdmmc sdmmc board
)
