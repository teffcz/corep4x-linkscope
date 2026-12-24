#pragma once
/* Router mode: the port serves DHCP on one VLAN and routes it to the upstream VLAN with NAT. The
 * tester's own functions are off while it runs. Mode changes restart the device. */
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "router_core.h"
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* After NVS init, before eth_port_start(): reads and clears the restart marker, loads the settings. */
void router_boot(void);
/* True if this boot runs as a router. */
bool router_mode(void);
/* The settings in use, or the default: no served VLAN, the tester's own VLAN as upstream. */
router_config_t router_config(void);

/* Checks and saves the settings, then restarts into router mode. Returns the error without restarting if
 * the settings are refused. */
esp_err_t router_start_mode(const router_config_t *c);
/* Restarts as the tester. The saved settings stay for the next start. */
void router_stop_mode(void);
/* Makes a new Wi-Fi password and keeps it. Refused while the router runs. */
void router_new_password(void);
/* Powers the Wi-Fi module off: its enable line low, then released. Called at boot and before a restart into
 * router mode. */
void router_module_off(void);

/* True if this boot is a router whose upstream is a Wi-Fi network: the port's own IP stack is off. */
bool router_upstream_wifi(void);

/* Wi-Fi upstream: asks the router task to act. Callable from any task; nothing happens outside router mode with a
 * Wi-Fi upstream. ssid is up to 32 bytes. password NULL: the saved password, or open. A password is 8 to 63 bytes. */
void router_wifi_change(void);
/* Scans again without changing the join: the marks stay. Only does anything while the list waits. */
void router_wifi_rescan(void);
void router_wifi_join(const char *ssid, const char *password);
void router_wifi_forget(const char *ssid);
void router_wifi_up(const char *ssid);

/* Router mode only, before the Ethernet driver starts. upstream is the port's own netif. */
esp_err_t router_init(esp_netif_t *upstream, const uint8_t mac[6]);
/* Takes ownership of buf, whatever its VLAN, and delivers it to the side it belongs to. */
void router_on_frame(uint8_t *buf, size_t len);

/* Counts a frame the upstream netif sent, for the router's traffic figures. Called from the output path. */
void router_count_to_upstream(size_t len);

/* Fills the router part of the model. port_vlan is the port's VLAN, used when nothing is saved. mac is the
 * port's address, from which the Wi-Fi network name comes. */
void router_snapshot(ui_router_t *out, uint16_t port_vlan, const uint8_t mac[6]);

#ifdef __cplusplus
}
#endif
