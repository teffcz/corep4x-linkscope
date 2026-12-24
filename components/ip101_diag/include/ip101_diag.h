#pragma once
/*
 * IP101GRI PHY driver with diagnostics.
 *
 * IP101 registers 16-31 are paged. The stock driver's link polling changes the page from the
 * esp_timer task, so paged reads made from another task can hit the wrong register. Here a
 * single lock covers link polling and every diagnostic access.
 */
#include "esp_eth_phy.h"
#include "link_monitor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { IP101_PAIRS_AUTO, IP101_PAIRS_MDI, IP101_PAIRS_MDIX } ip101_pairs_t;

#define IP101_NO_PAGE (-1) /* for registers 0-15, which are not paged */

esp_eth_phy_t *ip101_diag_new(const eth_phy_config_t *config);

/* Also updates the driver's link state. Reads clear the PHY's error counters and latched bits. */
esp_err_t ip101_diag_sample(esp_eth_phy_t *phy, phy_sample_t *out);

/* Restarts negotiation offering only these ADV_* modes. Unlike forcing a speed, this can't
 * leave the other end in half duplex. */
esp_err_t ip101_diag_advertise(esp_eth_phy_t *phy, uint16_t adv_bits);

esp_err_t ip101_diag_set_pairs(esp_eth_phy_t *phy, ip101_pairs_t pairs);

/* Loops transmit back to receive inside the PHY. Reports a 100M full link while enabled. */
esp_err_t ip101_diag_loopback(esp_eth_phy_t *phy, bool enable);

esp_err_t ip101_diag_reg_read(esp_eth_phy_t *phy, int page, uint32_t reg, uint16_t *value);
esp_err_t ip101_diag_reg_write(esp_eth_phy_t *phy, int page, uint32_t reg, uint16_t value);

#ifdef __cplusplus
}
#endif
