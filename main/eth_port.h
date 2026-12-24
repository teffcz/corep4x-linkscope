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
void eth_port_reset_counters(void);

/* Sends test frames through the PHY's internal loopback. Drops the link; blocks for about 1 s. */
esp_err_t eth_port_loopback_test(void);

/* Queues one frame, without its checksum. ESP_ERR_NO_MEM if the queue is full. */
esp_err_t eth_port_transmit(uint8_t *frame, size_t len);

/* 0 if the speed is unknown. */
uint32_t eth_port_link_kbps(void);

/* NULL until eth_port_start() succeeds. */
esp_eth_phy_t *eth_port_phy(void);

#ifdef __cplusplus
}
#endif
