idf_component_register(SRCS "i2c_bus.c" "cst_program.c" INCLUDE_DIRS "include"
 REQUIRES board esp_driver_i2c esp_timer freertos)
