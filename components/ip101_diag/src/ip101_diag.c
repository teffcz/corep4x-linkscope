#include "ip101_diag.h"

#include <stdlib.h>
#include <sys/cdefs.h>
#include "esp_check.h"
#include "esp_eth_phy_802_3.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/* Register names and bits: IC Plus IP101G-DS-R01, May 2014. */
#define REG_PAGE            20
#define PAGE_DEFAULT        16

#define P16_CONTROL         16
#define P16_CONTROL_AUTO_MDIX_DIS   (1u << 11)
#define P16_STATUS          18
#define P16_STATUS_MDIX             (1u << 9)
#define P16_STATUS_POLARITY         (1u << 8)
#define P16_MDI             30
#define P16_MDI_LINK_UP             (1u << 8)
#define P16_MDI_FORCE_MDIX          (1u << 3)
#define P16_MDI_MODE_MASK           0x7u

#define P1_CONTROL          17
#define P1_CONTROL_RX_COUNTERS_EN   (1u << 13)
#define P1_CRC_ERRORS       18
#define P2_PACKETS          18
#define P8_COUNTER_CTRL     17
#define P8_COUNTER_CTRL_CLEAR_ON_READ (1u << 15)
#define P11_SYMBOL_ERRORS   18

#define REG_ANER            6
#define ANER_PAGE_RX        (1u << 1)
#define ANER_PARTNER_AN     (1u << 0)

#define IP101_OUI           0x90C3
#define IP101_MODEL         0x5

#define RESET_ASSERT_US     10000
#define RESET_SETTLE_MS     10

static const char *TAG = "ip101_diag";

typedef struct {
    phy_802_3_t base;
    SemaphoreHandle_t lock;
    bool loopback;
    /* Mode last reported to the MAC */
    eth_speed_t speed;
    eth_duplex_t duplex;
    /* Bits the PHY clears when read, held until the next sample */
    bool dropped, remote_fault, page_rx;
} ip101_t;

static ip101_t *to_ip101(esp_eth_phy_t *phy)
{
    return __containerof(esp_eth_phy_into_phy_802_3(phy), ip101_t, base);
}

static void lock(ip101_t *p)
{
    xSemaphoreTakeRecursive(p->lock, portMAX_DELAY);
}

static void unlock(ip101_t *p)
{
    xSemaphoreGiveRecursive(p->lock);
}

/* The functions below, up to the public API, require the lock. */

static esp_err_t rd(ip101_t *p, uint32_t reg, uint32_t *v)
{
    return p->base.eth->phy_reg_read(p->base.eth, p->base.addr, reg, v);
}

static esp_err_t wr(ip101_t *p, uint32_t reg, uint32_t v)
{
    return p->base.eth->phy_reg_write(p->base.eth, p->base.addr, reg, v);
}

static esp_err_t paged_rd(ip101_t *p, uint32_t page, uint32_t reg, uint32_t *v)
{
    ESP_RETURN_ON_ERROR(wr(p, REG_PAGE, page), TAG, "select page %u", (unsigned)page);
    esp_err_t err = rd(p, reg, v);
    esp_err_t restore = page == PAGE_DEFAULT ? ESP_OK : wr(p, REG_PAGE, PAGE_DEFAULT);
    return err != ESP_OK ? err : restore;
}

static esp_err_t paged_wr(ip101_t *p, uint32_t page, uint32_t reg, uint32_t v)
{
    ESP_RETURN_ON_ERROR(wr(p, REG_PAGE, page), TAG, "select page %u", (unsigned)page);
    esp_err_t err = wr(p, reg, v);
    esp_err_t restore = page == PAGE_DEFAULT ? ESP_OK : wr(p, REG_PAGE, PAGE_DEFAULT);
    return err != ESP_OK ? err : restore;
}

static esp_err_t paged_update(ip101_t *p, uint32_t page, uint32_t reg, uint32_t clear, uint32_t set)
{
    uint32_t v;
    ESP_RETURN_ON_ERROR(paged_rd(p, page, reg, &v), TAG, "read p%ur%u", (unsigned)page, (unsigned)reg);
    return paged_wr(p, page, reg, (v & ~clear) | set);
}

