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
set(PICO_BOARD pico2 CACHE STRING "Board type")

cmake_minimum_required(VERSION 3.13)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(pico_sdk_import.cmake)

project(final_project C CXX ASM)

pico_sdk_init()

add_executable(final_project final_project.c)

target_link_libraries(final_project
                      pico_stdlib
                      pico_multicore
                      pico_sync
                      pico_bootsel_via_double_reset
                      hardware_spi
                      hardware_adc
                      hardware_dma
                      hardware_timer
                      hardware_irq)

# Serial on UART0 (GPIO 0/1), as the protothreads serial macros expect
pico_enable_stdio_uart(final_project 1)
pico_enable_stdio_usb(final_project 0)

pico_add_extra_outputs(final_project)
