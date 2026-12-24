#include "router.h"

#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "dhcpserver/dhcpserver.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "eth_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "vlan_tag.h"
#include "wifi_ap.h"
#include "wifi_host.h"
#include "wifi_sta.h"

#define NVS_NAMESPACE   "linkscope"
#define STEP_MS         100
#define MAX_CLIENTS     32
#define RESTART_WAIT_MS 200 /* lets the console print before the restart */
#define MODULE_DRAIN_MS 300 /* enable line low: lets the module's supply run down */
#define MODULE_SETTLE_MS 100 /* after the release, before the line is checked */
/* The router task also brings up the Wi-Fi module, which needs more stack than the VLAN work. */
#define ROUTER_STACK    8192
/* Station-list calls that must fail in a row before the Wi-Fi module counts as lost (one call per second). */
#define LOST_AFTER_FAILS 3

static const char *TAG = "router";

/* Set just before a restart into router mode. RTC memory survives a software reset, not a power cut. */
static RTC_NOINIT_ATTR uint32_t s_marker;

static bool s_mode;
static bool s_has_saved;
static router_config_t s_saved;

/* Set by router_init(). s_served is the VLAN netif, or the access point's netif once the router task has brought
 * up Wi-Fi; it stays NULL until then. */
static esp_netif_t *s_upstream, *s_served;
static uint8_t s_mac[6];
static router_config_t s_cfg;
/* The Wi-Fi password in use: always valid after router_boot(). Written by the boot code and the action task;
 * read by the screen through router_snapshot(). */
static portMUX_TYPE s_password_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_password[ROUTER_PASSWORD_SIZE];
static esp_netif_inherent_config_t s_served_base;
static esp_netif_driver_ifconfig_t s_served_driver;
static SemaphoreHandle_t s_serve_lock; /* held around the served netif's start, stop and receive */
static bool s_serving;                 /* guarded by s_serve_lock */
/* DNS server, network order, 0 for none. Guarded by s_serve_lock. s_offered_dns is what the served DHCP
 * server offers; s_dns_seen is the upstream's last value, so a change is reported once. */
static uint32_t s_offered_dns;
static uint32_t s_dns_seen;
/* The DNS server and subnet of the last successful start. Wi-Fi upstream with cable served: a change bounces the link
 * so the wired clients renew. Guarded by s_serve_lock. */
static bool s_have_last;
static uint32_t s_last_dns;
static uint8_t s_last_subnet;

static atomic_bool s_link;
/* Set on the event task when the module reports a transport failure, or re-initialises after bring-up. */
static atomic_bool s_module_lost;
/* Wi-Fi unavailable: the module did not come up, or was lost while serving. Set and read by the router task
 * only. It holds until the router is stopped or restarted: nothing is retried. */
static bool s_wifi_down;
static atomic_bool s_dropped;          /* a disconnect came since the router task last looked: link down for one step */
static atomic_bool s_probing;          /* a DHCP check is running: offers are looked for */
static atomic_uint_least32_t s_xid;    /* of the running check */
static atomic_uint_least32_t s_offer_from;
/* Counted on the upstream side, so they include LinkScope's own traffic. */
static atomic_uint_least32_t s_to_up_bytes;   /* sent by the upstream netif */
static atomic_uint_least32_t s_from_up_bytes; /* unicast frames for us, received on the upstream side */

/* The router task writes the status; the screen and console read it. */
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static ui_router_t s_status;

/* MACs of the clients the served DHCP server has given an address, from the event task. */
static portMUX_TYPE s_clients_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_client_macs[MAX_CLIENTS][6];
static unsigned s_client_count;

/* Wi-Fi upstream. The saved list is loaded by router_boot() before the router task starts, and changed only by the
 * router task. s_join and the scan results are the router task's alone. */
#define REQUEST_SLOTS 4
static router_saved_t s_nets;
static router_net_t s_seen[ROUTER_SEEN_MAX];
static unsigned s_seen_count;
static router_join_t s_join;
static esp_netif_t *s_station;
/* Requests from other tasks, made in router_boot() so they can be queued before the router task exists. NULL outside
 * router mode, where requests are dropped. */
static QueueHandle_t s_requests;

typedef enum { REQ_CHANGE, REQ_RESCAN, REQ_JOIN, REQ_FORGET, REQ_UP } request_kind_t;
typedef struct {
    request_kind_t kind;
    bool has_password;   /* false: the saved password, or open */
    char ssid[ROUTER_NET_SSID];
    char password[ROUTER_NET_PASSWORD];
} wifi_request_t;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The VLAN the tester is set to, from the same setting eth_port keeps. */
static uint16_t tester_vlan(void)
{
    nvs_handle_t nvs;
    uint16_t vlan = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u16(nvs, "vlan", &vlan);
        nvs_close(nvs);
    }
    return vlan <= VLAN_MAX ? vlan : 0;
}

/* Only settings that pass router_config_error() count as saved. */
static bool load_settings(router_config_t *c)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return false;
    }
    uint16_t served, upstream;
    uint8_t wifi = 0, up_wifi = 0; /* absent in settings saved before Wi-Fi: cable */
    const bool found = nvs_get_u16(nvs, "r_served", &served) == ESP_OK
                       && nvs_get_u16(nvs, "r_up", &upstream) == ESP_OK;
    if (found) {
        nvs_get_u8(nvs, "r_wifi", &wifi);
        nvs_get_u8(nvs, "r_upwifi", &up_wifi);
    }
    nvs_close(nvs);
    if (!found) {
        return false;
    }
    const router_config_t loaded = { .served = served, .upstream = upstream, .wifi = wifi != 0,
                                     .up_wifi = up_wifi != 0 };
    if (router_config_error(&loaded)) {
        return false;
    }
    *c = loaded;
    return true;
}

