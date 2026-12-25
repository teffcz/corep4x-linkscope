#include "eth_port.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>
#include "board.h"
#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "packet_sender.h"
#include "port_stats.h"
#include "router.h"
#include "soc/emac_dma_struct.h"
#include "vlan_tag.h"

#define LOOP_FRAMES     200
#define LOOP_LEN        1000
#define LOOP_ETHERTYPE  0x88b5 /* reserved by IEEE for local experiments */

static const char *TAG = "eth_port";

static esp_eth_handle_t s_eth;
static esp_eth_phy_t *s_phy;
static esp_netif_t *s_netif;
static uint8_t s_mac[6];
static atomic_uint_least16_t s_vlan; /* tags everything we send; 0: none */

/* s_lock guards s_monitor and the settings. s_control serialises mode changes and the loopback
 * test, and is always taken first. s_rx_mux guards what the receive task writes. */
static SemaphoreHandle_t s_lock, s_control;
static link_monitor_t s_monitor;
static ui_speed_t s_speed;
static ip101_pairs_t s_pairs;
static ui_loop_t s_loop_state;
static uint16_t s_loop_sent, s_loop_good_result;
static uint32_t s_fps, s_kbps, s_missed;

static portMUX_TYPE s_rx_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    uint32_t unicast, multicast, broadcast, frames;
    uint64_t bytes;
    uint16_t loop_good;
    neighbors_t neighbors;
} s_rx;
static port_stats_t s_port; /* what is heard on the port; guarded by s_rx_mux */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Forgets what was heard. Call with s_rx_mux held. port_stats_clear zeroes last_ms, so it is set again here. */
static void port_restart(uint32_t now)
{
    port_stats_clear(&s_port);
    s_port.last_ms = now;
}

static void loop_fill(uint8_t *f, uint16_t seq)
{
    memcpy(f, s_mac, 6);
    memcpy(f + 6, s_mac, 6);
    f[12] = LOOP_ETHERTYPE >> 8;
    f[13] = LOOP_ETHERTYPE & 0xff;
    f[14] = seq >> 8;
    f[15] = seq & 0xff;
    for (int i = 16; i < LOOP_LEN; i++) {
        f[i] = (uint8_t)(i * 31 + seq * 7);
    }
}

static bool loop_check(const uint8_t *f, uint32_t len)
{
    if (len != LOOP_LEN || memcmp(f, s_mac, 6) || memcmp(f + 6, s_mac, 6)) {
        return false;
    }
    const uint16_t seq = f[14] << 8 | f[15];
    for (int i = 16; i < LOOP_LEN; i++) {
        if (f[i] != (uint8_t)(i * 31 + seq * 7)) {
            return false;
        }
    }
    return true;
}

static uint16_t load_vlan(void)
{
    nvs_handle_t nvs;
    uint16_t vlan = 0;
    if (nvs_open("linkscope", NVS_READONLY, &nvs) == ESP_OK) { /* fails if nothing was ever saved */
        nvs_get_u16(nvs, "vlan", &vlan);
        nvs_close(nvs);
    }
    return vlan <= VLAN_MAX ? vlan : 0;
}

static esp_err_t save_vlan(uint16_t vlan)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open("linkscope", NVS_READWRITE, &nvs), TAG, "open settings");
    esp_err_t err = nvs_set_u16(nvs, "vlan", vlan);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

/* Tags the frame with vlan, unless it has a tag or vlan is 0. */
static esp_err_t transmit_as(void *eth, uint16_t vlan, void *frame, size_t len)
{
    if (!vlan || len <= VLAN_TAG_AT || vlan_tagged(frame, len)) {
        return esp_eth_transmit(eth, frame, len);
    }
    uint8_t tag[VLAN_TAG_LEN];
    vlan_tag_write(tag, vlan);
    return esp_eth_transmit_vargs(eth, 3, frame, (uint32_t)VLAN_TAG_AT, tag, (uint32_t)VLAN_TAG_LEN,
                                  (uint8_t *)frame + VLAN_TAG_AT, (uint32_t)(len - VLAN_TAG_AT));
}

