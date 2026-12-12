idf_component_register(SRCS "display_st7305.c" INCLUDE_DIRS "include"
 REQUIRES esp_driver_gpio esp_driver_spi esp_mm freertos esp_timer PRIV_REQUIRES board esp_pm)
