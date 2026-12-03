# Shared candidate verification reuses the existing protocol/transport modules.
# Compiling them does NOT activate ERP/cellular; main retains its feature gates.
set(sources main.c serial_console.c config_store.c event_journal.c runtime_random.c
    wifi_link.c led_status.c hx118_host.c adh_local.c modbus_rtu.c
    ota_manager.c adh_isp.c wifi_provisioning.c provision_portal.c provision_button.c
    erp_worker.c erp_gateway.c erp_https.c erp_journal.c network_manager.c
    server_session.c ml307_at.c ml307_socket.c ml307_tls.c telemetry.c ota_service.c)
set(requires console esp_driver_uart esp_driver_rmt esp_driver_gpio esp_event esp_netif esp_timer
    esp_wifi nvs_flash usb app_update spi_flash mbedtls esp-tls esp_http_client json
    esp_http_server bootloader_support tcp_transport lwip)
set(embedded provisioning.html)
if(CONFIG_CAB_LOCAL_CONTROL_LAB)
    list(APPEND sources local_http.c local_http_policy.c)
    list(APPEND embedded local_control.html)
endif()
idf_component_register(SRCS ${sources} PRIV_REQUIRES ${requires} EMBED_TXTFILES ${embedded})