/* Sends for the IP stack and the packet sender. Leaves frames alone that bring their own tag. */
static esp_err_t transmit(void *eth, void *frame, size_t len)
{
    return transmit_as(eth, s_vlan, frame, len);
}

static void free_frame(void *eth, void *frame)
{
    free(frame);
}

/* The upstream netif's output path: the IP stack's frames, including the router's forwarded ones. */
static esp_err_t netif_transmit(void *eth, void *frame, size_t len)
{
    if (router_mode()) {
        if (router_upstream_wifi()) {
            return ESP_OK; /* the upstream is Wi-Fi: the port's own IP stack sends nothing */
        }
        router_count_to_upstream(len);
    }
    return transmit(eth, frame, len);
}

/* Runs in the EMAC receive task. Owns buf. */
static esp_err_t on_frame(esp_eth_handle_t eth, uint8_t *buf, uint32_t len, void *priv)
{
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    const bool is_bcast = len >= 6 && !memcmp(buf, bcast, 6);
    const bool is_mcast = !is_bcast && len >= 6 && (buf[0] & 1);
    const bool for_us = is_bcast || is_mcast || (len >= 6 && !memcmp(buf, s_mac, 6));
    const bool is_loop = len >= 14 && (buf[12] << 8 | buf[13]) == LOOP_ETHERTYPE;
    const bool loop_ok = is_loop && loop_check(buf, len);
    const uint32_t now = now_ms();
    neighbor_t n;
    const bool is_neighbor = is_mcast && neighbor_parse(buf, len, now, &n);

    taskENTER_CRITICAL(&s_rx_mux);
    s_rx.frames++;
    s_rx.bytes += len;
    s_rx.broadcast += is_bcast;
    s_rx.multicast += is_mcast;
    s_rx.unicast += !is_bcast && !is_mcast;
    s_rx.loop_good += loop_ok;
    if (is_neighbor) {
        neighbors_add(&s_rx.neighbors, &n);
    }
    /* Before the router and the VLAN strip: counts the raw frame, tag and all, in every mode. */
    port_stats_frame(&s_port, buf, len, now);
    taskEXIT_CRITICAL(&s_rx_mux);

    if (router_mode()) {
        router_on_frame(buf, len);
        return ESP_OK;
    }

    /* LLDP and CDP come untagged. The rest is for us only if it's in our VLAN. */
    const uint16_t vlan = s_vlan;
    if (vlan) {
        len = vlan_strip(buf, len, vlan);
        if (!len) {
            free(buf);
            return ESP_OK;
        }
    }

    /* Promiscuous mode delivers other hosts' traffic too; keep it away from the IP stack. */
    if (!packet_sender_on_frame(buf, len) && for_us && !is_loop) {
        return esp_netif_receive((esp_netif_t *)priv, buf, len, NULL);
    }
    free(buf);
    return ESP_OK;
}

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        /* The next link may be a different port. */
        const uint32_t now = now_ms();
        taskENTER_CRITICAL(&s_rx_mux);
        s_rx.neighbors = (neighbors_t) { 0 };
        port_restart(now);
        taskEXIT_CRITICAL(&s_rx_mux);
    }
}

static void sample_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    uint32_t last_frames = 0, last_ms = now_ms();
    uint64_t last_bytes = 0;
    bool was_looping = false;

    while (true) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(LINK_SAMPLE_MS));
        phy_sample_t s;
        const esp_err_t err = ip101_diag_sample(s_phy, &s);
        /* The hardware clears these counters when they are read. */
        const typeof(EMAC_DMA.dmamissedfr) missed = { .val = EMAC_DMA.dmamissedfr.val };
        const uint32_t now = now_ms();

        taskENTER_CRITICAL(&s_rx_mux);
        const uint32_t frames = s_rx.frames;
        const uint64_t bytes = s_rx.bytes;
        port_stats_tick(&s_port, now);
        taskEXIT_CRITICAL(&s_rx_mux);

        uint32_t rx_errors = missed.missed_fc + missed.overflow_fc;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool looping = s_loop_state == UI_LOOP_RUNNING;
        /* Skip one sample after a test too: it holds counts from the loopback. */
        if (!looping && !was_looping) {
            link_monitor_feed(&s_monitor, err == ESP_OK ? &s : NULL, now);
            const link_tick_t *t = link_monitor_tick(&s_monitor, 0);
            if (err == ESP_OK && t && t->measured) {
                rx_errors += t->sym + t->crc;
            }
        }
        was_looping = looping;
        s_missed += missed.missed_fc + missed.overflow_fc;
        if (now - last_ms >= 1000) {
            const uint32_t dt = now - last_ms;
            s_fps = (uint64_t)(frames - last_frames) * 1000 / dt;
            s_kbps = (bytes - last_bytes) * 8 / dt;
            last_frames = frames;
            last_bytes = bytes;
            last_ms = now;
        }
        xSemaphoreGive(s_lock);
        packet_sender_rx_errors(rx_errors);
    }
}

