#include "packet_sender.h"

#include <stdatomic.h>
#include <string.h>
#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_netif_net_stack.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "eth_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/etharp.h"
#include "ping_check.h"
#include "ping_frame.h"
#include "router.h"

#define ROUTE_RETRY_US    100000
#define ROUTE_REFRESH_US  1000000 /* the gateway may change during a long run */
#define ROUTE_TIMEOUT_US  2000000
#define LOAD_RECHECK_US   30000000
#define QUEUE_FULL_TRIES  20

static const char *TAG = "sender";

static esp_netif_t *s_netif;
static TaskHandle_t s_task;
static atomic_bool s_link;
static atomic_bool s_online; /* the link is up and we have an address */

/* s_lock guards these. */
static SemaphoreHandle_t s_lock;
static ping_check_t s_ping;
static ping_mode_t s_mode;
static load_run_t s_load;
static custom_run_t s_custom;
static enum { RUN_PING, RUN_LOAD, RUN_CUSTOM } s_latest; /* which run replies belong to */
static device_list_t s_devices;
static ping_route_t s_route;
static bool s_routed;
static uint16_t s_id;

static uint64_t now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

/* The device on this network that takes frames for ip: itself, or the gateway. */
static ip4_addr_t next_hop(struct netif *n, const uint8_t ip[4])
{
    ip4_addr_t hop;
    memcpy(&hop, ip, 4);
    return ip4_addr_net_eq(&hop, netif_ip4_addr(n), netif_ip4_netmask(n)) ? hop : *netif_ip4_gw(n);
}

/* Finds the hardware address to send to. With no target set, the target is the gateway.
 * Runs in the TCP/IP task, which owns the ARP table. */
static esp_err_t find_target(void *ctx)
{
    ping_route_t *r = ctx;
    struct netif *n = esp_netif_get_netif_impl(s_netif);
    if (!n || ip4_addr_isany(netif_ip4_addr(n)) || ip4_addr_isany(netif_ip4_gw(n))) {
        return ESP_ERR_NOT_FOUND;
    }
    memcpy(r->src_ip, netif_ip4_addr(n), 4);
    if (!memcmp(r->dst_ip, (const uint8_t[4]) { 0 }, 4)) {
        memcpy(r->dst_ip, netif_ip4_gw(n), 4);
    }
    const ip4_addr_t hop = next_hop(n, r->dst_ip);
    struct eth_addr *mac;
    const ip4_addr_t *ip;
    if (etharp_find_addr(n, &hop, &mac, &ip) < 0) {
        etharp_request(n, &hop);
        return ESP_ERR_NOT_FINISHED;
    }
    memcpy(r->dst_mac, mac, 6);
    return ESP_OK;
}

/* As find_target, but also asks again. That keeps the target in the switch's table, or else the
 * switch floods our traffic to every port. The entry is gone once the target is silent for 5 minutes. */
static esp_err_t recheck_target(void *ctx)
{
    const esp_err_t err = find_target(ctx);
    if (err == ESP_OK) {
        struct netif *n = esp_netif_get_netif_impl(s_netif);
        const ip4_addr_t hop = next_hop(n, ((ping_route_t *)ctx)->dst_ip);
        etharp_request(n, &hop);
    }
    return err;
}

static void refresh_route(void)
{
    lock();
    ping_route_t r = s_route;
    unlock();
    memset(r.dst_ip, 0, 4);
    const esp_err_t err = esp_netif_tcpip_exec(find_target, &r);
    lock();
    if (err == ESP_OK) {
        s_route = r;
        s_routed = true;
    } else if (memcmp(r.dst_ip, s_route.dst_ip, 4) || memcmp(r.src_ip, s_route.src_ip, 4)) {
        s_routed = false; /* the addresses changed; an expired ARP entry alone doesn't matter */
    }
    unlock();
}

static uint8_t s_frame[FRAME_LARGE] __attribute__((aligned(4))); /* only the sender task uses it */

static void send_ping(uint32_t seq)
{
    lock();
    const size_t len = ping_frame_build(s_frame, seq % PING_SIZES == PING_LARGE ? FRAME_LARGE : FRAME_SMALL,
                                        &s_route, s_id, (uint16_t)seq);
    unlock();
    esp_err_t err;
    for (int i = 0; (err = eth_port_transmit(s_frame, len)) == ESP_ERR_NO_MEM && i < QUEUE_FULL_TRIES; i++) {
        vTaskDelay(1);
    }
    if (err != ESP_OK) {
        lock();
        if (s_ping.state == PING_RUNNING && s_ping.next_seq == seq + 1) {
            ping_check_unsent(&s_ping);
        }
        unlock();
    }
}

