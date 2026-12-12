idf_component_register(SRCS "app_main.c" INCLUDE_DIRS "."
 REQUIRES ota_service resources management network board input i2c_bus audio display_st7305 lvgl_port usb_device device_storage touch_cst836u ui
 PRIV_REQUIRES cjson power_control)
