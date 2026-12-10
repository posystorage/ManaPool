idf_component_register(
    SRCS "usb_device.c" "usb_hid.c"
    INCLUDE_DIRS "include"
    REQUIRES freertos
    PRIV_REQUIRES board esp_driver_gpio esp_hw_support esp_pm esp_timer esp_tinyusb ui_events
)
