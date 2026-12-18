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
# cmake version
cmake_minimum_required(VERSION 3.13)

# Target board: Pico 2 W (RP2350 + CYW43 WiFi). Set before importing the SDK.
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# Locate the Pico SDK, in order of preference:
#   1. -DPICO_SDK_PATH=... on the command line, or the PICO_SDK_PATH environment variable
#   2. The SDK installed by the VS Code Raspberry Pi Pico extension (~/.pico-sdk/sdk/<version>)
#   3. Download it from GitHub (pinned version, so both partners build against the same SDK)
set(PICO_SDK_VERSION_WANTED 2.3.1)
if (NOT PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
    if (EXISTS "$ENV{HOME}/.pico-sdk/sdk/${PICO_SDK_VERSION_WANTED}/pico_sdk_init.cmake")
        set(PICO_SDK_PATH "$ENV{HOME}/.pico-sdk/sdk/${PICO_SDK_VERSION_WANTED}")
    else ()
        set(PICO_SDK_FETCH_FROM_GIT ON)
        set(PICO_SDK_FETCH_FROM_GIT_TAG ${PICO_SDK_VERSION_WANTED})
    endif ()
endif ()

# Prefer the ARM toolchain installed by the VS Code Pico extension. (Homebrew's
# arm-none-eabi-gcc ships without newlib, so it can't link -lc / -lg.)
set(PICO_TOOLCHAIN_VERSION_WANTED 15_2_Rel1)
if (NOT PICO_TOOLCHAIN_PATH AND NOT DEFINED ENV{PICO_TOOLCHAIN_PATH}
        AND EXISTS "$ENV{HOME}/.pico-sdk/toolchain/${PICO_TOOLCHAIN_VERSION_WANTED}/bin")
    set(PICO_TOOLCHAIN_PATH "$ENV{HOME}/.pico-sdk/toolchain/${PICO_TOOLCHAIN_VERSION_WANTED}")
endif ()

# include the sdk import file, shared at the repo root
include(${CMAKE_CURRENT_LIST_DIR}/../../pico_sdk_import.cmake)

# The Pico VS Code extension uses this name to choose build/<name>.elf for Run.
# Keep the default project name aligned with the VGA application.
project(adsb_vga C CXX ASM)

# initialize the sdk
pico_sdk_init()

add_executable(picow_udp_beacon_background)

target_sources(picow_udp_beacon_background PRIVATE picow_udp_beacon.c dhcpserver/dhcpserver.c)

target_include_directories(picow_udp_beacon_background PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
        ${CMAKE_CURRENT_LIST_DIR}/dhcpserver
        )
pico_enable_stdio_uart(picow_udp_beacon_background 1)
pico_enable_stdio_usb(picow_udp_beacon_background 1)
target_link_libraries(picow_udp_beacon_background
        pico_cyw43_arch_lwip_threadsafe_background
        pico_stdlib pico_bootsel_via_double_reset hardware_sync pico_sync
        )

pico_add_extra_outputs(picow_udp_beacon_background)

# VGA radar is an additional application; the original UDP beacon is retained.
# Configure a fresh build directory with -DPICO_BOARD=pico2_w.
if(PICO_BOARD STREQUAL "pico2_w")
    set(ADSB_RECEIVER_LAT "42.4439" CACHE STRING "Receiver latitude in degrees")
    set(ADSB_RECEIVER_LON "-76.5031" CACHE STRING "Receiver longitude in degrees")
    set(ADSB_RANGE_MI "100.0" CACHE STRING "Radar radius in statute miles")
    set(VGA_DIR ${CMAKE_CURRENT_LIST_DIR}/../../VGA)
    set(VOICE_ASSET_FILE ${CMAKE_CURRENT_LIST_DIR}/adsb_vga/voice_assets/speech.u8)
    configure_file(adsb_vga/voice_assets/voice_samples_S.in
        ${CMAKE_CURRENT_BINARY_DIR}/voice_samples.S @ONLY)
    set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/voice_samples.S
        PROPERTIES OBJECT_DEPENDS ${VOICE_ASSET_FILE})
    add_executable(adsb_vga
        adsb_vga/adsb_vga_main.c
        adsb_vga/adsb_decoder.c
        adsb_vga/adsb_map.c
        adsb_vga/adsb_basemap.c
        adsb_vga/adsb_controls.c
        adsb_vga/adsb_announcer.c
        adsb_vga/adsb_voice.c
        adsb_vga/voice_phrase.c
        ${CMAKE_CURRENT_BINARY_DIR}/voice_samples.S
        dhcpserver/dhcpserver.c
        ${VGA_DIR}/vga16_graphics_v3.c)
    target_include_directories(adsb_vga PRIVATE
        ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/dhcpserver
        ${CMAKE_CURRENT_LIST_DIR}/adsb_vga ${VGA_DIR})
    target_compile_definitions(adsb_vga PRIVATE
        VGA_MANUAL_PRESENT=1
        PICO_STACK_SIZE=0x1000
        PICO_CORE1_STACK_SIZE=0x1000
        ADSB_RECEIVER_LAT=${ADSB_RECEIVER_LAT}
        ADSB_RECEIVER_LON=${ADSB_RECEIVER_LON}
        ADSB_RANGE_MI=${ADSB_RANGE_MI})
    target_compile_options(adsb_vga PRIVATE -Wall -Wextra)
    pico_generate_pio_header(adsb_vga ${VGA_DIR}/hsync.pio)
    pico_generate_pio_header(adsb_vga ${VGA_DIR}/vsync.pio)
    pico_generate_pio_header(adsb_vga ${VGA_DIR}/rgb.pio)
    target_link_libraries(adsb_vga PRIVATE
        pico_stdlib pico_cyw43_arch_lwip_threadsafe_background
        pico_bootsel_via_double_reset hardware_clocks hardware_pio hardware_dma
        hardware_sync hardware_spi hardware_adc pico_multicore pico_sync m)
    pico_enable_stdio_uart(adsb_vga 0)
    pico_enable_stdio_usb(adsb_vga 1)
    pico_add_extra_outputs(adsb_vga)
endif()
