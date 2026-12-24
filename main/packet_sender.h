#pragma once
/* Sends test traffic: pings to check the direction we send in, and network load. One run at a time. */
#include "esp_err.h"
#include "esp_netif.h"
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Call once, after the network interface exists and before Ethernet starts. */
esp_err_t packet_sender_init(esp_netif_t *netif, const uint8_t mac[6]);

/* Quick or continuous, for the next start. Ignored during a run. */
void packet_sender_set_mode(ping_mode_t mode);
/* All: ESP_ERR_INVALID_STATE if something is running already, or without an IP address (a link is enough
 * for custom packets to a MAC address). */
esp_err_t packet_sender_start_ping(void);
esp_err_t packet_sender_start_load(const load_config_t *config);
esp_err_t packet_sender_start_custom(const custom_config_t *config);
/* Ends whichever is running. */
void packet_sender_stop(void);

/* Fills the fields of the model that belong to sending. */
void packet_sender_snapshot(ui_model_t *out);

/* Called by the Ethernet port, for every frame. True if it was a reply to us. */
bool packet_sender_on_frame(const uint8_t *frame, size_t len);
void packet_sender_rx_errors(uint32_t count);

#ifdef __cplusplus
}
#endif