static esp_err_t report_link(ip101_t *p, bool up, eth_speed_t speed, eth_duplex_t duplex, bool pause)
{
    esp_eth_mediator_t *eth = p->base.eth;
    if (up) {
        ESP_RETURN_ON_ERROR(eth->on_state_changed(eth, ETH_STATE_SPEED, (void *)speed), TAG, "speed");
        ESP_RETURN_ON_ERROR(eth->on_state_changed(eth, ETH_STATE_DUPLEX, (void *)duplex), TAG, "duplex");
        ESP_RETURN_ON_ERROR(eth->on_state_changed(eth, ETH_STATE_PAUSE, (void *)(uint32_t)pause), TAG, "pause");
        p->speed = speed;
        p->duplex = duplex;
    }
    eth_link_t link = up ? ETH_LINK_UP : ETH_LINK_DOWN;
    ESP_RETURN_ON_ERROR(eth->on_state_changed(eth, ETH_STATE_LINK, (void *)link), TAG, "link");
    p->base.link_status = link;
    return ESP_OK;
}

static esp_err_t update_link(ip101_t *p)
{
    const bool was_up = p->base.link_status == ETH_LINK_UP;
    if (p->loopback) {
        return was_up ? ESP_OK : report_link(p, true, ETH_SPEED_100M, ETH_DUPLEX_FULL, false);
    }

    /* Link status latches low: the first read says whether the link was lost since last time. */
    bmsr_reg_t bmsr;
    uint32_t mdi;
    ESP_RETURN_ON_ERROR(rd(p, ETH_PHY_BMSR_REG_ADDR, &bmsr.val), TAG, "read BMSR");
    ESP_RETURN_ON_ERROR(paged_rd(p, PAGE_DEFAULT, P16_MDI, &mdi), TAG, "read link mode");
    p->remote_fault |= bmsr.remote_fault;

    eth_speed_t speed = ETH_SPEED_10M;
    eth_duplex_t duplex = ETH_DUPLEX_HALF;
    bool up = (mdi & P16_MDI_LINK_UP) != 0;
    switch (mdi & P16_MDI_MODE_MASK) {
    case 1:
        break;
    case 2:
        speed = ETH_SPEED_100M;
        break;
    case 5:
        duplex = ETH_DUPLEX_FULL;
        break;
    case 6:
        speed = ETH_SPEED_100M;
        duplex = ETH_DUPLEX_FULL;
        break;
    default: /* link off, or not resolved yet */
        up = false;
        break;
    }

    const bool lost = was_up && !bmsr.link_status;
    if (up && lost) {
        p->dropped = true;
    }
    if (was_up && (!up || lost || speed != p->speed || duplex != p->duplex)) {
        ESP_RETURN_ON_ERROR(report_link(p, false, speed, duplex, false), TAG, "report link down");
    }
    if (up && p->base.link_status != ETH_LINK_UP) {
        anlpar_reg_t partner;
        ESP_RETURN_ON_ERROR(rd(p, ETH_PHY_ANLPAR_REG_ADDR, &partner.val), TAG, "read ANLPAR");
        bool pause = duplex == ETH_DUPLEX_FULL && partner.symmetric_pause;
        ESP_RETURN_ON_ERROR(report_link(p, true, speed, duplex, pause), TAG, "report link up");
    }
    return ESP_OK;
}

static esp_err_t restart_autoneg(ip101_t *p)
{
    bmcr_reg_t bmcr;
    ESP_RETURN_ON_ERROR(rd(p, ETH_PHY_BMCR_REG_ADDR, &bmcr.val), TAG, "read BMCR");
    bmcr.en_loopback = 0;
    bmcr.en_auto_nego = 1;
    bmcr.restart_auto_nego = 1;
    return wr(p, ETH_PHY_BMCR_REG_ADDR, bmcr.val);
}