static esp_err_t save_settings(const router_config_t *c)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "open settings");
    esp_err_t err = nvs_set_u16(nvs, "r_served", c->served);
    if (err == ESP_OK) {
        err = nvs_set_u16(nvs, "r_up", c->upstream);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "r_wifi", c->wifi ? 1 : 0);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, "r_upwifi", c->up_wifi ? 1 : 0);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

/* The saved Wi-Fi networks. A blob of the wrong size, or one that fails router_saved_clean(), gives an empty list. */
static void load_networks(void)
{
    memset(&s_nets, 0, sizeof(s_nets));
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    router_saved_t loaded;
    size_t len = sizeof(loaded);
    if (nvs_get_blob(nvs, "r_nets", &loaded, &len) == ESP_OK && len == sizeof(loaded)) {
        s_nets = loaded;
    }
    nvs_close(nvs);
    router_saved_clean(&s_nets);
}

static esp_err_t save_networks(void)
{
    nvs_handle_t nvs;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs), TAG, "open networks");
    esp_err_t err = nvs_set_blob(nvs, "r_nets", &s_nets, sizeof(s_nets));
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saved networks not written: %s", esp_err_to_name(err));
    }
    return err;
}

/* Makes a new password, keeps it in RAM and saves it. A failed save still leaves a valid password in use. */
static void make_password(void)
{
    uint8_t random[8];
    char password[ROUTER_PASSWORD_SIZE];
    esp_fill_random(random, sizeof(random));
    router_password_make(random, password);

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, "r_pass", password);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "password not saved: %s", esp_err_to_name(err));
    }

    taskENTER_CRITICAL(&s_password_mux);
    memcpy(s_password, password, sizeof(password));
    taskEXIT_CRITICAL(&s_password_mux);
}

/* Reads the saved password. Makes a new one if none is saved or the saved one is not in the generated form. */
static void load_password(void)
{
    char saved[ROUTER_PASSWORD_SIZE] = "";
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof(saved);
        nvs_get_str(nvs, "r_pass", saved, &len);
        nvs_close(nvs);
    }
    if (router_password_ok(saved)) {
        memcpy(s_password, saved, sizeof(saved));
    } else {
        ESP_LOGI(TAG, "making a new Wi-Fi password");
        make_password();
    }
}

void router_module_off(void)
{
    /* The line is the module's reset and also the enable of its 3.3 V regulator. It is driven low until the supply
     * has drained, then released: the module's own pull-down keeps it off. esp_hosted drives the pin itself when
     * Wi-Fi starts. */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_WIFI_EN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err == ESP_OK) {
        err = gpio_set_level(BOARD_WIFI_EN, 0);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(MODULE_DRAIN_MS));
        io.mode = GPIO_MODE_INPUT;         /* released, and still readable */
        err = gpio_config(&io);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(MODULE_SETTLE_MS));
        /* A module that is still powered pulls the line up: then it is held low after all. */
        if (gpio_get_level(BOARD_WIFI_EN)) {
            ESP_LOGW(TAG, "Wi-Fi module still powered after release, holding the line low");
            io.mode = GPIO_MODE_OUTPUT;
            err = gpio_config(&io);
            if (err == ESP_OK) {
                err = gpio_set_level(BOARD_WIFI_EN, 0);
            }
        } else {
            ESP_LOGI(TAG, "Wi-Fi module off, line released");
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi module enable pin: %s", esp_err_to_name(err));
    }
}

void router_boot(void)
{
    const uint32_t marker = s_marker;
    s_has_saved = load_settings(&s_saved);
    s_mode = router_boot_wanted(esp_reset_reason() == ESP_RST_SW, marker) && s_has_saved;
    if (!s_mode) {
        s_marker = 0;
    }
    if (s_mode) {
        load_networks();
        s_requests = xQueueCreate(REQUEST_SLOTS, sizeof(wifi_request_t));
        if (!s_requests) {
            ESP_LOGE(TAG, "Wi-Fi requests not queued: out of memory");
        }
    }
    load_password();
    /* Powered off on every boot: nothing starts the module here, and it must not broadcast on its own. */
    router_module_off();
    if (s_mode) {
        ESP_LOGI(TAG, "starting in router mode: served %u, upstream %u, wifi %d",
                 s_saved.served, s_saved.upstream, s_saved.wifi);
    }
}

bool router_mode(void)
{
    return s_mode;
}

router_config_t router_config(void)
{
    if (s_has_saved) {
        return s_saved;
    }
    return (router_config_t) { .served = 0, .upstream = tester_vlan() };
}

static void restart_after(void)
{
    vTaskDelay(pdMS_TO_TICKS(RESTART_WAIT_MS));
    esp_restart();
}

esp_err_t router_start_mode(const router_config_t *c)
{
    const char *problem = router_config_error(c);
    if (problem) {
        ESP_LOGE(TAG, "not started: %s", problem);
        return ESP_ERR_INVALID_ARG;
    }
    ESP_RETURN_ON_ERROR(save_settings(c), TAG, "save settings");
    if (c->wifi && !router_password_ok(s_password)) {
        make_password();
    }
    s_saved = *c;
    s_has_saved = true;
    s_marker = ROUTER_BOOT_MARKER;
    router_module_off();
    ESP_LOGI(TAG, "restarting into router mode");
    restart_after();
    return ESP_OK;
}

