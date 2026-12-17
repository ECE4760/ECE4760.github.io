# Generated with ChatGPT for DrumPad. See Section 4.8.
# Offline build configuration adapted from the team's VS Code project.
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico2 CACHE STRING "Board type")
include("$ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake")
project(Audio_Timer_Interrupt_DDS C CXX ASM)
pico_sdk_init()
add_executable(Audio_Timer_Interrupt_DDS final_project.c)
target_link_libraries(Audio_Timer_Interrupt_DDS pico_stdlib pico_bootsel_via_double_reset hardware_spi hardware_timer hardware_irq hardware_i2c hardware_adc hardware_sync)
pico_add_extra_outputs(Audio_Timer_Interrupt_DDS)
