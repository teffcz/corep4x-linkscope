idf_component_register(SRCS "app_main.cpp" "console.c" "eth_port.c" "packet_sender.c" "router.c"
                       PRIV_REQUIRES console esp_eth esp_event esp_netif esp_system esp_timer ip101_diag link_analysis lwip nvs_flash packet_gen router_core ui_view)
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
