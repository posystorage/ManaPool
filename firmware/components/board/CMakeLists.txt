idf_component_register(SRCS "board.c" "board_cpu.c" INCLUDE_DIRS "include"
 REQUIRES esp_pm esp_driver_gpio esp_hw_support esp_system esp_adc esp_timer efuse freertos)
