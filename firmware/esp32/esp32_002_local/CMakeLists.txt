cmake_minimum_required(VERSION 3.16)
set(SUPPORTED_TARGETS esp32s3)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32_002_local)

if(CONFIG_CAB_ETHERNET_ONLY AND CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS)
    include(tools/tls-resume/overlay.cmake)
endif()
