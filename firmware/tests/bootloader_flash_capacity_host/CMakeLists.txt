cmake_minimum_required(VERSION 3.20)
project(aqm_bootloader_flash_capacity_tests C)

enable_testing()
add_executable(bootloader_flash_capacity_tests
    test.c
    "../../bootloader_components/aqm_flash_capacity/flash_capacity.c")
set_target_properties(bootloader_flash_capacity_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_include_directories(bootloader_flash_capacity_tests PRIVATE stubs)
if(MSVC)
    target_compile_options(bootloader_flash_capacity_tests PRIVATE /UNDEBUG)
else()
    target_compile_options(bootloader_flash_capacity_tests PRIVATE -UNDEBUG)
endif()
add_test(NAME bootloader_flash_capacity COMMAND bootloader_flash_capacity_tests)
