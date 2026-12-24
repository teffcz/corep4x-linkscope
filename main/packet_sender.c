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

#define ROUTE_RETRY_US    100000
#define ROUTE_REFRESH_US  1000000 /* the gateway may change during a long run */
#define ROUTE_TIMEOUT_US  2000000
#define QUEUE_FULL_TRIES  20

static const char *TAG = "sender";

static esp_netif_t *s_netif;
static TaskHandle_t s_task;
static atomic_bool s_online; /* the link is up and we have an address */

/* s_lock guards these. */
static SemaphoreHandle_t s_lock;
static ping_check_t s_ping;
static ping_mode_t s_mode;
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

/* Runs in the TCP/IP task, which owns the ARP table. */
static esp_err_t find_gateway(void *ctx)
{
    ping_route_t *r = ctx;
    struct netif *n = esp_netif_get_netif_impl(s_netif);
    if (!n || ip4_addr_isany(netif_ip4_addr(n)) || ip4_addr_isany(netif_ip4_gw(n))) {
        return ESP_ERR_NOT_FOUND;
    }
    memcpy(r->src_ip, netif_ip4_addr(n), 4);
    memcpy(r->dst_ip, netif_ip4_gw(n), 4);
    struct eth_addr *mac;
    const ip4_addr_t *ip;
    if (etharp_find_addr(n, netif_ip4_gw(n), &mac, &ip) < 0) {
        etharp_request(n, netif_ip4_gw(n));
        return ESP_ERR_NOT_FINISHED;
    }
    memcpy(r->dst_mac, mac, 6);
    return ESP_OK;
}

static void refresh_route(void)
{
    lock();
    ping_route_t r = s_route;
    unlock();
    const esp_err_t err = esp_netif_tcpip_exec(find_gateway, &r);
    lock();
    if (err == ESP_OK) {
        s_route = r;
        s_routed = true;
    } else if (memcmp(r.dst_ip, s_route.dst_ip, 4) || memcmp(r.src_ip, s_route.src_ip, 4)) {
        s_routed = false; /* the addresses changed; an expired ARP entry alone doesn't matter */
    }
    unlock();
}

static void send_ping(uint32_t seq)
{
    static uint8_t frame[FRAME_LARGE] __attribute__((aligned(4)));
    lock();
    const size_t len = ping_frame_build(frame, seq % PING_SIZES == PING_LARGE ? FRAME_LARGE : FRAME_SMALL,
                                        &s_route, s_id, (uint16_t)seq);
    unlock();
    esp_err_t err;
    for (int i = 0; (err = eth_port_transmit(frame, len)) == ESP_ERR_NO_MEM && i < QUEUE_FULL_TRIES; i++) {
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

static void step(void)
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

static void sender_task(void *arg)
{
    while (true) {
        lock();
        const bool active = ping_check_active(&s_ping);
        unlock();
        if (active) {
            step();
            vTaskDelay(1);
        } else {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_ETH_GOT_IP) {
        s_online = true;
    } else if (base == IP_EVENT ? id == IP_EVENT_ETH_LOST_IP : id == ETHERNET_EVENT_DISCONNECTED) {
        s_online = false;
    }
}

esp_err_t packet_sender_init(esp_netif_t *netif, const uint8_t mac[6])
{
    s_netif = netif;
    memcpy(s_route.src_mac, mac, 6);
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "create lock");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "IP events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, on_event, NULL),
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

esp_err_t packet_sender_start(void)
{
    if (!s_task || !s_online) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    const bool ok = !ping_check_active(&s_ping);
    if (ok) {
        s_id = (uint16_t)esp_random();
        s_routed = false;
        ping_check_start(&s_ping, s_mode, now_us());
    }
    unlock();
    xTaskNotifyGive(s_task);
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void packet_sender_stop(void)
{
    if (s_task) {
        lock();
        ping_check_end(&s_ping, PING_STOPPED, now_us());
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
    out->now_us = now_us();
    unlock();
    out->ping_ready = s_online;
}

bool packet_sender_on_frame(const uint8_t *frame, size_t len)
{
    /* Cheap test first: this sees every frame on the wire. */
    if (!s_task || len < 42 || frame[12] != 0x08 || frame[13] != 0x00 || frame[23] != 1) {
        return false;
    }
    uint16_t seq;
    lock();
    const bool ours = s_routed && ping_reply_parse(frame, len, &s_route, s_id, &seq);
    if (ours) {
        ping_check_reply(&s_ping, seq, now_us());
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
