# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.0)
set(toolchainVersion 13_2_Rel1)
set(picotoolVersion 2.3.0)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico2 CACHE STRING "Board type")

cmake_minimum_required(VERSION 3.12)

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(final_osc C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_executable(final_osc)

add_compile_options(-Ofast)

# must match with pio filename and executable name from above
pico_generate_pio_header(final_osc ${CMAKE_CURRENT_LIST_DIR}/VGA/hsync.pio)
pico_generate_pio_header(final_osc ${CMAKE_CURRENT_LIST_DIR}/VGA/vsync.pio)
pico_generate_pio_header(final_osc ${CMAKE_CURRENT_LIST_DIR}/VGA/rgb.pio)

# must match with executable name and source file names
target_sources(final_osc PRIVATE osc.c VGA/vga16_graphics_v3.c)

# pull in common dependencies
target_link_libraries(
    final_osc
    PRIVATE
    pico_stdlib 
    pico_sync
    hardware_sync
    hardware_clocks
    hardware_vreg
    hardware_adc
    hardware_spi
    pico_bootsel_via_double_reset
    hardware_timer
    hardware_irq
    pico_multicore
    hardware_pio
    hardware_dma
    hardware_pwm
    )

# create map/bin/hex file etc.
pico_add_extra_outputs(final_osc)
