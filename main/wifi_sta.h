#pragma once
/* The Wi-Fi station on the ESP32-C6 module, through esp_hosted and esp_wifi_remote: the upstream when the router
 * takes its upstream from a Wi-Fi network. Nothing here runs in tester mode. Scan, connect and disconnect are for the
 * router task only; the event handlers run on the event task. */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "router_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the module (wifi_host_start), then the station netif and Wi-Fi in station mode. Blocks while the module
 * starts. On success *netif is the station's netif, the default netif once the router sets it. No network is joined. */
esp_err_t wifi_sta_init(esp_netif_t **netif);

/* Scans for networks and blocks for a few seconds. Writes at most max entries to out, strongest first, one per name;
 * networks with no name are left out. Count is 0 when nothing is found or the scan fails. */
esp_err_t wifi_sta_scan(router_net_t *out, unsigned max, unsigned *count);

/* Joins a network: disconnects from any earlier one first and waits for that to finish. password "" for an open
 * network. The result comes later: wifi_sta_joined() once it has an address, wifi_sta_take_failure() if it did not. */
esp_err_t wifi_sta_connect(const char *ssid, const char *password);

/* Drops the current link, if any. */
void wifi_sta_disconnect(void);

/* True when the station is associated and has an address. Clears when the link goes down or a new join starts. */
bool wifi_sta_joined(void);

/* True when the station is associated with an access point, whether or not it has an address yet. */
bool wifi_sta_associated(void);

/* The reason a connect attempt failed, since the last call: ROUTER_FAIL_PASSWORD for a wrong password or a rejected
 * handshake, ROUTER_FAIL_NOT_FOUND when no network answers. Our own disconnect is not a failure. Cleared by the call. */
router_join_fail_t wifi_sta_take_failure(void);

/* Signal strength of the current link, in dBm. Fails while not joined. */
esp_err_t wifi_sta_signal(int8_t *rssi);

#ifdef __cplusplus
}
#endif
