#include "console.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_log.h"
#include "eth_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "packet_sender.h"
#include "router.h"
#include "vlan_tag.h"

static const char *TAG = "console";
/* How long `router scan` waits for the router task's scan to finish. */
#define SCAN_WAIT_MS 15000

static int fail(esp_err_t err)
{
    if (err != ESP_OK) {
        printf("Failed: %s\n", esp_err_to_name(err));
    }
    return err != ESP_OK;
}

static bool parse_number(const char *s, unsigned long max, unsigned long *out)
{
    char *end;
    *out = strtoul(s, &end, 0);
    return *s && !*end && *out <= max;
}

/* Prints the refusal and returns true when the tester's own functions are off. */
static bool refused_in_router(void)
{
    if (router_mode()) {
        printf("Not available in router mode.\n");
        return true;
    }
    return false;
}

/* Prints the refusal and returns true unless the router runs with a Wi-Fi upstream. */
static bool refused_without_wifi_upstream(void)
{
    if (!router_mode()) {
        printf("Not in router mode.\n");
        return true;
    }
    if (!router_upstream_wifi()) {
        printf("The upstream is not Wi-Fi.\n");
        return true;
    }
    return false;
}

static const char *wifi_state_text(router_wifi_state_t s)
{
    switch (s) {
    case ROUTER_WIFI_SEARCHING: return "searching";
    case ROUTER_WIFI_PICK: return "choose a network";
    case ROUTER_WIFI_JOINING: return "joining";
    case ROUTER_WIFI_JOINED: return "joined";
    case ROUTER_WIFI_REJOINING: return "lost, rejoining";
    case ROUTER_WIFI_WRONG_PASSWORD: return "wrong password";
    case ROUTER_WIFI_NOT_FOUND: return "network not found";
    }
    return "-";
}

static const char *vlan_text(uint16_t vlan, char *buf, size_t len)
{
    if (!vlan) {
        return "untagged";
    }
    snprintf(buf, len, "VLAN %u", (unsigned)vlan);
    return buf;
}

static void print_router(const ui_router_t *r)
{
    char served[16], upstream[16];
    printf("router    ");
    switch (r->state) {
    case ROUTER_NO_LINK: printf("no link"); break;
    case ROUTER_NO_UPSTREAM: printf("waiting for an upstream IP address"); break;
    case ROUTER_NO_SUBNET: printf("stopped: 192.168.50.0/24 and 192.168.60.0/24 both overlap upstream"); break;
    case ROUTER_CHECKING: printf("checking the served VLAN for another DHCP server"); break;
    case ROUTER_OTHER_SERVER: printf("stopped: DHCP server %s already on the served VLAN", r->other_server); break;
    case ROUTER_SERVING: printf("Running"); break;
    case ROUTER_NO_WIFI: printf(r->config.wifi || r->config.up_wifi ? "Wi-Fi module not answering" : "could not start serving"); break;
    case ROUTER_STARTING: printf("starting Wi-Fi"); break;
    }
    if (r->config.wifi) {
        printf("\nserved    Wi-Fi, network %s", r->ssid);
    } else {
        printf("\nserved    %s, %s", vlan_text(r->config.served, served, sizeof(served)),
               r->served_ip[0] ? r->served_ip : "-");
    }
    printf("\n");
    if (r->config.up_wifi) {
        printf("upstream  Wi-Fi %s, %s", r->joined_ssid[0] ? r->joined_ssid : "-", wifi_state_text(r->wifi_state));
        if (r->wifi_state == ROUTER_WIFI_JOINED) {
            printf(", %s signal", router_signal(r->rssi));
        }
        printf(", %s\n", r->upstream_ip[0] ? r->upstream_ip : "-");
    } else {
        printf("upstream  %s, %s\n", vlan_text(r->config.upstream, upstream, sizeof(upstream)),
               r->upstream_ip[0] ? r->upstream_ip : "-");
    }
    printf("clients   %u\n", r->clients);
    printf("rates     %" PRIu32 " kbit/s from upstream to clients, %" PRIu32 " kbit/s from clients to upstream\n",
           r->from_upstream_kbps, r->to_upstream_kbps);
}

static ui_model_t *snapshot(void)
{
    static ui_model_t m; /* too big for the console stack; only the console task uses it */
    eth_port_snapshot(&m);
    return &m;
}

