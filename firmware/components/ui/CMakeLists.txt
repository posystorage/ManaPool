idf_component_register(SRCS "ui.c" "touch_sleep.c" "touch_upgrade.c" "aqm_ui.c" "home_cards.c" "home_data.c" "ui_font_10.c" "ui_fonts.c"
 "../../../shared/render/aqm_card.c" INCLUDE_DIRS "include" "../../../shared/render"
 REQUIRES ui_events resources ota_service management card_layout network i2c_bus audio power_control lvgl board input touch_cst836u display_st7305 device_storage usb_device freertos esp_timer esp_system esp_app_format
 PRIV_REQUIRES esp_wifi spi_flash app_update nvs_flash esp_pm mbedtls)
