#pragma once
/* Everything the screen shows, as plain data. */
#include <string.h>
#include "custom_gen.h"
#include "device_list.h"
#include "link_monitor.h"
#include "load_gen.h"
#include "neighbor.h"
#include "ping_check.h"
#include "port_stats.h"
#include "router_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { UI_SPEED_AUTO, UI_SPEED_100, UI_SPEED_10 } ui_speed_t;
typedef enum { UI_LOOP_IDLE, UI_LOOP_RUNNING, UI_LOOP_PASS, UI_LOOP_FAIL } ui_loop_t;

typedef struct {
    bool on;                 /* started as a router */
    router_config_t config;  /* in use, or the one to offer in the setup */
    router_state_t state;
    char served_ip[16], upstream_ip[16], other_server[16];
    char ssid[ROUTER_SSID_SIZE], password[ROUTER_PASSWORD_SIZE]; /* Wi-Fi served side */
    unsigned clients;
    uint32_t from_upstream_kbps, to_upstream_kbps;
    /* Wi-Fi upstream. No passwords: they stay in the router. */
    router_wifi_state_t wifi_state;
    char joined_ssid[ROUTER_NET_SSID];   /* joined, joining or last failed */
    int8_t rssi;
    uint8_t net_count, saved_count;
    router_net_t nets[ROUTER_SEEN_MAX];
    char saved[ROUTER_SAVED_MAX][ROUTER_NET_SSID]; /* in preference order */
} ui_router_t;

typedef struct {
    uint32_t now_ms;
    link_monitor_t link;
    neighbors_t neighbors;
    char ip[16];
    char gateway[16];
    uint16_t vlan;          /* of this port; 0: none */
    uint32_t frames_per_s, kbit_per_s;
    uint32_t unicast, multicast, broadcast; /* received since start */
    uint32_t mac_missed;                    /* dropped inside the ESP32-P4 */
    ui_speed_t speed;
    int pairs; /* ip101_pairs_t */
    ui_loop_t loop_state;
    uint16_t loop_sent, loop_good;
    uint64_t now_us;        /* clock for ping; now_ms wraps, this doesn't */
    ping_check_t ping;
    ping_mode_t ping_mode;  /* selected for the next start */
    load_run_t load;
    custom_run_t custom;
    device_list_t devices;  /* heard on the network */
    port_stats_t port;      /* what is heard on the port: the Traffic screens */
    bool link_ready;        /* we have a link */
    bool send_ready;        /* and an IP address */
    ui_router_t router;
} ui_model_t;

/* Our own addresses, for port_stats_unheard to leave out: our IP, and the served IP while the router serves.
 * An address that does not parse stays all zero, which skips nothing. */
static inline void ui_own_addresses(const ui_model_t *m, uint8_t skip[PORT_SKIP_MAX][4])
{
    memset(skip, 0, PORT_SKIP_MAX * 4);
    load_parse_ip(m->ip, skip[0]);
    if (m->router.on) {
        load_parse_ip(m->router.served_ip, skip[1]);
    }
}

#ifdef __cplusplus
}
#endif
