#pragma once
/* Host side of the ESP32-C6 Wi-Fi module (SDIO slot 1): the reset pulse, the SDIO link and the bring-up handshake.
 * Shared by the access point and the station, which are never both used in one boot. */
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the host side. Blocks while the module starts, up to several seconds. Fails if the module does not answer;
 * it does not restart the board (see sdkconfig.defaults). Call once per boot, before wifi_ap_init or wifi_sta_init. */
esp_err_t wifi_host_start(void);

#ifdef __cplusplus
}
#endif
