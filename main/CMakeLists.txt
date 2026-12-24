idf_component_register(SRCS "app_main.cpp" "console.c" "eth_port.c"
                       PRIV_REQUIRES console esp_eth esp_event esp_netif esp_timer ip101_diag link_analysis nvs_flash ui_view)