static void print_neighbor(const char *label, const neighbor_t *n, const char *note)
{
    printf("%-9s %s, port %s", label, n->name[0] ? n->name : "unnamed", n->port[0] ? n->port : "-");
    if (n->vlan) {
        printf(", vlan %u", n->vlan);
    }
    if (n->mgmt_ip[0]) {
        printf(", ip %s", n->mgmt_ip);
    }
    printf(" (%s)\n", note);
}

static void print_ping(const ui_model_t *m)
{
    const ping_check_t *p = &m->ping;
    if (p->state == PING_IDLE) {
        return;
    }
    const verdict_t v = ping_check_verdict(p, m->now_us);
    const uint64_t end = ping_check_active(p) ? m->now_us : p->end_us;
    const uint64_t answered = p->answered[PING_SMALL] + p->answered[PING_LARGE];
    printf("send test %s. %s %s\n", v.title, v.cause, v.action);
    printf("          %s, %" PRIu32 " s, sent %" PRIu64 ", answered %" PRIu64 ", lost %" PRIu64 " small + %" PRIu64 " large",
           p->mode == PING_QUICK ? "quick" : "continuous", (uint32_t)((end - p->start_us) / 1000000), p->sent, answered,
           p->lost[PING_SMALL], p->lost[PING_LARGE]);
    const ping_bucket_t w = ping_check_recent(p, end);
    if (w.replies) {
        printf("\n          recent replies: average %" PRIu32 " us, fastest %" PRIu32 " us, slowest %" PRIu32
               " us, %" PRIu32 " slow", (uint32_t)(w.rtt_total_us / w.replies), w.fastest_us, w.slowest_us, w.slow);
    }
    printf("\n          %" PRIu32 " outages, longest %" PRIu32 " ms, %" PRIu32 " link drops, %" PRIu64 " receive errors\n",
           p->outage_count, p->longest_outage_ms, p->link_drops, p->rx_errors);
}

static const char *const s_run_states[] = {
    [LOAD_RESOLVING] = "looking for the target", [LOAD_RUNNING] = "sending", [LOAD_DONE] = "finished",
    [LOAD_STOPPED] = "stopped", [LOAD_LINK_LOST] = "stopped: the link dropped",
    [LOAD_NO_TARGET] = "the target didn't answer (ARP)",
};

static void print_custom(const ui_model_t *m)
{
    const custom_run_t *r = &m->custom;
    if (r->state != LOAD_IDLE) {
        printf("custom    %s, sent %" PRIu32 " of %" PRIu32 "\n", s_run_states[r->state], r->sent, r->config.count);
    }
}

static void print_load(const ui_model_t *m)
{
    const load_run_t *l = &m->load;
    if (l->state == LOAD_IDLE) {
        return;
    }
    printf("load      %s", s_run_states[l->state]);
    if (l->link_kbps) {
        printf(", %u-byte frames, %" PRIu64 " sent, %.1f of %.1f Mbit/s", l->config.size, l->sent,
               load_achieved_kbps(l) / 1000.0, load_asked_kbps(l) / 1000.0);
        if (l->config.packet == LOAD_PING) {
            printf(", %" PRIu64 " answered", l->answered);
        }
    }
    printf("\n");
}

static bool has_ip(const uint8_t ip[4])
{
    static const uint8_t none[4];
    return memcmp(ip, none, 4) != 0;
}

