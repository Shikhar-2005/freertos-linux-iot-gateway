# ESP32 #1 - "bridge": UART <-> Wi-Fi/MQTT, plus ESP-NOW link to the remote.
cmake_minimum_required(VERSION 3.16)

# Wi-Fi name/password go in sdkconfig.local.defaults (kept out of git), layered on top.
set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.local.defaults")
    list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.local.defaults")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lin-bridge)