void router_stop_mode(void)
{
    s_marker = 0;
    /* The module is not reset here: its driver is still running, and cutting it off fills the log with SDIO errors
     * and was seen to fault the restart. router_boot() powers it off a moment later. */
    ESP_LOGI(TAG, "restarting as the tester");
    restart_after();
}

void router_new_password(void)
{
    if (s_mode) {
        ESP_LOGW(TAG, "password not changed: the router is running");
        return;
    }
    make_password();
}

static void format_ip(char *out, size_t len, uint32_t host_order)
{
    snprintf(out, len, "%u.%u.%u.%u", (unsigned)(host_order >> 24), (unsigned)(host_order >> 16 & 0xff),
             (unsigned)(host_order >> 8 & 0xff), (unsigned)(host_order & 0xff));
}

void router_snapshot(ui_router_t *out, uint16_t port_vlan, const uint8_t mac[6])
{
    memset(out, 0, sizeof(*out));
    if (s_mode) {
        taskENTER_CRITICAL(&s_status_mux);
        *out = s_status;
        taskEXIT_CRITICAL(&s_status_mux);
    }
    out->on = s_mode;
    out->config = s_has_saved ? s_saved : (router_config_t) { .served = 0, .upstream = port_vlan };
    router_ssid(mac, out->ssid);
    taskENTER_CRITICAL(&s_password_mux);
    memcpy(out->password, s_password, sizeof(out->password));
    taskEXIT_CRITICAL(&s_password_mux);
}

/* Frames for this port's own stack: broadcast, multicast, or our address. */
static bool for_us(const uint8_t *f, size_t len)
{
    return len >= 6 && ((f[0] & 1) || !memcmp(f, s_mac, 6));
}

static esp_err_t served_transmit(void *handle, void *frame, size_t len)
{
    if (s_cfg.up_wifi) {
        /* Sent to the clients: traffic from the upstream. */
        atomic_fetch_add(&s_from_up_bytes, (uint32_t)len);
    }
    return eth_port_transmit_vlan(s_cfg.served, frame, len);
}

void router_count_to_upstream(size_t len)
{
    atomic_fetch_add(&s_to_up_bytes, (uint32_t)len);
}

static void served_free_rx(void *handle, void *buf)
{
    free(buf);
}

/* Runs in the EMAC receive task. Owns buf. */
void router_on_frame(uint8_t *buf, size_t len)
{
    switch (router_sort(buf, &len, &s_cfg)) {
    case ROUTER_SIDE_UPSTREAM:
        if (for_us(buf, len)) {
            if (!(buf[0] & 1)) {
                atomic_fetch_add(&s_from_up_bytes, (uint32_t)len);
            }
            esp_netif_receive(s_upstream, buf, len, NULL);
        } else {
            free(buf);
        }
        return;
    case ROUTER_SIDE_SERVED:
        break;
    default:
        free(buf);
        return;
    }

    if (atomic_load(&s_probing)) {
        const uint32_t offer = router_probe_reply(buf, len, s_mac, atomic_load(&s_xid));
        if (offer) {
            atomic_store(&s_offer_from, offer);
        }
    }
    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    if (s_serving && for_us(buf, len)) {
        if (s_cfg.up_wifi && !(buf[0] & 1)) {
            /* Unicast from the clients: traffic to the upstream. */
            atomic_fetch_add(&s_to_up_bytes, (uint32_t)len);
        }
        esp_netif_receive(s_served, buf, len, NULL);
    } else {
        free(buf);
    }
    xSemaphoreGive(s_serve_lock);
}

static void clear_clients(void)
{
    taskENTER_CRITICAL(&s_clients_mux);
    s_client_count = 0;
    taskEXIT_CRITICAL(&s_clients_mux);
}

static void on_client(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const ip_event_assigned_ip_to_client_t *e = data;
    if (e->esp_netif != s_served) {
        return;
    }
    taskENTER_CRITICAL(&s_clients_mux);
    bool known = false;
    for (unsigned i = 0; i < s_client_count; i++) {
        known |= !memcmp(s_client_macs[i], e->mac, 6);
    }
    if (!known && s_client_count < MAX_CLIENTS) {
        memcpy(s_client_macs[s_client_count++], e->mac, 6);
    }
    taskEXIT_CRITICAL(&s_clients_mux);
}

static void on_link(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == ETHERNET_EVENT_DISCONNECTED) {
        atomic_store(&s_dropped, true);
    }
    atomic_store(&s_link, id == ETHERNET_EVENT_CONNECTED);
}

/* Module events, from the event task. Registered only after bring-up, so the first start does not count. */
static void on_module(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    atomic_store(&s_module_lost, true);
}

/* Drops the clients among the first n that no longer hold an address, so their places are free again. Only
 * the router task removes entries, so the first n are still the ones it looked up. Entries the event task
 * added since then are kept. */
static void forget_gone(const esp_netif_pair_mac_ip_t *pairs, unsigned n)
{
    taskENTER_CRITICAL(&s_clients_mux);
    if (s_client_count >= n) {
        unsigned kept = 0;
        for (unsigned i = 0; i < n; i++) {
            if (pairs[i].ip.addr != 0) {
                memmove(s_client_macs[kept++], s_client_macs[i], 6);
            }
        }
        const unsigned added = s_client_count - n;
        if (added) {
            memmove(s_client_macs[kept], s_client_macs[n], added * 6);
        }
        s_client_count = kept + added;
    }
    taskEXIT_CRITICAL(&s_clients_mux);
}