static void fmt_ip(char *buf, const uint8_t ip[4])
{
    snprintf(buf, 16, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static void fmt_mac(char *buf, const uint8_t mac[6])
{
    snprintf(buf, 18, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* The address of a host with this MAC, else the MAC itself. */
static const char *sender_text(const port_stats_t *p, const uint8_t mac[6], char *buf)
{
    for (int i = 0; i < p->hosts.count; i++) {
        if (!memcmp(p->hosts.items[i].mac, mac, 6)) {
            fmt_ip(buf, p->hosts.items[i].ip);
            return buf;
        }
    }
    fmt_mac(buf, mac);
    return buf;
}

static void print_port(const ui_model_t *m)
{
    const port_stats_t *p = &m->port;
    char text[18], other[18];
    if (!p->hosts.count) {
        printf("hosts     none heard yet, from ARP\n");
    }
    for (int i = 0; i < p->hosts.count; i++) {
        const device_t *d = &p->hosts.items[i];
        fmt_ip(text, d->ip);
        fmt_mac(other, d->mac);
        printf("%s    %-15s %s, %" PRIu32 " s ago", i ? "" : "hosts", text, other,
               port_age_ms(d->seen_ms, m->now_ms) / 1000);
        if (m->gateway[0] && !strcmp(text, m->gateway)) {
            printf(", gateway");
        }
        if (has_ip(p->dhcp_server) && !memcmp(d->ip, p->dhcp_server, 4)) {
            printf(", DHCP");
        }
        printf("\n");
    }
    if (!p->vlan_count) {
        printf("vlans     none tagged\n");
    }
    for (int i = 0; i < p->vlan_count; i++) {
        const port_vlan_t *v = &p->vlans[i];
        printf("%s    VLAN %u, %" PRIu32 " frames, %" PRIu32 " s ago\n", i ? "" : "vlans", (unsigned)v->vlan,
               v->frames, port_age_ms(v->seen_ms, m->now_ms) / 1000);
    }
    printf("rates     broadcast %" PRIu32 "/s, multicast %" PRIu32 "/s, ARP %" PRIu32 "/s\n", p->broadcast_per_s,
           p->multicast_per_s, p->arp_per_s);
    if (has_ip(p->dhcp_server)) {
        fmt_ip(text, p->dhcp_server);
        printf("dhcp      %" PRIu32 " requests, server %s\n", p->dhcp_requests, text);
    } else {
        printf("dhcp      %" PRIu32 " requests, no server heard\n", p->dhcp_requests);
    }
    port_sender_t top[PORT_TOP];
    const size_t senders = port_stats_top(p, top);
    if (!senders) {
        printf("senders   none yet\n");
    }
    for (size_t i = 0; i < senders; i++) {
        printf("%s    %-15s %" PRIu32 " broadcasts\n", i ? "" : "senders", sender_text(p, top[i].mac, text),
               top[i].frames);
    }
    port_asked_t asked[PORT_TOP];
    uint8_t own[PORT_SKIP_MAX][4];
    ui_own_addresses(m, own);
    const size_t unheard = port_stats_unheard(p, own, asked, PORT_TOP);
    if (!unheard) {
        printf("asked     none\n");
    }
    for (size_t i = 0; i < unheard; i++) {
        fmt_ip(text, asked[i].ip);
        printf("%s    %-15s asked %u times, not heard\n", i ? "" : "asked", text, (unsigned)asked[i].times);
    }
}

static int cmd_port(int argc, char **argv)
{
    print_port(snapshot());
    return 0;
}

static int cmd_status(int argc, char **argv)
{
    const ui_model_t *m = snapshot();
    const phy_sample_t *s = &m->link.last;
    const verdict_t v = link_monitor_verdict(&m->link, m->now_ms);
    const link_window_t w = link_monitor_window(&m->link, LINK_WINDOW_MS);
    printf("%s. %s %s\n", v.title, v.cause, v.action);
    if (!m->link.phy_ok) {
        return 1;
    }
    printf("link      %s", s->link ? "up" : "down");
    if (s->link) {
        printf(", %s %s duplex", s->speed_100 ? "100M" : "10M", s->full_duplex ? "full" : "half");
    }
    printf("\npairs     %s%s\n", s->mdix ? "MDIX" : "MDI", s->polarity_reversed ? ", polarity reversed" : "");
    printf("partner   0x%04x, %s%s\n", s->partner, s->partner_autoneg ? "negotiates" : "does not negotiate",
           s->remote_fault ? ", remote fault" : "");
    printf("last 10s  %" PRIu32 " symbol, %" PRIu32 " CRC errors in %" PRIu32 " frames (%" PRIu32 " ms measured)\n",
           w.sym, w.crc, w.pkt, w.measured_ms);
    printf("total     %" PRIu64 " symbol, %" PRIu64 " CRC, %" PRIu64 " frames, %" PRIu32 " drops\n",
           m->link.sym_total, m->link.crc_total, m->link.pkt_total, m->link.drops);
    printf("mac       %" PRIu32 " frames missed\n", m->mac_missed);
    if (m->vlan) {
        printf("vlan      %u\n", m->vlan);
    }
    printf("ip        %s, gateway %s\n", m->ip[0] ? m->ip : "-", m->gateway[0] ? m->gateway : "-");
    if (m->router.on) {
        print_router(&m->router);
    }
    const neighbor_t *lldp = &m->neighbors.lldp, *cdp = &m->neighbors.cdp;
    if (lldp->valid) {
        print_neighbor("neighbor", lldp, "LLDP, direct");
    }
    if (cdp->valid) {
        print_neighbor(lldp->valid ? "behind it" : "neighbor", cdp, lldp->valid ? "CDP" : "CDP, may not be direct");
    }
    print_ping(m);
    print_load(m);
    print_custom(m);
    return 0;
}

static int cmd_log(int argc, char **argv)
{
    static const char *const names[] = { [LINK_EV_UP] = "up", [LINK_EV_DOWN] = "down", [LINK_EV_GLITCH] = "brief drop" };
    const ui_model_t *m = snapshot();
    unsigned events = 0, outages = 0;
    while (true) {
        const link_event_t *e = link_monitor_event(&m->link, events);
        const ping_outage_t *o = ping_check_outage(&m->ping, outages);
        if (o && (!e || m->now_ms - o->start_ms <= m->now_ms - e->time_ms)) {
            printf("%8.1fs ago  %-10s for %.1f s%s\n", (m->now_ms - o->start_ms) / 1000.0, "no replies",
                   o->length_ms / 1000.0, o->ongoing ? " so far" : "");
            outages++;
            continue;
        }
        if (!e) {
            break;
        }
        events++;
        printf("%8.1fs ago  %-10s %s %s%s\n", (m->now_ms - e->time_ms) / 1000.0, names[e->type],
               e->speed_100 ? "100M" : "10M", e->full_duplex ? "full" : "half", e->expected ? "  (mode change)" : "");
    }
    return 0;
}

static int cmd_speed(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    if (argc == 2 && !strcmp(argv[1], "auto")) {
        return fail(eth_port_set_speed(UI_SPEED_AUTO));
    }
    if (argc == 2 && !strcmp(argv[1], "100")) {
        return fail(eth_port_set_speed(UI_SPEED_100));
    }
    if (argc == 2 && !strcmp(argv[1], "10")) {
        return fail(eth_port_set_speed(UI_SPEED_10));
    }
    printf("Usage: speed auto|100|10\n");
    return 1;
}

static int cmd_pairs(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    if (argc == 2 && !strcmp(argv[1], "auto")) {
        return fail(eth_port_set_pairs(IP101_PAIRS_AUTO));
    }
    if (argc == 2 && !strcmp(argv[1], "mdi")) {
        return fail(eth_port_set_pairs(IP101_PAIRS_MDI));
    }
    if (argc == 2 && !strcmp(argv[1], "mdix")) {
        return fail(eth_port_set_pairs(IP101_PAIRS_MDIX));
    }
    printf("Usage: pairs auto|mdi|mdix\n");
    return 1;
}

static int cmd_vlan(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    unsigned long vlan = 0;
    const bool none = argc == 2 && !strcmp(argv[1], "none");
    if (argc != 2 || (!none && (!parse_number(argv[1], VLAN_MAX, &vlan) || !vlan))) {
        printf("Usage: vlan <1-4094>|none\n");
        return 1;
    }
    return fail(eth_port_set_vlan(vlan));
}

static int cmd_loopback(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    const esp_err_t err = eth_port_loopback_test();
    if (err != ESP_OK) {
        return fail(err);
    }
    const ui_model_t *m = snapshot();
    printf("%s: %u of %u frames came back intact\n", m->loop_state == UI_LOOP_PASS ? "Passed" : "Failed",
           m->loop_good, m->loop_sent);
    return m->loop_state != UI_LOOP_PASS;
}

static int cmd_sendtest(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    const bool continuous = argc == 2 && !strcmp(argv[1], "continuous");
    if (argc > 2 || (argc == 2 && !continuous && strcmp(argv[1], "quick"))) {
        printf("Usage: sendtest [quick|continuous]\n");
        return 1;
    }
    if (ping_check_active(&snapshot()->ping)) {
        printf("Already running. Use stop first.\n");
        return 1;
    }
    packet_sender_set_mode(continuous ? PING_CONTINUOUS : PING_QUICK);
    if (packet_sender_start_ping() != ESP_OK) {
        printf("Can't start: no link, no IP address, or something is running.\n");
        return 1;
    }
    if (continuous) {
        printf("Running until you use stop. See status and log.\n");
        return 0;
    }
    while (ping_check_active(&snapshot()->ping)) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    print_ping(snapshot());
    return 0;
}

static int cmd_load(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    load_config_t c = load_defaults();
    unsigned long size, percent, seconds;
    int i = 1;
    bool ok = argc >= 5 && argc <= 6;
    if (ok && !strcmp(argv[i], "multicast")) {
        load_set_target(&c, LOAD_TO_MULTICAST);
    } else if (ok && !strcmp(argv[i], "broadcast")) {
        load_set_target(&c, LOAD_TO_BROADCAST);
    } else if (ok && strcmp(argv[i], "gateway")) {
        load_set_target(&c, LOAD_TO_DEVICE);
        ok = load_parse_ip(argv[i], c.ip);
    }
    i++;
    if (ok && argc == 6) {
        const char *p = argv[i++];
        c.packet = !strcmp(p, "udp") ? LOAD_UDP : !strcmp(p, "ping") ? LOAD_PING : LOAD_TEST_FRAME;
        ok = c.packet != LOAD_TEST_FRAME || !strcmp(p, "frame");
    }
    if (!ok || !parse_number(argv[i], UINT16_MAX, &size) || !parse_number(argv[i + 1], UINT8_MAX, &percent)
            || !parse_number(argv[i + 2], UINT16_MAX, &seconds)) {
        printf("Usage: load <gateway|IP|multicast|broadcast> [frame|udp|ping] <size> <percent> <seconds, 0: until stopped>\n");
        return 1;
    }
    c.size = size;
    c.percent = percent;
    c.seconds = seconds;
    const char *problem = load_config_error(&c);
    if (problem) {
        printf("%s.\n", problem);
        return 1;
    }
    if (packet_sender_start_load(&c) != ESP_OK) {
        printf("Can't start: no link, no IP address, or something is running.\n");
        return 1;
    }
    printf("Started. See status, or use stop.\n");
    return 0;
}

static int cmd_send(int argc, char **argv)
{
    if (refused_in_router()) {
        return 1;
    }
    static custom_config_t c;
    const char *problem = custom_parse(argc - 1, argv + 1, &c);
    if (problem) {
        printf("%s.\n"
               "Usage: send to <mac|gateway|broadcast> [vlan <1-4094>] [type <hex>] [size <64-1518>]\n"
               "            [rate <per second>] [count <n>] [data <hex>]\n", problem);
        return 1;
    }
    if (packet_sender_start_custom(&c) != ESP_OK) {
        printf("Can't start: no link, no IP address, or something is running.\n");
        return 1;
    }
    printf("Started. See status, or use stop.\n");
    return 0;
}

static int cmd_stop(int argc, char **argv)
{
    packet_sender_stop();
    const ui_model_t *m = snapshot();
    print_ping(m);
    print_load(m);
    print_custom(m);
    return 0;
}

/* Accepts a VLAN of 1 to 4094, or "none" for untagged. */
static bool parse_vlan_or_none(const char *s, uint16_t *out)
{
    if (!strcmp(s, "none")) {
        *out = 0;
        return true;
    }
    unsigned long vlan;
    if (!parse_number(s, VLAN_MAX, &vlan) || !vlan) {
        return false;
    }
    *out = (uint16_t)vlan;
    return true;
}

static int cmd_router_password(int argc, char **argv)
{
    const bool make_new = argc == 3 && !strcmp(argv[2], "new");
    if (argc > 3 || (argc == 3 && !make_new)) {
        printf("Usage: router password [new]\n");
        return 1;
    }
    if (refused_in_router()) {
        return 1;
    }
    if (make_new) {
        router_new_password();
    }
    const ui_model_t *m = snapshot();
    printf("network   %s\npassword  %s\n", m->router.ssid, m->router.password);
    return 0;
}

static int cmd_router_scan(int argc, char **argv)
{
    if (argc != 2) {
        printf("Usage: router scan\n");
        return 1;
    }
    if (refused_without_wifi_upstream()) {
        return 1;
    }
    /* Starts a new scan in the router task, which takes a few seconds. The list is read once it is done. */
    router_wifi_change();
    printf("Scanning for networks.\n");
    vTaskDelay(pdMS_TO_TICKS(1000));
    for (unsigned waited = 0; waited < SCAN_WAIT_MS; waited += 250) {
        if (snapshot()->router.wifi_state == ROUTER_WIFI_PICK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    const ui_router_t *r = &snapshot()->router;
    if (r->wifi_state != ROUTER_WIFI_PICK) {
        printf("Not finished yet. Check with status.\n");
        return 0;
    }
    if (!r->net_count) {
        printf("No networks found.\n");
        return 0;
    }
    printf("#  network                           signal  security\n");
    for (unsigned i = 0; i < r->net_count; i++) {
        const router_net_t *n = &r->nets[i];
        bool is_saved = false;
        for (unsigned k = 0; k < r->saved_count; k++) {
            is_saved |= !strcmp(r->saved[k], n->ssid);
        }
        const char *security = n->security == ROUTER_NET_OPEN ? "open"
                               : n->security == ROUTER_NET_PASSWORD_NEEDED ? "password" : "not supported";
        printf("%-2u %-32s  %-6s  %s%s\n", i + 1, n->ssid, router_signal(n->rssi), security,
               is_saved ? ", saved" : "");
    }
    return 0;
}

static int cmd_router_join(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        printf("Usage: router join <name> [password]\n");
        return 1;
    }
    if (refused_without_wifi_upstream()) {
        return 1;
    }
    if (strlen(argv[2]) > 32) {
        printf("Network names are up to 32 bytes.\n");
        return 1;
    }
    /* The password is taken from the line and not printed again. */
    if (argc == 4 && (strlen(argv[3]) < 8 || strlen(argv[3]) > 63)) {
        printf("Passwords are 8 to 63 characters.\n");
        return 1;
    }
    router_wifi_join(argv[2], argc == 4 ? argv[3] : NULL);
    printf("Joining %s. Check with status.\n", argv[2]);
    return 0;
}

static int cmd_router_saved(int argc, char **argv)
{
    if (argc != 2) {
        printf("Usage: router saved\n");
        return 1;
    }
    if (refused_without_wifi_upstream()) {
        return 1;
    }
    const ui_router_t *r = &snapshot()->router;
    if (!r->saved_count) {
        printf("No saved networks.\n");
        return 0;
    }
    for (unsigned i = 0; i < r->saved_count; i++) {
        printf("%u  %s\n", i + 1, r->saved[i]);
    }
    return 0;
}

static int cmd_router_forget(int argc, char **argv)
{
    if (argc != 3 || strlen(argv[2]) > 32) {
        printf("Usage: router forget <name>\n");
        return 1;
    }
    if (refused_without_wifi_upstream()) {
        return 1;
    }
    const ui_router_t *r = &snapshot()->router;
    bool known = false;
    for (unsigned k = 0; k < r->saved_count; k++) {
        known |= !strcmp(r->saved[k], argv[2]);
    }
    if (!known) {
        printf("Not saved: %s\n", argv[2]);
        return 1;
    }
    router_wifi_forget(argv[2]);
    printf("Forgetting %s.\n", argv[2]);
    return 0;
}

static int cmd_router(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "password")) {
        return cmd_router_password(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "scan")) {
        return cmd_router_scan(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "join")) {
        return cmd_router_join(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "saved")) {
        return cmd_router_saved(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "forget")) {
        return cmd_router_forget(argc, argv);
    }
    if (argc == 2 && !strcmp(argv[1], "stop")) {
        if (!router_mode()) {
            printf("Not in router mode.\n");
            return 1;
        }
        printf("Restarting as the tester.\n");
        router_stop_mode();
        return 0;
    }
    router_config_t c = { 0 };
    if (argc == 4 && !strcmp(argv[1], "start") && !strcmp(argv[3], "wifi") && parse_vlan_or_none(argv[2], &c.served)) {
        c.up_wifi = true;
        const char *problem = router_config_error(&c);
        if (problem) {
            printf("%s.\n", problem);
            return 1;
        }
        printf("Restarting into router mode.\n");
        return fail(router_start_mode(&c));
    }
    if (argc == 4 && !strcmp(argv[1], "start") && !strcmp(argv[2], "wifi")
            && parse_vlan_or_none(argv[3], &c.upstream)) {
        c.wifi = true;
        const char *problem = router_config_error(&c);
        if (problem) {
            printf("%s.\n", problem);
            return 1;
        }
        printf("Restarting into router mode.\n");
        return fail(router_start_mode(&c));
    }
    if (argc == 4 && !strcmp(argv[1], "start") && parse_vlan_or_none(argv[2], &c.served)
            && parse_vlan_or_none(argv[3], &c.upstream)) {
        const char *problem = router_config_error(&c);
        if (problem) {
            printf("%s.\n", problem);
            return 1;
        }
        printf("Restarting into router mode.\n");
        return fail(router_start_mode(&c));
    }
    printf("Usage: router start <1-4094|none> <1-4094|none>   (served, then upstream)\n"
           "       router start <1-4094|none> wifi            (served, then Wi-Fi upstream)\n"
           "       router start wifi <1-4094|none>            (Wi-Fi served, then upstream)\n"
           "       router scan\n"
           "       router join <name> [password]\n"
           "       router saved\n"
           "       router forget <name>\n"
           "       router password [new]\n"
           "       router stop\n");
    return 1;
}

static int cmd_reset(int argc, char **argv)
{
    eth_port_reset_counters();
    return 0;
}

static int cmd_reg(int argc, char **argv)
{
    unsigned long page = 0, reg, value;
    const bool paged = argc >= 3 && strcmp(argv[1], "-");
    if (argc < 3 || argc > 4 || (paged && !parse_number(argv[1], 31, &page)) || !parse_number(argv[2], 31, &reg)
            || (argc == 4 && !parse_number(argv[3], 0xffff, &value)) || (!paged && reg > 15)) {
        printf("Usage: reg <page 0-31> <reg 0-31> [value]\n"
               "       reg - <reg 0-15> [value]\n"
               "Reading can clear counters and latched bits that the screen depends on.\n");
        return 1;
    }
    esp_eth_phy_t *phy = eth_port_phy();
    if (!phy) {
        return fail(ESP_ERR_INVALID_STATE);
    }
    const int p = paged ? (int)page : IP101_NO_PAGE;
    if (argc == 4) {
        return fail(ip101_diag_reg_write(phy, p, reg, value));
    }
    uint16_t v;
    const esp_err_t err = ip101_diag_reg_read(phy, p, reg, &v);
    if (err == ESP_OK) {
        printf("0x%04x\n", v);
    }
    return fail(err);
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = "linkscope>";
    cfg.task_stack_size = 6144;
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "console unavailable: %s", esp_err_to_name(err));
        return;
    }
    static const esp_console_cmd_t cmds[] = {
        { .command = "status", .help = "Diagnosis, link state and error counts", .func = cmd_status },
        { .command = "port", .help = "Hosts, VLANs, broadcasts and ARP asks heard on the port. Listens only", .func = cmd_port },
        { .command = "log", .help = "Link events and ping outages, newest first", .func = cmd_log },
        { .command = "speed", .help = "Choose the speed to offer: auto, 100 or 10", .func = cmd_speed },
        { .command = "pairs", .help = "Choose the wire pairs: auto, mdi or mdix", .func = cmd_pairs },
        { .command = "vlan", .help = "Tag everything we send with a VLAN: 1-4094 or none. Kept over a restart", .func = cmd_vlan },
        { .command = "loopback", .help = "Test the MAC and PHY without the cable. Drops the link", .func = cmd_loopback },
        { .command = "sendtest", .help = "Ping the gateway to check the send side: quick or continuous", .func = cmd_sendtest },
        { .command = "load", .help = "Send traffic at a chosen rate. Run without arguments for usage", .func = cmd_load },
        { .command = "send", .help = "Send custom packets. Run without arguments for usage", .func = cmd_send },
        { .command = "stop", .help = "Stop the send test, load or custom packets", .func = cmd_stop },
        { .command = "router", .help = "Serve DHCP on one VLAN or Wi-Fi, and route it to another. Restarts the tester", .func = cmd_router },
        { .command = "reset", .help = "Clear error counts and history", .func = cmd_reset },
        { .command = "reg", .help = "Read or write a PHY register. Run without arguments for usage", .func = cmd_reg },
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
