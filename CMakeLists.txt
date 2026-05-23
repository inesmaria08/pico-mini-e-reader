cmake_minimum_required(VERSION 3.13)

# Define "w" board to use cyw43_arch_xxx() function properly
if(PICO_BOARD)
    unset(PICO_BOARD)
endif()
if(PICO_PLATFORM STREQUAL rp2350)
    set(PICO_BOARD pico2_w)
else()
    set(PICO_BOARD pico_w)
endif()

if(NOT DEFINED ENV{PICO_SDK_PATH} AND DEFINED PICO_SDK_PATH)
    set(ENV{PICO_SDK_PATH} "${PICO_SDK_PATH}")
endif()

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILE_OBJECT "<CMAKE_ASM_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
set(PROJECT_NAME "rp_pico_sd_example" C CXX)
project(${PROJECT_NAME})
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_subdirectory(lib/pico_fatfs/ pico_fatfs)

add_executable(${PROJECT_NAME}
    main.cpp
    ili9341.c
)

# Workaround for USB Errata RP2040-E5
target_compile_definitions(${PROJECT_NAME} PUBLIC PICO_RP2040_USB_DEVICE_ENUMERATION_FIX=1)

pico_enable_stdio_usb(${PROJECT_NAME} 1)
pico_enable_stdio_uart(${PROJECT_NAME} 0)

target_link_libraries(${PROJECT_NAME}
    hardware_adc
    hardware_pwm
    hardware_uart 
    pico_stdlib
    pico_cyw43_arch_none   # If you use Pico W / Pico 2 W features down the line, switch this to pico_cyw43_arch_lwip_threadsafe_background
    pico_fatfs
)
pico_add_extra_outputs(${PROJECT_NAME})
