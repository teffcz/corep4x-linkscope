#pragma once
#include "esp_err.h"
#include "ip101_diag.h"
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The PHY's power rail must already be on: call after the display is initialised. */
esp_err_t eth_port_start(void);

/* Fills everything except the UI's own state. Safe from any task, also if start failed. */
void eth_port_snapshot(ui_model_t *out);

esp_err_t eth_port_set_speed(ui_speed_t speed);
esp_err_t eth_port_set_pairs(ip101_pairs_t pairs);
/* Tags everything we send, and takes only this VLAN's frames as ours. 0: no tag. Drops the link.
 * Kept over a restart. */
esp_err_t eth_port_set_vlan(uint16_t vlan);
/* Negotiates the link again without changing the VLAN, so the clients on it see the link drop and renew. */
esp_err_t eth_port_renegotiate(void);
void eth_port_reset_counters(void);

/* Sends test frames through the PHY's internal loopback. Drops the link; blocks for about 1 s. */
esp_err_t eth_port_loopback_test(void);

/* Queues one frame, without its checksum. Adds the port's VLAN tag unless the frame has a tag. ESP_ERR_NO_MEM if the queue is full. */
esp_err_t eth_port_transmit(uint8_t *frame, size_t len);
/* As eth_port_transmit, with this VLAN's tag instead of the port's. 0: untagged. Used by the router. */
esp_err_t eth_port_transmit_vlan(uint16_t vlan, void *frame, size_t len);

/* 0 if the speed is unknown. */
uint32_t eth_port_link_kbps(void);

/* NULL until eth_port_start() succeeds. */
esp_eth_phy_t *eth_port_phy(void);

#ifdef __cplusplus
}
#endif