static void step_ping(void)
{
    static uint64_t next_route_us;
    if (!s_online) {
        lock();
        ping_check_offline(&s_ping, now_us());
        s_routed = false;
        unlock();
        next_route_us = 0;
        return;
    }
    if (now_us() >= next_route_us) {
        refresh_route();
        next_route_us = now_us() + (s_routed ? ROUTE_REFRESH_US : ROUTE_RETRY_US);
    }

    lock();
    const uint64_t now = now_us();
    uint32_t seq;
    bool due = false;
    if (s_routed) {
        ping_check_resume(&s_ping, now);
        ping_check_tick(&s_ping, now);
        due = ping_check_next(&s_ping, now, &seq);
    } else if (!s_ping.sent && now - s_ping.start_us > ROUTE_TIMEOUT_US) {
        ping_check_end(&s_ping, PING_NO_TARGET, now);
    } else {
        ping_check_tick(&s_ping, now);
    }
    unlock();
    if (due) {
        send_ping(seq);
    }
}

/* Finds the way to the gateway, a device or a group. Call it until it returns ESP_OK or ESP_ERR_TIMEOUT. */
static esp_err_t find_route(load_to_t to, const uint8_t ip[4], uint64_t start_us, ping_route_t *r)
{
    static uint64_t next_try_us;
    if (now_us() - start_us > ROUTE_TIMEOUT_US) {
        return ESP_ERR_TIMEOUT;
    }
    if (now_us() < next_try_us) {
        return ESP_ERR_NOT_FINISHED;
    }
    next_try_us = now_us() + ROUTE_RETRY_US;

    memset(r->dst_ip, 0, 4);
    esp_err_t err;
    if (load_to_group(to)) {
        esp_netif_ip_info_t info;
        err = esp_netif_get_ip_info(s_netif, &info);
        memcpy(r->src_ip, &info.ip, 4);
        load_group_route(to, r);
    } else {
        if (to == LOAD_TO_DEVICE) {
            memcpy(r->dst_ip, ip, 4);
        }
        err = esp_netif_tcpip_exec(find_target, r);
    }
    if (err == ESP_OK) {
        next_try_us = 0;
    }
    return err;
}

static void find_load_target(const load_config_t *c)
{
    lock();
    ping_route_t r = s_route;
    const uint64_t start_us = s_load.start_us;
    unlock();
    const esp_err_t err = find_route(c->to, c->ip, start_us, &r);
    const uint32_t kbps = eth_port_link_kbps();
    lock();
    if (err == ESP_ERR_TIMEOUT) {
        load_end(&s_load, LOAD_NO_TARGET, now_us());
    } else if (err == ESP_OK && kbps) {
        s_route = r;
        s_routed = true;
        load_begin(&s_load, kbps, now_us());
    }
    unlock();
}

static void recheck_load_target(const load_config_t *c)
{
    lock();
    ping_route_t r = s_route;
    unlock();
    if (c->to == LOAD_TO_GATEWAY) {
        memset(r.dst_ip, 0, 4); /* it may have changed */
    }
    const esp_err_t err = esp_netif_tcpip_exec(recheck_target, &r);
    lock();
    if (err == ESP_OK) {
        s_route = r;
    } else {
        load_end(&s_load, LOAD_NO_TARGET, now_us());
    }
    unlock();
}

static void step_load(void)
{
    static uint64_t next_check_us;
    lock();
    if (!s_online) {
        load_end(&s_load, LOAD_LINK_LOST, now_us());
    }
    const load_config_t c = s_load.config;
    const bool resolving = s_load.state == LOAD_RESOLVING;
    const unsigned due = load_due(&s_load, now_us());
    const uint32_t seq = (uint32_t)s_load.sent;
    const ping_route_t r = s_route;
    unlock();
    if (resolving) {
        find_load_target(&c);
        next_check_us = now_us() + LOAD_RECHECK_US;
        return;
    }
    if (!load_to_group(c.to) && now_us() >= next_check_us) {
        next_check_us = now_us() + LOAD_RECHECK_US;
        recheck_load_target(&c);
        return;
    }
    /* A full queue ends the burst; the rest stays due. */
    unsigned n = 0;
    while (n < due && eth_port_transmit(s_frame, load_frame_build(s_frame, &c, &r, s_id, seq + n)) == ESP_OK) {
        n++;
    }
    lock();
    load_sent(&s_load, n);
    unlock();
}

static void step_custom(void)
{
    lock();
    const custom_config_t c = s_custom.config;
    if (!(c.to_gateway ? s_online : s_link)) {
        custom_end(&s_custom, LOAD_LINK_LOST, now_us());
    }
    const bool resolving = s_custom.state == LOAD_RESOLVING;
    const uint64_t start_us = s_custom.start_us;
    const unsigned due = custom_due(&s_custom, now_us());
    ping_route_t r = s_route;
    unlock();
    if (resolving) {
        esp_err_t err = ESP_OK;
        if (c.to_gateway) {
            err = find_route(LOAD_TO_GATEWAY, NULL, start_us, &r);
        } else {
            memcpy(r.dst_mac, c.mac, 6);
        }
        lock();
        if (err == ESP_ERR_TIMEOUT) {
            custom_end(&s_custom, LOAD_NO_TARGET, now_us());
        } else if (err == ESP_OK) {
            s_route = r;
            custom_begin(&s_custom, now_us());
        }
        unlock();
        return;
    }
    if (!due) {
        return;
    }
    const size_t len = custom_frame_build(s_frame, &c, r.dst_mac, r.src_mac);
    unsigned n = 0;
    while (n < due && eth_port_transmit(s_frame, len) == ESP_OK) {
        n++;
    }
    lock();
    custom_sent(&s_custom, n, now_us());
    unlock();
}

