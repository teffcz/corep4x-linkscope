idf_component_register(SRCS "app_main.cpp" "console.c" "eth_port.c" "packet_sender.c" "router.c" "wifi_ap.c" "wifi_host.c" "wifi_sta.c"
                       PRIV_REQUIRES console driver esp_eth esp_event esp_hosted esp_netif esp_system esp_timer esp_wifi esp_wifi_remote ip101_diag link_analysis lwip nvs_flash packet_gen router_core ui_view)
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
# esp_hosted 3.1.0 has an unused start_req() in eh_host_sta_fsm.c. It is upstream code we pin, so only that
# one warning is silenced, and only for its library.
if(TARGET eh_host_feat_wifi)
    target_compile_options(eh_host_feat_wifi PRIVATE -Wno-unused-function)
endif()
