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

# Shared files live in the parent final_project folder
include(${CMAKE_CURRENT_LIST_DIR}/../pico_sdk_import.cmake)

project(transmitter C CXX ASM)

pico_sdk_init()

add_executable(transmitter transmitter.c)
target_include_directories(transmitter PRIVATE ${CMAKE_CURRENT_LIST_DIR}/..)   # pt_cornell_rp2040_v1_4.h

target_link_libraries(transmitter
                      pico_stdlib
                      pico_multicore
                      pico_sync
                      pico_bootsel_via_double_reset
                      hardware_spi
                      hardware_timer
                      hardware_irq)

# Serial on UART0 (GPIO 0/1), as the protothreads serial macros expect
pico_enable_stdio_uart(transmitter 1)
pico_enable_stdio_usb(transmitter 0)

pico_add_extra_outputs(transmitter)