static void sender_task(void *arg)
{
    while (true) {
        lock();
        const bool ping = ping_check_active(&s_ping), load = load_active(&s_load);
        const bool custom = custom_active(&s_custom);
        unlock();
        if (ping || load || custom) {
            if (ping) {
                step_ping();
            } else if (load) {
                step_load();
            } else {
                step_custom();
            }
            vTaskDelay(1);
        } else {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT) {
        if (id == IP_EVENT_ETH_GOT_IP) {
            s_online = true;
        } else if (id == IP_EVENT_ETH_LOST_IP) {
            s_online = false;
        }
    } else if (id == ETHERNET_EVENT_CONNECTED) {
        s_link = true;
    } else if (id == ETHERNET_EVENT_DISCONNECTED) {
        s_link = s_online = false;
        lock();
        s_devices.count = 0; /* the next link may be another network */
        unlock();
    }
}

esp_err_t packet_sender_init(esp_netif_t *netif, const uint8_t mac[6])
{
    s_netif = netif;
    memcpy(s_route.src_mac, mac, 6);
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "create lock");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "IP events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_event, NULL),
                        TAG, "link events");
    /* Below the receive (15) and sampling (10) tasks, so sending can't hide errors. */
    ESP_RETURN_ON_FALSE(xTaskCreate(sender_task, "sender", 4096, NULL, 8, &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "create task");
    return ESP_OK;
}

void packet_sender_set_mode(ping_mode_t mode)
{
    if (!s_task) {
        return;
    }
    lock();
    if (!ping_check_active(&s_ping)) {
        s_mode = mode;
    }
    unlock();
}

/* Starts a load or custom run, or a ping run if both are NULL. */
static esp_err_t start(const load_config_t *load, const custom_config_t *custom)
{
    if (router_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_task || !(custom && !custom->to_gateway ? s_link : s_online)) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    const bool ok = !ping_check_active(&s_ping) && !load_active(&s_load) && !custom_active(&s_custom);
    if (ok) {
        s_id = (uint16_t)esp_random();
        s_routed = false;
        s_latest = load ? RUN_LOAD : custom ? RUN_CUSTOM : RUN_PING;
        if (load) {
            load_start(&s_load, load, now_us());
        } else if (custom) {
            custom_start(&s_custom, custom, now_us());
        } else {
            ping_check_start(&s_ping, s_mode, now_us());
        }
    }
    unlock();
    xTaskNotifyGive(s_task);
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t packet_sender_start_ping(void)
{
    return start(NULL, NULL);
}

esp_err_t packet_sender_start_load(const load_config_t *config)
{
    return load_config_error(config) ? ESP_ERR_INVALID_ARG : start(config, NULL);
}

esp_err_t packet_sender_start_custom(const custom_config_t *config)
{
    return custom_config_error(config) ? ESP_ERR_INVALID_ARG : start(NULL, config);
}

void packet_sender_stop(void)
{
    if (s_task) {
        lock();
        ping_check_end(&s_ping, PING_STOPPED, now_us());
        load_end(&s_load, LOAD_STOPPED, now_us());
        custom_end(&s_custom, LOAD_STOPPED, now_us());
        unlock();
    }
}

void packet_sender_snapshot(ui_model_t *out)
{
    if (!s_task) {
        return;
    }
    lock();
    out->ping = s_ping;
    out->ping_mode = s_mode;
    out->load = s_load;
    out->custom = s_custom;
    out->devices = s_devices;
    out->now_us = now_us();
    unlock();
    out->link_ready = s_link;
    out->send_ready = s_online;
}

bool packet_sender_on_frame(const uint8_t *frame, size_t len)
{
    /* Cheap tests first: this sees every frame on the wire. */
    if (!s_task || router_mode() || len < 42 || frame[12] != 0x08) {
        return false;
    }
    if (frame[13] == 0x06) {
        lock();
        if (memcmp(frame + 22, s_route.src_mac, 6)) {
            device_list_learn(&s_devices, frame, len, (uint32_t)(now_us() / 1000));
        }
        unlock();
        return false;
    }
    if (frame[13] != 0x00 || frame[23] != 1 || memcmp(frame, s_route.src_mac, 6)) {
        return false;
    }
    uint16_t seq;
    lock();
    const bool ours = s_routed && ping_reply_parse(frame, len, &s_route, s_id, &seq);
    if (ours) {
        if (s_latest == RUN_LOAD) {
            load_answered(&s_load, now_us());
        } else {
            ping_check_reply(&s_ping, seq, now_us());
        }
    }
    unlock();
    return ours;
}

void packet_sender_rx_errors(uint32_t count)
{
    if (s_task && count) {
        lock();
        ping_check_rx_errors(&s_ping, count, now_us());
        unlock();
    }
}
