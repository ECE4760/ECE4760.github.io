# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board type")
include(pico_sdk_import.cmake)

project(pwm_combined_with_bottle_ui C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(pwm_combined_with_bottle_ui bottle_ui.c ds18b20.c)

target_link_libraries(pwm_combined_with_bottle_ui
    pico_stdlib
    hardware_spi
    hardware_pwm
    pico_bootsel_via_double_reset
)

# Use USB serial so GP0 and GP1 are available for the VNH5019.
pico_enable_stdio_uart(pwm_combined_with_bottle_ui 0)
pico_enable_stdio_usb(pwm_combined_with_bottle_ui 1)

pico_add_extra_outputs(pwm_combined_with_bottle_ui)