static esp_err_t read_sample(ip101_t *p, phy_sample_t *s)
{
    uint32_t aner, adv, lpa, status, sym, crc, pkt;
    ESP_RETURN_ON_ERROR(update_link(p), TAG, "update link");
    ESP_RETURN_ON_ERROR(rd(p, REG_ANER, &aner), TAG, "read ANER");
    ESP_RETURN_ON_ERROR(rd(p, ETH_PHY_ANAR_REG_ADDR, &adv), TAG, "read ANAR");
    ESP_RETURN_ON_ERROR(rd(p, ETH_PHY_ANLPAR_REG_ADDR, &lpa), TAG, "read ANLPAR");
    ESP_RETURN_ON_ERROR(paged_rd(p, PAGE_DEFAULT, P16_STATUS, &status), TAG, "read status");
    ESP_RETURN_ON_ERROR(paged_rd(p, 11, P11_SYMBOL_ERRORS, &sym), TAG, "read symbol errors");
    ESP_RETURN_ON_ERROR(paged_rd(p, 1, P1_CRC_ERRORS, &crc), TAG, "read CRC errors");
    ESP_RETURN_ON_ERROR(paged_rd(p, 2, P2_PACKETS, &pkt), TAG, "read packets");
    p->page_rx |= (aner & ANER_PAGE_RX) != 0;

    *s = (phy_sample_t) {
        .link = p->base.link_status == ETH_LINK_UP,
        .link_dropped = p->dropped,
        .speed_100 = p->speed == ETH_SPEED_100M,
        .full_duplex = p->duplex == ETH_DUPLEX_FULL,
        .mdix = (status & P16_STATUS_MDIX) != 0,
        .polarity_reversed = (status & P16_STATUS_POLARITY) != 0,
        .remote_fault = p->remote_fault,
        .partner_autoneg = (aner & ANER_PARTNER_AN) != 0,
        .page_received = p->page_rx,
        .advertised = adv,
        .partner = lpa,
        .sym_errors = sym,
        .crc_errors = crc,
        .packets = pkt,
    };
    p->dropped = p->remote_fault = p->page_rx = false;
    return ESP_OK;
}

static esp_err_t get_link(esp_eth_phy_t *phy)
{
    ip101_t *p = to_ip101(phy);
    lock(p);
    esp_err_t err = update_link(p);
    unlock(p);
    return err;
}

static esp_err_t init(esp_eth_phy_t *phy)
{
    ip101_t *p = to_ip101(phy);
    uint32_t oui;
    uint8_t model;
    ESP_RETURN_ON_ERROR(esp_eth_phy_802_3_basic_phy_init(&p->base), TAG, "PHY init");
    ESP_RETURN_ON_ERROR(esp_eth_phy_802_3_read_oui(&p->base, &oui), TAG, "read OUI");
    ESP_RETURN_ON_ERROR(esp_eth_phy_802_3_read_manufac_info(&p->base, &model, NULL), TAG, "read model");
    ESP_RETURN_ON_FALSE(oui == IP101_OUI && model == IP101_MODEL, ESP_ERR_NOT_FOUND, TAG,
                        "not an IP101G (OUI 0x%x, model 0x%x)", (unsigned)oui, model);
    lock(p);
    esp_err_t err = paged_update(p, 8, P8_COUNTER_CTRL, 0, P8_COUNTER_CTRL_CLEAR_ON_READ);
    if (err == ESP_OK) {
        err = paged_update(p, 1, P1_CONTROL, 0, P1_CONTROL_RX_COUNTERS_EN);
    }
    unlock(p);
    return err;
}

static esp_err_t del(esp_eth_phy_t *phy)
{
    ip101_t *p = to_ip101(phy);
    vSemaphoreDelete(p->lock);
    free(p);
    return ESP_OK;
}

