idf_component_register(SRCS "audio.c" "audio_waveform.c" INCLUDE_DIRS "include"
 REQUIRES board esp_driver_i2s esp_mm freertos esp_timer)
