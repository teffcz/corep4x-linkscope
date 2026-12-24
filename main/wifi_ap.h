#pragma once
/* The Wi-Fi access point on the ESP32-C6 module (SDIO slot 1), through esp_hosted and esp_wifi_remote. The
 * module is started only from wifi_ap_init(); nothing here runs in tester mode. */
#include <stdbool.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Brings up the host side of the module and configures the access point. Blocks while the module starts, up to
 * several seconds; no network is up yet. The password must be 8 to 63 characters: the network is never open.
 * On success *netif is the access point's netif, with its default address still unset. */
esp_err_t wifi_ap_init(const char *ssid, const char *password, esp_netif_t **netif);

/* Starts the access point. Returns once its netif is up, or ESP_ERR_TIMEOUT after 5 s with the access point
 * stopped again. The address and DHCP server must be set before this call. May be called again after
 * wifi_ap_stop(), for example after a subnet change. */
esp_err_t wifi_ap_start(void);

/* Stops the access point and waits until its netif is down. The module stays initialised. */
void wifi_ap_stop(void);

/* Stations joined to the access point, in *count; 0 while it is stopped. Asks the module, so it fails when the
 * module does not answer. */
esp_err_t wifi_ap_clients(unsigned *count);

#ifdef __cplusplus
}
#endif
