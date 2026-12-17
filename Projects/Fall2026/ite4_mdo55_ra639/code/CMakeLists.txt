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
# ====================== PICOCONSOLE: ONE SYSTEM, FOUR PROGRAMS ===================================
# building this project makes four .uf2 files in the build folder, one for each Pico 2 W:
#   console.uf2           -> the hub (plugged into the laptop's USB)
#   bowling_complete.uf2  -> the bowling controller (IMU)
#   guitar_colors.uf2     -> the Guitar Zero / Color Recall controller (5 buttons)
#   pad.uf2               -> the multiplayer controller (3 buttons)
cmake_minimum_required(VERSION 3.13)

# C and C++ standards
set(CMAKE_C_STANDARD 11)

# C++ standard (the SDK has a little C++)
set(CMAKE_CXX_STANDARD 17)

# export compile commands so VS Code's IntelliSense finds the headers
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ====================== VS CODE PICO EXTENSION BLOCK ===================================
# "Import Project" in the Raspberry Pi Pico extension adds its "DO NOT EDIT" block right here.
# (or copy that block from the top of a project that already works, e.g. Keypad's CMakeLists.txt)

# every board in this project is a Pico 2 W (all four use Wi-Fi)
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# bring in the Pico SDK (must come before project())
include(pico_sdk_import.cmake)

# the project name VS Code shows
project(PicoConsole C CXX ASM)

# set up the SDK
pico_sdk_init()

# ====================== SHARED SETTINGS ===================================
# lwipopts.h (network settings) and controller_link.h (controller ↔ hub link) live in this top folder
set(SHARED_DIR ${CMAKE_CURRENT_LIST_DIR})

# the same finishing steps for every program: shared headers, USB serial for printf, and a .uf2 file
function(pico_console_program name)
    # the shared headers
    target_include_directories(${name} PRIVATE ${SHARED_DIR})

    # printf goes over USB (useful for debugging any board)
    pico_enable_stdio_usb(${name} 1)

    # not over the UART pins
    pico_enable_stdio_uart(${name} 0)

    # make name.uf2 (plus .bin / .hex / .dis)
    pico_add_extra_outputs(${name})
endfunction()

# ====================== 1. HUB (console) ===================================
# the console: Wi-Fi network, home screen, kart / brawl, TV page
add_executable(console console/console.c)

# basics, random numbers, Wi-Fi + lwIP
target_link_libraries(console pico_stdlib pico_rand pico_cyw43_arch_lwip_threadsafe_background)

# shared steps
pico_console_program(console)

# ====================== 2. BOWLING CONTROLLER ===================================
# PicoBowl: IMU, physics on core 1, its own page, plus the link to the hub
add_executable(bowling_complete controller_bowling/bowling_complete.c)

# basics, I2C (IMU), ADC (thumbstick), second core, Wi-Fi + lwIP
target_link_libraries(bowling_complete pico_stdlib hardware_i2c hardware_adc pico_multicore pico_cyw43_arch_lwip_threadsafe_background)

# shared steps
pico_console_program(bowling_complete)

# ====================== 3. GUITAR ZERO / COLOR RECALL CONTROLLER ===================================
# the 5-button games (Guitar Zero's songs come from songs.h, next to the .c file), their pages, plus the link to the hub
add_executable(guitar_colors controller_guitar/guitar_z_colors.c)

# basics, ADC (thumbstick), random numbers, Wi-Fi + lwIP
target_link_libraries(guitar_colors pico_stdlib hardware_adc pico_rand pico_cyw43_arch_lwip_threadsafe_background)

# shared steps
pico_console_program(guitar_colors)

# ====================== 4. MULTIPLAYER CONTROLLER ===================================
# thumbstick + 3 buttons, sends them to the hub
add_executable(pad controller_stick/pad.c)

# basics, ADC (thumbstick), Wi-Fi + lwIP
target_link_libraries(pad pico_stdlib hardware_adc pico_cyw43_arch_lwip_threadsafe_background)

# shared steps
pico_console_program(pad)