static esp_err_t install_driver(void)
{
    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    mac_cfg.rx_task_stack_size = 6144; /* on_frame parses LLDP and CDP on this stack */
    eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_cfg.smi_gpio.mdc_num = BOARD_ETH_MDC;
    emac_cfg.smi_gpio.mdio_num = BOARD_ETH_MDIO;
    emac_cfg.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_cfg.clock_config.rmii.clock_gpio = BOARD_ETH_REF_CLK;
    emac_cfg.emac_dataif_gpio.rmii = (eth_mac_rmii_gpio_config_t) {
        .tx_en_num = BOARD_ETH_TX_EN,
        .txd0_num = BOARD_ETH_TXD0,
        .txd1_num = BOARD_ETH_TXD1,
        .crs_dv_num = BOARD_ETH_CRS_DV,
        .rxd0_num = BOARD_ETH_RXD0,
        .rxd1_num = BOARD_ETH_RXD1,
    };
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);
    ESP_RETURN_ON_FALSE(mac, ESP_FAIL, TAG, "create MAC");

    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.phy_addr = ESP_ETH_PHY_ADDR_AUTO;
    phy_cfg.reset_gpio_num = BOARD_ETH_RESET;
    phy_cfg.autonego_timeout_ms = 100; /* don't block at start; sample_task sees the link come up */
    esp_eth_phy_t *phy = ip101_diag_new(&phy_cfg);
    if (!phy) {
        mac->del(mac);
        ESP_LOGE(TAG, "create PHY");
        return ESP_ERR_NO_MEM;
    }

    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t err = esp_eth_driver_install(&cfg, &s_eth);
    if (err != ESP_OK) {
        phy->del(phy);
        mac->del(mac);
        return err;
    }
    s_phy = phy;
    return ESP_OK;
}

esp_err_t eth_port_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_control = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock && s_control, ESP_ERR_NO_MEM, TAG, "create locks");
    link_monitor_init(&s_monitor, now_ms());
    taskENTER_CRITICAL(&s_rx_mux);
    port_restart(now_ms());
    taskEXIT_CRITICAL(&s_rx_mux);
    s_vlan = router_mode() ? router_config().upstream : load_vlan();

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    ESP_RETURN_ON_ERROR(install_driver(), TAG, "Ethernet driver install; is the PHY powered?");

    const esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    s_netif = esp_netif_new(&netif_cfg);
    ESP_RETURN_ON_FALSE(s_netif, ESP_FAIL, TAG, "create netif");
    ESP_RETURN_ON_ERROR(esp_netif_attach(s_netif, esp_eth_new_netif_glue(s_eth)), TAG, "attach netif");
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_G_MAC_ADDR, s_mac), TAG, "read MAC address");
    /* Attaching connected the driver and the IP stack directly; put our functions in between. The stack
     * needs no address filter, because the port is promiscuous. */
    const esp_netif_driver_ifconfig_t driver = {
        .handle = s_eth, .transmit = netif_transmit, .driver_free_rx_buffer = free_frame,
    };
    ESP_RETURN_ON_ERROR(esp_netif_set_driver_config(s_netif, &driver), TAG, "output path");
    ESP_RETURN_ON_ERROR(esp_eth_update_input_path(s_eth, on_frame, s_netif), TAG, "input path");
    bool on = true;
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_PROMISCUOUS, &on), TAG, "promiscuous mode");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, on_eth_event, NULL),
                        TAG, "event handler");
    ESP_RETURN_ON_ERROR(packet_sender_init(s_netif, s_mac), TAG, "packet sender");
    if (router_mode()) {
        ESP_RETURN_ON_ERROR(router_init(s_netif, s_mac), TAG, "router");
    }
    ESP_RETURN_ON_ERROR(esp_eth_start(s_eth), TAG, "start");
    ESP_RETURN_ON_FALSE(xTaskCreate(sample_task, "eth_sample", 4096, NULL, 10, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "create sample task");
    return ESP_OK;
}

