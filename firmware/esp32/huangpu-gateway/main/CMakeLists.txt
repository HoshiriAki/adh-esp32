set(gateway_sources "main.c" "modbus.c" "adh.c" "wifi_link.c" "https_transport.c" "modem.c" "journal.c"
    "cabinet_gateway.c" "erp_gateway.c" "gateway_transport.c")
if(CONFIG_CAB_CELLULAR_FALLBACK)
    list(APPEND gateway_sources "modem_tcp.c" "cellular_https.c")
endif()

idf_component_register(SRCS ${gateway_sources}
    INCLUDE_DIRS "." REQUIRES driver esp_timer esp_wifi esp_event esp_netif nvs_flash esp_http_client mbedtls json)
