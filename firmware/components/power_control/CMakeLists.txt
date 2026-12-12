idf_component_register(SRCS "power_control.c" "battery_guard.c" INCLUDE_DIRS "include"
 REQUIRES ota_service management network board audio touch_cst836u i2c_bus display_st7305 device_storage usb_device freertos esp_timer ui_events)