esp_err_t eth_port_transmit(uint8_t *frame, size_t len)
{
    return transmit(s_eth, frame, len);
}

esp_err_t eth_port_transmit_vlan(uint16_t vlan, void *frame, size_t len)
{
    return transmit_as(s_eth, vlan, frame, len);
}

uint32_t eth_port_link_kbps(void)
{
    eth_speed_t speed;
    if (esp_eth_ioctl(s_eth, ETH_CMD_G_SPEED, &speed) != ESP_OK) {
        return 0;
    }
    return speed == ETH_SPEED_100M ? 100000 : 10000;
}

esp_eth_phy_t *eth_port_phy(void)
{
    return s_phy;
}

void eth_port_snapshot(ui_model_t *out)
{
    memset(out, 0, sizeof(*out));
    out->now_ms = now_ms();
    out->vlan = s_vlan;
    router_snapshot(&out->router, s_vlan, s_mac);
    if (!s_phy || !s_lock) {
        return; /* link.phy_ok stays false, which the UI reports */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->now_ms = now_ms(); /* not older than the newest sample */
    out->link = s_monitor;
    out->speed = s_speed;
    out->pairs = s_pairs;
    out->loop_state = s_loop_state;
    out->loop_sent = s_loop_sent;
    out->loop_good = s_loop_good_result;
    out->frames_per_s = s_fps;
    out->kbit_per_s = s_kbps;
    out->mac_missed = s_missed;
    xSemaphoreGive(s_lock);

    taskENTER_CRITICAL(&s_rx_mux);
    out->neighbors = s_rx.neighbors;
    out->unicast = s_rx.unicast;
    out->multicast = s_rx.multicast;
    out->broadcast = s_rx.broadcast;
    out->port = s_port;
    taskEXIT_CRITICAL(&s_rx_mux);

    neighbors_expire(&out->neighbors, out->now_ms);
    packet_sender_snapshot(out);

    esp_netif_ip_info_t ip;
    if (s_netif && esp_netif_get_ip_info(s_netif, &ip) == ESP_OK && ip.ip.addr) {
        esp_ip4addr_ntoa(&ip.ip, out->ip, sizeof(out->ip));
        esp_ip4addr_ntoa(&ip.gw, out->gateway, sizeof(out->gateway));
    }
}

static void expect_drop(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    link_monitor_expect_drop(&s_monitor, now_ms());
    xSemaphoreGive(s_lock);
}

static const uint16_t s_speed_modes[] = {
    [UI_SPEED_AUTO] = ADV_ANY_10 | ADV_ANY_100,
    [UI_SPEED_100] = ADV_ANY_100,
    [UI_SPEED_10] = ADV_ANY_10,
};

esp_err_t eth_port_set_speed(ui_speed_t speed)
{
    if (router_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(s_phy, ESP_ERR_INVALID_STATE, TAG, "Ethernet not running");
    packet_sender_stop();
    xSemaphoreTake(s_control, portMAX_DELAY);
    expect_drop();
    esp_err_t err = ip101_diag_advertise(s_phy, s_speed_modes[speed]);
    if (err == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_speed = speed;
        xSemaphoreGive(s_lock);
    }
    xSemaphoreGive(s_control);
    return err;
}

esp_err_t eth_port_set_pairs(ip101_pairs_t pairs)
{
    if (router_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(s_phy, ESP_ERR_INVALID_STATE, TAG, "Ethernet not running");
    packet_sender_stop();
    xSemaphoreTake(s_control, portMAX_DELAY);
    expect_drop();
    esp_err_t err = ip101_diag_set_pairs(s_phy, pairs);
    if (err == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_pairs = pairs;
        xSemaphoreGive(s_lock);
    }
    xSemaphoreGive(s_control);
    return err;
}

esp_err_t eth_port_set_vlan(uint16_t vlan)
{
    if (router_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(vlan <= VLAN_MAX, ESP_ERR_INVALID_ARG, TAG, "VLAN %u", vlan);
    ESP_RETURN_ON_FALSE(s_phy, ESP_ERR_INVALID_STATE, TAG, "Ethernet not running");
    packet_sender_stop();
    xSemaphoreTake(s_control, portMAX_DELAY);
    expect_drop();
    s_vlan = vlan;
    taskENTER_CRITICAL(&s_rx_mux);
    port_restart(now_ms()); /* what was heard on the old VLAN is not what is on this one */
    taskEXIT_CRITICAL(&s_rx_mux);
    /* Negotiating again drops the link, which clears the old network's addresses. */
    const esp_err_t err = ip101_diag_advertise(s_phy, s_speed_modes[s_speed]);
    const esp_err_t saved = save_vlan(vlan);
    xSemaphoreGive(s_control);
    return err != ESP_OK ? err : saved;
}

esp_err_t eth_port_renegotiate(void)
{
    ESP_RETURN_ON_FALSE(s_phy, ESP_ERR_INVALID_STATE, TAG, "Ethernet not running");
    xSemaphoreTake(s_control, portMAX_DELAY);
    expect_drop();
    const esp_err_t err = ip101_diag_advertise(s_phy, s_speed_modes[s_speed]);
    xSemaphoreGive(s_control);
    return err;
}

void eth_port_reset_counters(void)
{
    if (!s_phy) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    link_monitor_reset_counters(&s_monitor);
    xSemaphoreGive(s_lock);
}

static void set_loop_state(ui_loop_t state, uint16_t sent, uint16_t good)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_loop_state = state;
    s_loop_sent = sent;
    s_loop_good_result = good;
    if (state != UI_LOOP_RUNNING) {
        link_monitor_expect_drop(&s_monitor, now_ms());
    }
    xSemaphoreGive(s_lock);
}

static uint16_t loop_good(bool reset)
{
    taskENTER_CRITICAL(&s_rx_mux);
    if (reset) {
        s_rx.loop_good = 0;
    }
    const uint16_t n = s_rx.loop_good;
    taskEXIT_CRITICAL(&s_rx_mux);
    return n;
}

esp_err_t eth_port_loopback_test(void)
{
    if (router_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(s_phy, ESP_ERR_INVALID_STATE, TAG, "Ethernet not running");
    uint8_t *frame = malloc(LOOP_LEN);
    ESP_RETURN_ON_FALSE(frame, ESP_ERR_NO_MEM, TAG, "no memory for test frame");
    packet_sender_stop();

    xSemaphoreTake(s_control, portMAX_DELAY);
    set_loop_state(UI_LOOP_RUNNING, 0, 0);
    loop_good(true);
    uint16_t sent = 0;
    esp_err_t err = ip101_diag_loopback(s_phy, true);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(100));
        for (int i = 0; i < LOOP_FRAMES; i++) {
            loop_fill(frame, i);
            sent += esp_eth_transmit(s_eth, frame, LOOP_LEN) == ESP_OK;
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    const uint16_t good = loop_good(false);
    /* Always leave loopback, even if entering it failed part way. */
    const esp_err_t restore = ip101_diag_loopback(s_phy, false);
    const bool pass = err == ESP_OK && sent == LOOP_FRAMES && good == LOOP_FRAMES;
    set_loop_state(pass ? UI_LOOP_PASS : UI_LOOP_FAIL, sent, good);
    ESP_LOGI(TAG, "loopback: sent %u, received intact %u of %u", sent, good, LOOP_FRAMES);
    xSemaphoreGive(s_control);
    free(frame);
    return err != ESP_OK ? err : restore;
}
