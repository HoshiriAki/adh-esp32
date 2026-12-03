set(sources main.c)
if(CONFIG_CAB_LOCAL_CONTROL_LAB)
    list(APPEND sources wifi_link.c led_status.c hx118_host.c adh_local.c modbus_rtu.c
         local_http.c local_http_policy.c)
    idf_component_register(SRCS ${sources}
                           PRIV_REQUIRES esp_driver_rmt esp_event esp_http_server esp_netif
                                         esp_timer esp_wifi nvs_flash usb
                           EMBED_TXTFILES local_control.html)
else()
    idf_component_register(SRCS ${sources})
endif()
