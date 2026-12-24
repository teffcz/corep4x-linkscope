#pragma once
/* Sends test traffic. For now: pings to the gateway, to check the direction we send in. */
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
/* ESP_ERR_INVALID_STATE if already running, or without an IP address. */
esp_err_t packet_sender_start(void);
void packet_sender_stop(void);

/* Fills the ping fields of the model. */
void packet_sender_snapshot(ui_model_t *out);

/* Called by the Ethernet port. on_frame returns true if the frame was a reply to us. */
bool packet_sender_on_frame(const uint8_t *frame, size_t len);
void packet_sender_rx_errors(uint32_t count);

#ifdef __cplusplus
}
#endif
