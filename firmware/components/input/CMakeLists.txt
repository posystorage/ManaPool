idf_component_register(
    SRCS "input.c"
    INCLUDE_DIRS "include"
    REQUIRES board esp_driver_gpio freertos ui_events
)