esp_eth_phy_t *ip101_diag_new(const eth_phy_config_t *config)
{
    ip101_t *p = calloc(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    eth_phy_config_t cfg = *config;
    if (cfg.hw_reset_assert_time_us == 0) {
        cfg.hw_reset_assert_time_us = RESET_ASSERT_US;
    }
    if (cfg.post_hw_reset_delay_ms == 0) {
        cfg.post_hw_reset_delay_ms = RESET_SETTLE_MS;
    }
    p->lock = xSemaphoreCreateRecursiveMutex();
    if (!p->lock || esp_eth_phy_802_3_obj_config_init(&p->base, &cfg) != ESP_OK) {
        if (p->lock) {
            vSemaphoreDelete(p->lock);
        }
        free(p);
        return NULL;
    }
    p->base.parent.init = init;
    p->base.parent.get_link = get_link;
    p->base.parent.del = del;
    return &p->base.parent;
}

esp_err_t ip101_diag_sample(esp_eth_phy_t *phy, phy_sample_t *out)
{
    ip101_t *p = to_ip101(phy);
    lock(p);
    esp_err_t err = read_sample(p, out);
    unlock(p);
    return err;
}

esp_err_t ip101_diag_advertise(esp_eth_phy_t *phy, uint16_t adv_bits)
{
    ip101_t *p = to_ip101(phy);
    const uint32_t mask = ADV_ANY_10 | ADV_ANY_100;
    ESP_RETURN_ON_FALSE(adv_bits && !(adv_bits & ~mask), ESP_ERR_INVALID_ARG, TAG, "bad modes 0x%x", adv_bits);
    lock(p);
    uint32_t v;
    esp_err_t err = rd(p, ETH_PHY_ANAR_REG_ADDR, &v);
    if (err == ESP_OK) {
        err = wr(p, ETH_PHY_ANAR_REG_ADDR, (v & ~mask) | adv_bits);
    }
    if (err == ESP_OK) {
        err = restart_autoneg(p);
    }
    unlock(p);
    return err;
}

esp_err_t ip101_diag_set_pairs(esp_eth_phy_t *phy, ip101_pairs_t pairs)
{
    ip101_t *p = to_ip101(phy);
    lock(p);
    esp_err_t err = paged_update(p, PAGE_DEFAULT, P16_CONTROL, P16_CONTROL_AUTO_MDIX_DIS,
                                 pairs == IP101_PAIRS_AUTO ? 0 : P16_CONTROL_AUTO_MDIX_DIS);
    if (err == ESP_OK) {
        err = paged_update(p, PAGE_DEFAULT, P16_MDI, P16_MDI_FORCE_MDIX,
                           pairs == IP101_PAIRS_MDIX ? P16_MDI_FORCE_MDIX : 0);
    }
    if (err == ESP_OK) {
        err = restart_autoneg(p);
    }
    unlock(p);
    return err;
}

esp_err_t ip101_diag_loopback(esp_eth_phy_t *phy, bool enable)
{
    ip101_t *p = to_ip101(phy);
    esp_err_t err;
    lock(p);
    /* Report down first so the MAC restarts cleanly in the new mode. */
    if (p->base.link_status == ETH_LINK_UP) {
        report_link(p, false, p->speed, p->duplex, false);
    }
    if (enable) {
        const bmcr_reg_t bmcr = { .en_loopback = 1, .speed_select = 1, .duplex_mode = 1 };
        err = wr(p, ETH_PHY_BMCR_REG_ADDR, bmcr.val);
        p->loopback = err == ESP_OK;
    } else {
        err = restart_autoneg(p);
        p->loopback = false;
    }
    if (err == ESP_OK) {
        err = update_link(p);
    }
    unlock(p);
    return err;
}

esp_err_t ip101_diag_reg_read(esp_eth_phy_t *phy, int page, uint32_t reg, uint16_t *value)
{
    ip101_t *p = to_ip101(phy);
    uint32_t v = 0;
    lock(p);
    esp_err_t err = page == IP101_NO_PAGE ? rd(p, reg, &v) : paged_rd(p, page, reg, &v);
    unlock(p);
    *value = v;
    return err;
}

esp_err_t ip101_diag_reg_write(esp_eth_phy_t *phy, int page, uint32_t reg, uint16_t value)
{
    ip101_t *p = to_ip101(phy);
    lock(p);
    esp_err_t err = page == IP101_NO_PAGE ? wr(p, reg, value) : paged_wr(p, page, reg, value);
    unlock(p);
    return err;
}