/* Clients that still hold an address on the served network. Runs in the router task. */
static unsigned count_clients(void)
{
    static esp_netif_pair_mac_ip_t pairs[MAX_CLIENTS];
    taskENTER_CRITICAL(&s_clients_mux);
    const unsigned n = s_client_count;
    for (unsigned i = 0; i < n; i++) {
        memcpy(pairs[i].mac, s_client_macs[i], 6);
        memset(&pairs[i].ip, 0, sizeof(pairs[i].ip));
    }
    taskEXIT_CRITICAL(&s_clients_mux);
    if (!n || esp_netif_dhcps_get_clients_by_mac(s_served, (int)n, pairs) != ESP_OK) {
        return 0;
    }
    unsigned count = 0;
    for (unsigned i = 0; i < n; i++) {
        count += pairs[i].ip.addr != 0;
    }
    forget_gone(pairs, n);
    return count;
}

/* Serves 192.168.subnet.0/24 on the served VLAN and NATs it to the upstream. Runs in the router task.
 * The DHCP server must be stopped to change the address, and it is started by hand once the netif is up:
 * starting the netif alone leaves a stopped server stopped. */
static esp_err_t serve_start(uint8_t subnet)
{
    if (!s_served) {
        return ESP_ERR_INVALID_STATE; /* Wi-Fi was not brought up */
    }
    esp_netif_ip_info_t info = { 0 };
    info.ip.addr = htonl(ROUTER_IP(192, 168, subnet, 1));
    info.gw.addr = info.ip.addr;
    info.netmask.addr = htonl(0xffffff00u);
    /* The upstream has no DNS server while its address is 0.0.0.0, which esp_netif reports as ESP_OK. */
    esp_netif_dns_info_t dns = { 0 };
    uint32_t dns_addr = 0;
    if (esp_netif_get_dns_info(s_upstream, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK && !ESP_IP_IS_ANY(dns.ip)) {
        dns_addr = dns.ip.u_addr.ip4.addr;
    }
    const bool have_dns = dns_addr != 0;
    if (!have_dns) {
        ESP_LOGW(TAG, "upstream has no DNS server; served clients get none");
    }

    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    clear_clients();
    const char *step = "stop the DHCP server";
    esp_err_t err = esp_netif_dhcps_stop(s_served);
    if (err == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        step = "set the address";
        err = esp_netif_set_ip_info(s_served, &info);
    }
    if (err == ESP_OK && have_dns) {
        step = "set the DNS server";
        err = esp_netif_set_dns_info(s_served, ESP_NETIF_DNS_MAIN, &dns);
    }
    if (err == ESP_OK) {
        /* The offer option can only change while the server is stopped. Without it, a DNS server left from
         * an earlier start is not offered. */
        step = "set the DNS offer";
        uint8_t offer = have_dns ? OFFER_DNS : 0;
        err = esp_netif_dhcps_option(s_served, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                     &offer, sizeof(offer));
    }
    if (err == ESP_OK && s_cfg.wifi) {
        /* The access point's netif is started by its own Wi-Fi event handler, after the address above is set. */
        step = "start the access point";
        err = wifi_ap_start();
    } else if (err == ESP_OK) {
        step = "start the netif";
        esp_netif_action_start(s_served, NULL, 0, NULL);
        if (!esp_netif_is_netif_up(s_served)) {
            err = ESP_ERR_INVALID_STATE;
        }
    }
    if (err == ESP_OK && !s_cfg.wifi) {
        /* Starting may have taken the MAC from the base config, or from the default. Make sure it's ours. */
        step = "set the MAC address";
        uint8_t mac[6];
        if (esp_netif_get_mac(s_served, mac) != ESP_OK || memcmp(mac, s_mac, 6)) {
            err = esp_netif_set_mac(s_served, s_mac);
        }
    }
    if (err == ESP_OK) {
        step = "start the DHCP server";
        err = esp_netif_dhcps_start(s_served);
        if (err == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
            err = ESP_OK;
        }
    }
    if (err == ESP_OK) {
        step = "enable NAT";
        err = esp_netif_napt_enable(s_served);
    }
    bool relink = false;
    if (err == ESP_OK) {
        s_serving = true;
        s_offered_dns = dns_addr;
        s_dns_seen = dns_addr;
        /* Wired clients keep the old address and DNS server until they renew: only a new network asks them to. */
        relink = s_cfg.up_wifi && !s_cfg.wifi && s_have_last && (dns_addr != s_last_dns || subnet != s_last_subnet);
        s_have_last = true;
        s_last_dns = dns_addr;
        s_last_subnet = subnet;
    } else {
        ESP_LOGE(TAG, "served network not started: could not %s: %s", step, esp_err_to_name(err));
        if (s_cfg.wifi) {
            wifi_ap_stop();
        } else {
            esp_netif_action_stop(s_served, NULL, 0, NULL);
        }
    }
    xSemaphoreGive(s_serve_lock);
    if (relink) {
        /* The link drops and comes back: the router sees it, stops serving and serves again, and then the network
         * is the same as last time, so nothing bounces again. */
        ESP_LOGI(TAG, "upstream network changed: renegotiating the link so clients renew");
        const esp_err_t renego = eth_port_renegotiate();
        if (renego != ESP_OK) {
            ESP_LOGW(TAG, "link not renegotiated: %s", esp_err_to_name(renego));
        }
    }
    return err;
}

static void serve_stop(void)
{
    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    s_serving = false;
    if (!s_cfg.wifi) {
        esp_netif_action_stop(s_served, NULL, 0, NULL);
    }
    xSemaphoreGive(s_serve_lock);
    if (s_cfg.wifi) {
        wifi_ap_stop(); /* outside the lock: it waits for the module */
    }
}

/* Keeps the served DHCP server offering the upstream's DNS server. Runs in the router task once a second.
 * On the VLAN, a new non-zero address is set on the running server, which takes it without a restart. Going to or
 * from none needs the offer option, which only changes while the server is stopped. Returns true if serving must
 * restart so that its clients take the new server: always for the Wi-Fi upstream, and for the Wi-Fi access point.
 * Going to none (cable out) never restarts. */
static bool track_dns(void)
{
    esp_netif_dns_info_t dns = { 0 };
    uint32_t want = 0;
    if (esp_netif_get_dns_info(s_upstream, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK && !ESP_IP_IS_ANY(dns.ip)) {
        want = dns.ip.u_addr.ip4.addr;
    }

    bool restart = false;
    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    if (s_serving && want != s_dns_seen) {
        s_dns_seen = want;
        if (s_cfg.wifi || s_cfg.up_wifi) {
            /* Restarting serving sets the new server and the offer; clients then renew, see serve_start(). */
            restart = want != 0 && want != s_offered_dns;
        } else if (want && s_offered_dns) {
            esp_netif_dns_info_t info = { 0 };
            info.ip.type = ESP_IPADDR_TYPE_V4;
            info.ip.u_addr.ip4.addr = want;
            if (esp_netif_set_dns_info(s_served, ESP_NETIF_DNS_MAIN, &info) == ESP_OK) {
                s_offered_dns = want;
            } else {
                ESP_LOGW(TAG, "could not update the DNS server offered to clients");
            }
        } else {
            ESP_LOGW(TAG, "upstream DNS server %s; clients keep the old setting until serving restarts",
                     want ? "appeared" : "went away");
        }
    }
    xSemaphoreGive(s_serve_lock);
    return restart;
}

/* Sends one DHCPDISCOVER on the served VLAN, to find out whether another server answers there. */
static void send_probe(uint32_t xid)
{
    static uint8_t s_probe[ROUTER_PROBE_LEN];
    router_probe_write(s_probe, s_mac, xid);
    if (eth_port_transmit_vlan(s_cfg.served, s_probe, ROUTER_PROBE_LEN) != ESP_OK) {
        ESP_LOGW(TAG, "probe not queued");
    }
}

/* Stops serving on the router's side only: no call to the module, which may be gone. Runs in the router task. */
static void serve_abandon(void)
{
    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    s_serving = false;
    xSemaphoreGive(s_serve_lock);
}

/* The Wi-Fi network is off until the router is stopped or restarted: the module did not come up, or was lost.
 * The module is powered off, so it cannot go on broadcasting. Runs in the router task. */
static void wifi_down(router_serve_t *serve, const char *why)
{
    s_wifi_down = true;
    serve->state = ROUTER_NO_WIFI;
    router_module_off();
    ESP_LOGE(TAG, "Wi-Fi network off until the router is stopped: %s", why);
}

/* Watches the module for loss. Registered only after bring-up, so the first start does not count. */
static esp_err_t watch_module(void)
{
    esp_err_t err = esp_event_handler_register(ESP_HOSTED_EVENT, ESP_HOSTED_EVENT_TRANSPORT_FAILURE, on_module, NULL);
    if (err == ESP_OK) {
        err = esp_event_handler_register(ESP_HOSTED_EVENT, ESP_HOSTED_EVENT_CP_INIT, on_module, NULL);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "module events not watched: %s", esp_err_to_name(err));
    }
    return err;
}

/* Brings up the access point's netif, and then watches the module for loss. Runs once, in the router task. */
static esp_err_t wifi_bring_up(void)
{
    char ssid[ROUTER_SSID_SIZE];
    char password[ROUTER_PASSWORD_SIZE];
    router_ssid(s_mac, ssid);
    taskENTER_CRITICAL(&s_password_mux);
    memcpy(password, s_password, sizeof(password));
    taskEXIT_CRITICAL(&s_password_mux);
    esp_err_t err = wifi_host_start();
    if (err == ESP_OK) {
        err = wifi_ap_init(ssid, password, &s_served);
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi network %s", ssid);
        err = watch_module();
    } else {
        ESP_LOGE(TAG, "Wi-Fi network not available: %s", esp_err_to_name(err));
    }
    return err;
}

/* Brings up the station and makes it the upstream. Until this returns ESP_OK the upstream has no address. */
static esp_err_t upstream_wifi_up(void)
{
    esp_err_t err = wifi_sta_init(&s_station);
    if (err == ESP_OK) {
        err = watch_module();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi upstream not available: %s", esp_err_to_name(err));
        return err;
    }
    s_upstream = s_station;
    err = esp_netif_set_default_netif(s_station);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "station not made the default netif: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

/* Counts a failed call to the Wi-Fi module on the upstream side. Not connected and connect-in-progress answers are
 * normal while joining, so they do not count. Runs in the router task. */
static void upstream_call(esp_err_t err, router_serve_t *serve, unsigned *fails)
{
    if (err == ESP_OK) {
        *fails = 0;
        return;
    }
    if (err == ESP_ERR_WIFI_NOT_CONNECT || err == ESP_ERR_WIFI_STATE) {
        return;
    }
    if (++*fails >= LOST_AFTER_FAILS) {
        serve_abandon();
        wifi_down(serve, "the module stopped answering");
    }
}

/* Counts a failed station-list call. Returns the clients, or 0 if the call failed. Runs in the router task. */
static unsigned wifi_clients(router_serve_t *serve, unsigned *fails)
{
    unsigned n = 0;
    if (wifi_ap_clients(&n) == ESP_OK) {
        *fails = 0;
        return n;
    }
    if (++*fails >= LOST_AFTER_FAILS) {
        serve_abandon();
        wifi_down(serve, "the module stopped answering");
    }
    return 0;
}

/* Scans and keeps the result. A failed scan leaves the list empty; the join rules still hear that the scan ended. */
static esp_err_t scan_networks(void)
{
    const esp_err_t err = wifi_sta_scan(s_seen, ROUTER_SEEN_MAX, &s_seen_count);
    if (err != ESP_OK) {
        s_seen_count = 0;
    }
    ESP_LOGI(TAG, "Wi-Fi scan: %u networks", s_seen_count);
    return err;
}

/* Stops serving and forgets the serve state, so the next start begins the check again. Runs in the router task. */
static void stop_serving(router_serve_t *serve, unsigned *clients)
{
    xSemaphoreTake(s_serve_lock, portMAX_DELAY);
    const bool serving = s_serving;
    xSemaphoreGive(s_serve_lock);
    if (serving) {
        serve_stop();
    }
    *serve = (router_serve_t) { 0 };
    *clients = 0;
}

/* One request from another task. Runs in the router task. */
static void handle_request(const wifi_request_t *r, router_serve_t *serve, unsigned *clients, uint32_t now)
{
    switch (r->kind) {
    case REQ_CHANGE:
        wifi_sta_disconnect();
        stop_serving(serve, clients);
        router_join_rescan(&s_join);
        break;
    case REQ_RESCAN:
        router_join_rescan_keep(&s_join);
        break;
    case REQ_JOIN: {
        const int i = router_saved_find(&s_nets, r->ssid);
        const char *password = r->has_password ? r->password : (i >= 0 ? s_nets.net[i].password : "");
        stop_serving(serve, clients);
        router_join_user(&s_join, r->ssid, password, now);
        break;
    }
    case REQ_FORGET: {
        const int i = router_saved_find(&s_nets, r->ssid);
        if (i >= 0) {
            router_saved_forget(&s_nets, (unsigned)i);
            router_join_forgot(&s_join, (unsigned)i);
            save_networks();
        }
        break;
    }
    case REQ_UP: {
        const int i = router_saved_find(&s_nets, r->ssid);
        if (i > 0) {
            router_saved_up(&s_nets, (unsigned)i);
            router_join_moved_up(&s_join, (unsigned)i);
            save_networks();
        }
        break;
    }
    }
}

/* Handles the requests queued so far. Requests are dropped while the Wi-Fi upstream is off. */
static void drain_requests(router_serve_t *serve, unsigned *clients, uint32_t now)
{
    wifi_request_t r;
    while (s_requests && xQueueReceive(s_requests, &r, 0) == pdTRUE) {
        if (!s_wifi_down) {
            handle_request(&r, serve, clients, now);
        }
    }
}

/* One step of the join rules, and its action. A scan, a connect or a save takes time, so the loop's wake time is
 * reset afterwards: the loop must not catch up on it. The password is never logged. */
static void wifi_join_step(router_serve_t *serve, unsigned *fails, bool *scanned, uint32_t now, TickType_t *wake)
{
    router_join_in_t in = {
        .saved = &s_nets,
        .seen = s_seen,
        .seen_count = s_seen_count,
        .scan_done = *scanned,
        .joined = wifi_sta_joined(),
        .fail = wifi_sta_take_failure(),
    };
    *scanned = false;
    switch (router_join_step(&s_join, &in, now)) {
    case ROUTER_JOIN_SCAN:
        upstream_call(scan_networks(), serve, fails);
        *scanned = true;
        break;
    case ROUTER_JOIN_CONNECT:
        if (s_join.state == ROUTER_WIFI_REJOINING && wifi_sta_associated()) {
            /* Associated, still getting its address: a new connect would tear it down. The give-up after 30 s
             * still moves the search on. */
            break;
        }
        ESP_LOGI(TAG, "joining %s", s_join.target.ssid);
        if (wifi_sta_connect(s_join.target.ssid, s_join.target.password) != ESP_OK) {
            ESP_LOGW(TAG, "join of %s did not start", s_join.target.ssid);
        }
        break;
    case ROUTER_JOIN_SAVE:
        router_saved_add(&s_nets, s_join.target.ssid, s_join.target.password);
        ESP_LOGI(TAG, "saved Wi-Fi network %s", s_join.target.ssid);
        save_networks();
        break;
    default:
        return;
    }
    *wake = xTaskGetTickCount();
}

/* The Wi-Fi part of the status. */
static void fill_wifi_status(ui_router_t *st, int8_t rssi)
{
    st->wifi_state = s_join.state;
    memcpy(st->joined_ssid, s_join.target.ssid, sizeof(st->joined_ssid));
    st->rssi = rssi;
    st->net_count = (uint8_t)s_seen_count;
    memcpy(st->nets, s_seen, s_seen_count * sizeof(s_seen[0]));
    st->saved_count = s_nets.count;
    for (unsigned i = 0; i < s_nets.count; i++) {
        memcpy(st->saved[i], s_nets.net[i].ssid, sizeof(st->saved[i]));
    }
}

static void router_task(void *arg)
{
    static ui_router_t st; /* too big for the task's stack */
    router_serve_t serve = { 0 };
    TickType_t wake;
    uint32_t rate_ms = now_ms(), rx_last = 0, tx_last = 0;
    uint32_t rx_kbps = 0, tx_kbps = 0;
    unsigned clients = 0, client_fails = 0, up_fails = 0;
    bool stack_logged = false;
    bool scanned = false;
    int8_t rssi = 0;

    if (s_cfg.wifi || s_cfg.up_wifi) {
        /* Bring-up takes seconds: the screen reads as starting until it is done. */
        serve.state = ROUTER_STARTING;
        taskENTER_CRITICAL(&s_status_mux);
        memset(&s_status, 0, sizeof(s_status));
        s_status.on = true;
        s_status.state = ROUTER_STARTING;
        taskEXIT_CRITICAL(&s_status_mux);
        const esp_err_t up = s_cfg.wifi ? wifi_bring_up() : upstream_wifi_up();
        if (up != ESP_OK) {
            wifi_down(&serve, "bring-up failed");
        }
    }
    /* Bring-up may have taken seconds; the loop must not try to catch up on them. */
    wake = xTaskGetTickCount();
    ESP_LOGI(TAG, "router task stack left: %u words", (unsigned)uxTaskGetStackHighWaterMark(NULL));

    while (true) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STEP_MS));
        const uint32_t now = now_ms();
        const router_state_t before = serve.state;

        if ((s_cfg.wifi || s_cfg.up_wifi) && !s_wifi_down && atomic_exchange(&s_module_lost, false)) {
            serve_abandon();
            wifi_down(&serve, "the module reported a failure or restarted");
        }
        if (s_cfg.up_wifi) {
            drain_requests(&serve, &clients, now);
            if (!s_wifi_down) {
                wifi_join_step(&serve, &up_fails, &scanned, now, &wake);
            }
            if (!stack_logged && s_join.state == ROUTER_WIFI_JOINED) {
                stack_logged = true;
                ESP_LOGI(TAG, "router task stack left after the first join: %u words",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            }
        }

        esp_netif_ip_info_t up = { 0 };
        router_inputs_t in = { 0 };
        /* A drop that came and went between two looks still counts as link down for this step. */
        const bool dropped = atomic_exchange(&s_dropped, false);
        in.link = atomic_load(&s_link) && !dropped;
        in.offer_from = atomic_exchange(&s_offer_from, 0);
        /* The Wi-Fi network is the router's own: it needs no probe, and the cable going down does not stop it. */
        in.own_network = s_cfg.wifi;
        /* A joined station has its address; a link that dropped does not count, even if the old address is still set. */
        if (esp_netif_get_ip_info(s_upstream, &up) == ESP_OK && (!s_cfg.up_wifi || wifi_sta_joined())) {
            in.up_ip = ntohl(up.ip.addr);
            in.up_mask = ntohl(up.netmask.addr);
        }

        /* With the Wi-Fi network off, the state stays ROUTER_NO_WIFI and nothing else is done. */
        const router_action_t act = s_wifi_down ? ROUTER_DO_NOTHING : router_serve_step(&serve, &in, now);
        if (act == ROUTER_SEND_PROBE && before != ROUTER_CHECKING) {
            /* A new check: forget earlier offers and use a new transaction ID. Retransmits keep it. */
            atomic_store(&s_offer_from, 0);
            atomic_store(&s_xid, esp_random());
        }
        atomic_store(&s_probing, serve.state == ROUTER_CHECKING);

        switch (act) {
        case ROUTER_SEND_PROBE:
            send_probe(atomic_load(&s_xid));
            break;
        case ROUTER_START_SERVING:
            if (serve_start(serve.subnet) != ESP_OK) {
                ESP_LOGE(TAG, "could not start serving 192.168.%u.0/24; will check again", serve.subnet);
                router_serve_failed(&serve, s_cfg.wifi ? ROUTER_NO_WIFI : ROUTER_NO_UPSTREAM, now);
            } else {
                ESP_LOGI(TAG, "serving 192.168.%u.0/24", serve.subnet);
            }
            break;
        case ROUTER_STOP_SERVING:
            serve_stop();
            break;
        default:
            break;
        }

        if (now - rate_ms >= 1000) {
            const uint32_t dt = now - rate_ms;
            const uint32_t rx = atomic_load(&s_to_up_bytes), tx = atomic_load(&s_from_up_bytes);
            rx_kbps = (rx - rx_last) * 8 / dt;
            tx_kbps = (tx - tx_last) * 8 / dt;
            rx_last = rx;
            tx_last = tx;
            rate_ms = now;
            xSemaphoreTake(s_serve_lock, portMAX_DELAY);
            const bool serving = s_serving;
            xSemaphoreGive(s_serve_lock);
            if (serving && track_dns()) {
                /* Clients keep the old server until they rejoin, so serving restarts on the same subnet. */
                if (s_cfg.wifi) {
                    ESP_LOGI(TAG, "upstream DNS server changed: restarting the access point for clients");
                } else {
                    ESP_LOGI(TAG, "upstream DNS server changed: restarting serving for clients");
                }
                serve_stop();
                if (serve_start(serve.subnet) != ESP_OK) {
                    router_serve_failed(&serve, s_cfg.wifi ? ROUTER_NO_WIFI : ROUTER_NO_UPSTREAM, now);
                }
            }
            if (s_cfg.wifi) {
                /* Not asked once the module is lost. The access point counts 0 while it is stopped. */
                clients = s_wifi_down ? 0 : wifi_clients(&serve, &client_fails);
            } else {
                clients = serving ? count_clients() : 0;
            }
            /* Asked only while joined; a blocking call, so it is not made on every step. */
            rssi = 0;
            if (s_cfg.up_wifi && !s_wifi_down && wifi_sta_joined()) {
                upstream_call(wifi_sta_signal(&rssi), &serve, &up_fails);
            }
        }

        memset(&st, 0, sizeof(st));
        st.on = true;
        st.state = serve.state;
        st.clients = clients;
        st.to_upstream_kbps = rx_kbps;
        st.from_upstream_kbps = tx_kbps;
        if (serve.state == ROUTER_SERVING) {
            snprintf(st.served_ip, sizeof(st.served_ip), "192.168.%u.1", serve.subnet);
        }
        if (in.up_ip) {
            format_ip(st.upstream_ip, sizeof(st.upstream_ip), in.up_ip);
        }
        if (serve.state == ROUTER_OTHER_SERVER) {
            format_ip(st.other_server, sizeof(st.other_server), serve.other_server);
        }
        if (s_cfg.up_wifi) {
            fill_wifi_status(&st, rssi);
        }
        taskENTER_CRITICAL(&s_status_mux);
        s_status = st;
        taskEXIT_CRITICAL(&s_status_mux);
    }
}

