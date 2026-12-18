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

# cmake version
cmake_minimum_required(VERSION 3.13)

# include the sdk.cmake file
include(pico_sdk_import.cmake)

# give the project a name (anything you want)
project(Audio_VGA C CXX ASM)

# initialize the sdk
pico_sdk_init()

add_executable(Audio_VGA)

add_compile_options(-Ofast)

#Added in for VGA support from Lab 3
# must match with pio filename and executable name from above
pico_generate_pio_header(Audio_VGA ${CMAKE_CURRENT_LIST_DIR}/VGA_Display/hsync.pio)
pico_generate_pio_header(Audio_VGA ${CMAKE_CURRENT_LIST_DIR}/VGA_Display/vsync.pio)
pico_generate_pio_header(Audio_VGA ${CMAKE_CURRENT_LIST_DIR}/VGA_Display/rgb.pio)

target_sources(Audio_VGA PRIVATE audio_vga.c VGA_Display/vga16_graphics_v3.c) #Name the files to run concurrently upon BOOTSEL

target_link_libraries(  Audio_VGA
                        pico_stdlib
                        pico_multicore
                        pico_bootsel_via_double_reset
                        hardware_pio
                        hardware_dma
                        hardware_sync
                        hardware_spi
                        hardware_clocks
                        hardware_adc
                        hardware_timer
                        pico_divider #This and below from VGA Lab 3 (minus the repeats)
                        pico_sync
                        hardware_irq
                        hardware_pll
                        hardware_vreg
                        pico_rand)

pico_add_extra_outputs(Audio_VGA)