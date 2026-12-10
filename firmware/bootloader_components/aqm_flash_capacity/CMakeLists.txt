idf_component_register(
    SRCS "flash_capacity.c"
    PRIV_REQUIRES bootloader_support esp_rom log spi_flash
)