static esp_err_t make_served_netif(void)
{
    /* The base config is copied when the netif is made, so it may be static. The MAC is ours. */
    s_served_base = (esp_netif_inherent_config_t) {
        .flags = (esp_netif_flags_t)(ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP),
        .if_key = "LAN",
        .if_desc = "served",
        .route_prio = 10,
    };
    memcpy(s_served_base.mac, s_mac, 6);
    const esp_netif_config_t cfg = {
        .base = &s_served_base,
        .driver = NULL,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    s_served = esp_netif_new(&cfg);
    ESP_RETURN_ON_FALSE(s_served, ESP_FAIL, TAG, "create served netif");

    s_served_driver = (esp_netif_driver_ifconfig_t) {
        .handle = &s_served_base,
        .transmit = served_transmit,
        .driver_free_rx_buffer = served_free_rx,
    };
    ESP_RETURN_ON_ERROR(esp_netif_set_driver_config(s_served, &s_served_driver), TAG, "served output path");
    return ESP_OK;
}

esp_err_t router_init(esp_netif_t *upstream, const uint8_t mac[6])
{
    ESP_RETURN_ON_FALSE(s_mode, ESP_ERR_INVALID_STATE, TAG, "not in router mode");
    s_upstream = upstream;
    memcpy(s_mac, mac, 6);
    s_cfg = router_config();
    s_serve_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_serve_lock, ESP_ERR_NO_MEM, TAG, "create lock");
    /* With Wi-Fi there is no VLAN netif: the access point's netif comes from the router task. */
    if (!s_cfg.wifi) {
        ESP_RETURN_ON_ERROR(make_served_netif(), TAG, "served netif");
    }
    ESP_RETURN_ON_ERROR(esp_netif_set_default_netif(upstream), TAG, "default netif");
    if (s_cfg.up_wifi) {
        /* The port only serves: its own IP stack takes no address, so it must not ask for one. With the DHCP client
         * stopped, the link coming up logs "invalid static ip" from esp_netif. That is expected, not an error. */
        esp_err_t dhcp = esp_netif_dhcpc_stop(upstream);
        if (dhcp == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
            dhcp = ESP_OK;
        }
        ESP_RETURN_ON_ERROR(dhcp, TAG, "port DHCP client");
    }
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_CONNECTED, on_link, NULL),
                        TAG, "link events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, on_link, NULL),
                        TAG, "link events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, on_client, NULL),
                        TAG, "client events");
    /* Below the sampling and sender tasks: checking and NAT only need a few ticks. */
    ESP_RETURN_ON_FALSE(xTaskCreate(router_task, "router", ROUTER_STACK, NULL, 6, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "create task");
    if (s_cfg.wifi) {
        ESP_LOGI(TAG, "served Wi-Fi, upstream VLAN %u", s_cfg.upstream);
    } else if (s_cfg.up_wifi) {
        ESP_LOGI(TAG, "served VLAN %u, upstream Wi-Fi", s_cfg.served);
    } else {
        ESP_LOGI(TAG, "served VLAN %u, upstream VLAN %u", s_cfg.served, s_cfg.upstream);
    }
    return ESP_OK;
}

bool router_upstream_wifi(void)
{
    return s_mode && router_config().up_wifi;
}

/* Queues a request for the router task. Outside router mode there is no queue and the request is dropped. */
static void post_request(request_kind_t kind, const char *ssid, const char *password)
{
    if (!s_requests) {
        return;
    }
    wifi_request_t r = { .kind = kind, .has_password = password != NULL };
    if (ssid) {
        snprintf(r.ssid, sizeof(r.ssid), "%s", ssid);
    }
    if (password) {
        snprintf(r.password, sizeof(r.password), "%s", password);
    }
    if (xQueueSend(s_requests, &r, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Wi-Fi request dropped: the router is busy");
    }
}

void router_wifi_change(void)
{
    post_request(REQ_CHANGE, NULL, NULL);
}

void router_wifi_rescan(void)
{
    post_request(REQ_RESCAN, NULL, NULL);
}

void router_wifi_join(const char *ssid, const char *password)
{
    post_request(REQ_JOIN, ssid, password);
}

void router_wifi_forget(const char *ssid)
{
    post_request(REQ_FORGET, ssid, NULL);
}

void router_wifi_up(const char *ssid)
{
    post_request(REQ_UP, ssid, NULL);
}
