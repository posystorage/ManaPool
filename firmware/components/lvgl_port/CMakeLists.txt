idf_component_register(
    SRCS "lvgl_port.c"
    INCLUDE_DIRS "include"
    REQUIRES ui_events board ui management power_control display_st7305 lvgl esp_timer esp_mm freertos
)
