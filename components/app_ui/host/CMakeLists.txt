# SPDX-License-Identifier: Apache-2.0
# Native preview backend for the weather UI controller (gsp-sim).
#
# Compiles the portable controller plus the portable app_weather cores
# (pw_scheduler.c, pw_state.c) against sim_bridge. Device-only glue (Wi-Fi,
# NVS settings, the scheduler worker task) is stubbed with sample data in
# platform_pc.c; the shim/ directory provides the minimal esp_err.h,
# esp_log.h, esp_attr.h and FreeRTOS mutex headers the shared sources need
# off-target. Board/FreeRTOS/Iris device code stays out of this adapter.
cmake_minimum_required(VERSION 3.20)
project(weather_backend LANGUAGES C ASM)

if(NOT ESP_GSP_COMPONENT_DIR AND DEFINED ENV{ESP_GSP_COMPONENT_DIR})
    set(ESP_GSP_COMPONENT_DIR "$ENV{ESP_GSP_COMPONENT_DIR}")
endif()
if(NOT ESP_GSP_COMPONENT_DIR)
    foreach(candidate IN ITEMS
            "${CMAKE_CURRENT_LIST_DIR}/../../../managed_components/espressif__esp-gsp")
        get_filename_component(candidate "${candidate}" ABSOLUTE)
        if(EXISTS "${candidate}/tools/sim_bridge/CMakeLists.txt")
            set(ESP_GSP_COMPONENT_DIR "${candidate}")
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge/CMakeLists.txt")
    message(FATAL_ERROR
        "Install espressif/esp-gsp first, or set ESP_GSP_COMPONENT_DIR")
endif()

# The skyline frame and forecast icon blobs use the same embedded symbols as
# the firmware build (target_add_binary_data names them after the file's base
# name).
set(PW_FRAMES_BIN "${CMAKE_CURRENT_SOURCE_DIR}/../assets/skyline/frames.bin")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/frames_bin.S.in"
               "${CMAKE_CURRENT_BINARY_DIR}/frames_bin.S" @ONLY)
set(PW_ICONS_BIN "${CMAKE_CURRENT_SOURCE_DIR}/../assets/icons/icons.bin")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/icons_bin.S.in"
               "${CMAKE_CURRENT_BINARY_DIR}/icons_bin.S" @ONLY)

add_subdirectory("${ESP_GSP_COMPONENT_DIR}/tools/sim_bridge" sim_bridge)
gsp_add_backend(weather_backend
    SOURCES
        ../src/app_weather_ui.c
        ../../app_weather/src/pw_scheduler.c
        ../../app_weather/src/pw_state.c
        ../../app_weather/src/pw_time.c
        platform_pc.c
        "${CMAKE_CURRENT_BINARY_DIR}/frames_bin.S"
        "${CMAKE_CURRENT_BINARY_DIR}/icons_bin.S"
    INCLUDE_DIRECTORIES
        ../include
        ../src # pw_wifi_connect.h (device-only worker API; stubbed in platform_pc.c)
        ../../app_weather/include
        ../../app_network/include
        ../../app_settings/include
        "${CMAKE_CURRENT_SOURCE_DIR}/shim"
    SCENES ../ui/main.json)

# The Details sun arc uses cosf/sinf/lroundf; glibc needs an explicit -lm
# at link time (the firmware's newlib toolchain links it by default).
target_link_libraries(weather_backend PRIVATE m)
target_link_libraries(weather_backend_module PRIVATE m)
