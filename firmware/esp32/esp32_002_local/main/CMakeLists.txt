# ERP uses only the WSS worker. R0 polling is compiled by historical Host
# compatibility fixtures, never as a second implementation in the target image.
set(sources main.c serial_console.c config_store.c event_journal.c runtime_random.c
    wifi_link.c led_status.c hx118_host.c adh_local.c modbus_rtu.c
    ota_manager.c adh_isp.c wifi_provisioning.c provision_ap_key.c provision_portal.c provision_button.c
    erp_gateway.c erp_https.c erp_journal.c network_manager.c
    ml307_at.c ml307_socket.c ml307_tls.c telemetry.c ota_service.c ethernet_link.c
    r1_worker.c r1_link.c r1_wire.c r1_wss.c r1_transport.c r1_diagnostics.c)
set(requires console esp_driver_uart esp_driver_rmt esp_driver_gpio esp_event esp_netif esp_timer
    esp_wifi nvs_flash usb app_update spi_flash mbedtls esp-tls esp_http_client json
    esp_http_server bootloader_support tcp_transport lwip esp_eth esp_driver_spi)
# IDF discovers dependencies before sdkconfig is loaded. Declare native optional
# components here; driver code stays gated off. Recovery is a separate project.
set(embedded provisioning.html)
if(CONFIG_CAB_LOCAL_CONTROL_LAB)
    list(APPEND sources local_http.c local_http_policy.c)
    list(APPEND embedded local_control.html)
endif()
idf_component_register(SRCS ${sources} PRIV_REQUIRES ${requires} EMBED_TXTFILES ${embedded})

# Approved release trust is an audited public-key header stored outside the checkout.
# Never pass or embed a signing private key. A test-only image is not a field candidate.
set(ADH_OTA_RELEASE_HEADER "" CACHE FILEPATH "Approved OTA release policy header (public inputs only)")
if(CONFIG_CAB_ERP_GATEWAY AND NOT CONFIG_CAB_R1_OTA_TEST_BUILD AND
   "${ADH_OTA_RELEASE_HEADER}" STREQUAL "")
    message(FATAL_ERROR "R1 release build requires approved ADH_OTA_RELEASE_HEADER")
endif()
if(NOT "${ADH_OTA_RELEASE_HEADER}" STREQUAL "")
    if(NOT IS_ABSOLUTE "${ADH_OTA_RELEASE_HEADER}" OR NOT EXISTS "${ADH_OTA_RELEASE_HEADER}")
        message(FATAL_ERROR "OTA public policy must be an existing absolute header path")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OTA_RELEASE_POLICY_HEADER="${ADH_OTA_RELEASE_HEADER}")
endif()

# Optional device-local provisioning input. Pass a PRIVATE source path, never a
# password value on the command line or in tracked configuration. The resulting
# firmware, objects, archives and build directory are password-equivalent secrets.
set(ADH_SETUP_INITIAL_KEY_SOURCE "" CACHE FILEPATH "Private device-bound AP key initializer source")
if(NOT "${ADH_SETUP_INITIAL_KEY_SOURCE}" STREQUAL "")
    if(NOT IS_ABSOLUTE "${ADH_SETUP_INITIAL_KEY_SOURCE}" OR
       NOT EXISTS "${ADH_SETUP_INITIAL_KEY_SOURCE}")
        message(FATAL_ERROR "Private AP key initializer must be an existing absolute source path")
    endif()
    target_sources(${COMPONENT_LIB} PRIVATE "${ADH_SETUP_INITIAL_KEY_SOURCE}")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PROVISION_AP_KEY_EXTERNAL_INITIALIZER=1)
endif()
