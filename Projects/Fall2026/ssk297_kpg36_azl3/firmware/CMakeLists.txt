# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.0)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.0)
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
project(TEST_SENSORS C CXX ASM)

# Set C and C++ standards
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# initialize the sdk
pico_sdk_init()

add_executable(test_sensors)

# must match with executable name and source file names
target_sources(test_sensors PRIVATE
    test_sensors.c
    mpu6050.c
    MAX30105.cpp
    Wire.cpp
    ppg_bridge.cpp
    core1.c
    predictive.c
)

target_include_directories(test_sensors PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# Add pico_multicore which is required for multicore functionality
target_link_libraries(test_sensors 
                        pico_stdlib 
                        pico_stdio_uart
                        pico_multicore 
                        pico_bootsel_via_double_reset 
                        pico_time
                        hardware_dma 
                        hardware_adc 
                        hardware_clocks 
                        hardware_sync 
                        hardware_pio 
                        hardware_i2c 
                        hardware_pwm 
                        hardware_irq
                        m
                        )

# create map/bin/hex file etc.
pico_add_extra_outputs(test_sensors)
