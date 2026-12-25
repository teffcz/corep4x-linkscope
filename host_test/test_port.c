/* Port overview: what is heard on the port, from frames as received. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port_stats.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static const uint8_t k_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const uint8_t k_mcast[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 };
static const uint8_t k_unicast[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };

/* Writes the Ethernet header (and an 802.1Q tag when vlan >= 0). Returns the header length. */
static size_t eth(uint8_t *f, const uint8_t *dst, const uint8_t *src, int vlan, uint16_t type)
{
    memcpy(f, dst, 6);
    memcpy(f + 6, src, 6);
    if (vlan < 0) {
        f[12] = type >> 8;
        f[13] = type;
        return 14;
    }
    f[12] = 0x81;
    f[13] = 0;
    f[14] = (uint8_t)(vlan >> 8);
    f[15] = (uint8_t)vlan;
    f[16] = type >> 8;
    f[17] = type;
    return 18;
}

/* An ARP frame, 42 bytes untagged or 46 tagged. */
static size_t arp(uint8_t *f, int vlan, uint16_t op, const uint8_t smac[6], const uint8_t sip[4], const uint8_t tip[4])
{
    size_t at = eth(f, k_bcast, smac, vlan, 0x0806);
    uint8_t *a = f + at;
    static const uint8_t head[6] = { 0, 1, 8, 0, 6, 4 };
    memcpy(a, head, 6);
    a[6] = op >> 8;
    a[7] = op;
    memcpy(a + 8, smac, 6);
    memcpy(a + 14, sip, 4);
    memset(a + 18, 0, 6);
    memcpy(a + 24, tip, 4);
    return at + 28;
}

/* An IPv4 UDP frame with the given ports, 42 bytes untagged. */
static size_t udp(uint8_t *f, int vlan, const uint8_t sip[4], uint16_t sport, uint16_t dport)
{
    size_t at = eth(f, k_bcast, k_unicast, vlan, 0x0800);
    uint8_t *ip = f + at;
    memset(ip, 0, 28);
    ip[0] = 0x45;
    ip[8] = 64;
    ip[9] = 17;
    memcpy(ip + 12, sip, 4);
    memset(ip + 16, 255, 4);
    ip[20] = sport >> 8;
    ip[21] = sport;
    ip[22] = dport >> 8;
    ip[23] = dport;
    return at + 28;
}

static void mac_of(uint8_t m[6], int n)
{
    static const uint8_t base[6] = { 0x02, 0, 0, 0, 0, 0 };
    memcpy(m, base, 6);
    m[4] = (uint8_t)(n >> 8);
    m[5] = (uint8_t)n;
}

static void ip_of(uint8_t ip[4], int n)
{
    ip[0] = 10;
    ip[1] = 0;
    ip[2] = (uint8_t)(n >> 8);
    ip[3] = (uint8_t)n;
}

static void test_age(void)
{
    /* Plain age, and a stamp read after the clock (seen newer than now) is 0 old, not 49 days. */
    CHECK(port_age_ms(100, 350) == 250);
    CHECK(port_age_ms(200, 100) == 0);
    CHECK(port_age_ms(1000, 1000) == 0);
    /* Across the wrap of the millisecond clock. */
    CHECK(port_age_ms(0xfffffff0u, 0x10) == 0x20);
    CHECK(port_age_ms(0x10, 0xfffffff0u) == 0);
}

static void test_short_frames(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip[4], mac[6];
    ip_of(ip, 5);
    mac_of(mac, 5);
    port_stats_clear(&p);

    /* Shorter than an Ethernet header: nothing counted. */
    for (size_t len = 0; len < 14; len++) {
        port_stats_frame(&p, f, len, 0);
    }
    CHECK(p.broadcast == 0 && p.multicast == 0 && p.arp == 0 && p.sender_count == 0);

    /* ARP cut off one byte short, untagged or tagged: it is traffic, but no host is learned. */
    arp(f, -1, 1, mac, ip, ip);
    port_stats_frame(&p, f, 41, 0);
    CHECK(p.hosts.count == 0 && p.arp == 1);
    arp(f, 9, 1, mac, ip, ip);
    port_stats_frame(&p, f, 45, 0);
    CHECK(p.hosts.count == 0 && p.arp == 2 && p.vlan_count == 1);

    /* A tag cut short: the frame isn't tagged, so no VLAN. */
    uint32_t before = p.broadcast;
    eth(f, k_bcast, mac, 12, 0x0800);
    port_stats_frame(&p, f, 17, 0);
    CHECK(p.vlan_count == 1 && p.broadcast == before + 1);

    /* Complete tagged ARP is read in full. */
    arp(f, 9, 1, mac, ip, ip);
    port_stats_frame(&p, f, 46, 0);
    CHECK(p.hosts.count == 1 && p.arp == 3);
}

static void test_addresses(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip[4], mac[6];
    ip_of(ip, 1);
    mac_of(mac, 1);
    port_stats_clear(&p);

    eth(f, k_bcast, mac, -1, 0x0800);
    port_stats_frame(&p, f, 14, 0);
    eth(f, k_mcast, mac, -1, 0x0800);
    port_stats_frame(&p, f, 14, 0);
    eth(f, k_unicast, mac, -1, 0x0800);
    port_stats_frame(&p, f, 14, 0);
    CHECK(p.broadcast == 1 && p.multicast == 1 && p.sender_count == 1 && p.senders[0].frames == 1);
    /* Only broadcasts make senders; multicast is a count only. */
    CHECK(memcmp(p.senders[0].mac, mac, 6) == 0);
}

static void test_arp_hosts(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip_a[4], ip_b[4], mac_a[6], mac_b[6];
    ip_of(ip_a, 10);
    ip_of(ip_b, 11);
    mac_of(mac_a, 10);
    mac_of(mac_b, 11);
    port_stats_clear(&p);

    size_t len = arp(f, -1, 1, mac_a, ip_a, ip_a);
    port_stats_frame(&p, f, len, 100);
    CHECK(p.hosts.count == 1 && p.arp == 1 && memcmp(p.hosts.items[0].ip, ip_a, 4) == 0);
    CHECK(memcmp(p.hosts.items[0].mac, mac_a, 6) == 0 && p.hosts.items[0].seen_ms == 100);

    /* Tagged ARP adds a host too, and its VLAN. */
    len = arp(f, 7, 2, mac_b, ip_b, ip_a);
    port_stats_frame(&p, f, len, 200);
    CHECK(p.hosts.count == 2 && p.arp == 2);
    CHECK(p.vlan_count == 1 && p.vlans[0].vlan == 7 && p.vlans[0].frames == 1);

    /* A probe (sender 0.0.0.0) adds nothing. */
    uint8_t zero[4] = { 0 };
    len = arp(f, -1, 1, mac_b, zero, ip_a);
    port_stats_frame(&p, f, len, 300);
    CHECK(p.hosts.count == 2 && p.arp == 3);
}

static void test_dhcp(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t server[4], client[4] = { 0 };
    ip_of(server, 1);
    port_stats_clear(&p);
    CHECK(p.dhcp_server[0] == 0 && p.dhcp_server[3] == 0);

    /* Discover and request, to port 67, count as requests. */
    size_t len = udp(f, -1, client, 68, 67);
    port_stats_frame(&p, f, len, 0);
    len = udp(f, 4, client, 68, 67);
    port_stats_frame(&p, f, len, 0);
    CHECK(p.dhcp_requests == 2 && memcmp(p.dhcp_server, client, 4) == 0);

    /* Offer or ack, from port 67, names the server. */
    len = udp(f, -1, server, 67, 68);
    port_stats_frame(&p, f, len, 0);
    CHECK(memcmp(p.dhcp_server, server, 4) == 0 && p.dhcp_requests == 2);

    /* Other UDP counts for nothing. */
    len = udp(f, -1, server, 53, 53);
    port_stats_frame(&p, f, len, 0);
    CHECK(p.dhcp_requests == 2 && memcmp(p.dhcp_server, server, 4) == 0);
}

static void test_rates(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip[4], mac[6];
    ip_of(ip, 3);
    mac_of(mac, 3);
    port_stats_clear(&p);

    for (int i = 0; i < 10; i++) {
        eth(f, k_bcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, 500);
    }
    for (int i = 0; i < 4; i++) {
        eth(f, k_mcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, 500);
    }
    size_t len = arp(f, -1, 1, mac, ip, ip);
    for (int i = 0; i < 6; i++) {
        port_stats_frame(&p, f, len, 500);
    }
    /* Under 1000 ms: no update yet. */
    port_stats_tick(&p, 999);
    CHECK(p.broadcast_per_s == 0 && p.arp_per_s == 0);
    /* 2000 ms: 10 broadcasts and 6 ARP (ARP is broadcast too, so 16) and 4 multicast over two seconds. */
    port_stats_tick(&p, 2000);
    CHECK(p.broadcast_per_s == 8 && p.multicast_per_s == 2 && p.arp_per_s == 3);
    /* Nothing new in the next second: the rate falls to 0. */
    port_stats_tick(&p, 3000);
    CHECK(p.broadcast_per_s == 0 && p.multicast_per_s == 0 && p.arp_per_s == 0);
}

static void test_clock_wrap(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip[4], mac[6];
    port_stats_clear(&p);

    /* VLAN 1 is heard just before the clock wraps; the rest just after. Must be VLAN 1 that goes. */
    eth(f, k_bcast, k_unicast, 1, 0x0800);
    port_stats_frame(&p, f, 18, 0xfffffff0u);
    for (int v = 2; v <= 16; v++) {
        eth(f, k_bcast, k_unicast, v, 0x0800);
        port_stats_frame(&p, f, 18, 0x10);
    }
    eth(f, k_bcast, k_unicast, 17, 0x0800);
    port_stats_frame(&p, f, 18, 0x20);
    CHECK(p.vlan_count == 16 && p.vlans[0].vlan == 2);

    /* Hosts: the oldest by wrapped age goes. */
    port_stats_clear(&p);
    for (int i = 0; i < DEVICES_MAX; i++) {
        ip_of(ip, 100 + i);
        mac_of(mac, 100 + i);
        size_t len = arp(f, -1, 1, mac, ip, ip);
        port_stats_frame(&p, f, len, 0xfffffff0u + (uint32_t)i * 2u);
    }
    ip_of(ip, 200);
    mac_of(mac, 200);
    size_t len = arp(f, -1, 1, mac, ip, ip);
    port_stats_frame(&p, f, len, 0x30);
    CHECK(p.hosts.count == DEVICES_MAX);
    ip_of(ip, 100);
    int still_there = 0;
    for (int i = 0; i < p.hosts.count; i++) {
        still_there += memcmp(p.hosts.items[i].ip, ip, 4) == 0;
    }
    CHECK(!still_there);

    /* Rates across the wrap: 2000 ms from 0xfffff000. */
    port_stats_clear(&p);
    eth(f, k_bcast, k_unicast, -1, 0x0800);
    port_stats_frame(&p, f, 14, 0);
    port_stats_tick(&p, 2000);
    CHECK(p.broadcast_per_s == 0);
    port_stats_tick(&p, 0xfffffff0u);
    port_stats_frame(&p, f, 14, 0xfffffff0u);
    port_stats_frame(&p, f, 14, 0xfffffff0u);
    port_stats_tick(&p, 0xfffffff0u + 2000u);
    CHECK(p.broadcast_per_s == 1);
}

static void test_vlans(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t mac[6];
    mac_of(mac, 4);
    port_stats_clear(&p);

    int order[] = { 9, 2, 7, 5 };
    for (int i = 0; i < 4; i++) {
        eth(f, k_bcast, mac, order[i], 0x0800);
        port_stats_frame(&p, f, 18, 0);
    }
    eth(f, k_bcast, mac, 7, 0x0800);
    port_stats_frame(&p, f, 18, 10);
    CHECK(p.vlan_count == 4 && p.vlans[0].vlan == 2 && p.vlans[1].vlan == 5);
    CHECK(p.vlans[2].vlan == 7 && p.vlans[2].frames == 2 && p.vlans[3].vlan == 9);
    CHECK(p.vlans[2].seen_ms == 10);

    /* Priority tag (VLAN 0): counted as traffic, not a VLAN. */
    eth(f, k_bcast, mac, 0, 0x0800);
    port_stats_frame(&p, f, 18, 20);
    CHECK(p.vlan_count == 4 && p.broadcast == 6);
}

static void test_senders(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t busy[6], mac[6];
    mac_of(busy, 999);
    port_stats_clear(&p);

    for (int i = 0; i < 5; i++) {
        eth(f, k_bcast, busy, -1, 0x0800);
        port_stats_frame(&p, f, 14, 0);
    }
    for (int i = 0; i < 40; i++) {
        mac_of(mac, i);
        eth(f, k_bcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, 100 + (uint32_t)i);
    }
    CHECK(p.sender_count == PORT_SENDERS_MAX);

    port_sender_t top[PORT_TOP];
    size_t n = port_stats_top(&p, top);
    CHECK(n == PORT_TOP);
    CHECK(memcmp(top[0].mac, busy, 6) == 0 && top[0].frames == 5);
    CHECK(top[1].frames == 1 && top[2].frames == 1);

    /* Most frames first, across the whole list. */
    port_stats_clear(&p);
    for (int i = 0; i < 3; i++) {
        mac_of(mac, 1);
        eth(f, k_bcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, 0);
    }
    for (int i = 0; i < 7; i++) {
        mac_of(mac, 2);
        eth(f, k_bcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, 0);
    }
    mac_of(mac, 3);
    eth(f, k_bcast, mac, -1, 0x0800);
    port_stats_frame(&p, f, 14, 0);
    n = port_stats_top(&p, top);
    CHECK(n == 3 && top[0].frames == 7 && top[1].frames == 3 && top[2].frames == 1);
}

static void test_asked(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t asker[4], target[4], probe_target[4], announcer[4], zero[4] = { 0 };
    uint8_t mac[6];
    uint8_t none[PORT_SKIP_MAX][4] = { { 0 } };
    ip_of(asker, 2);
    ip_of(target, 9);
    ip_of(probe_target, 8);
    ip_of(announcer, 7);
    mac_of(mac, 2);
    port_stats_clear(&p);

    size_t len = arp(f, -1, 1, mac, asker, target);
    port_stats_frame(&p, f, len, 0);
    port_stats_frame(&p, f, len, 0);
    port_asked_t out[PORT_ASKED_MAX];
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX) == 0);
    port_stats_frame(&p, f, len, 0);
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX) == 1);
    CHECK(memcmp(out[0].ip, target, 4) == 0 && out[0].times == 3);

    /* Probe (sender 0.0.0.0) and announcement (target equals sender) are not asks. */
    len = arp(f, -1, 1, mac, zero, probe_target);
    for (int i = 0; i < 5; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    len = arp(f, -1, 1, mac, announcer, announcer);
    for (int i = 0; i < 5; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    CHECK(p.asked_count == 1);

    /* The address is heard: it leaves the list. */
    len = arp(f, -1, 2, mac, target, asker);
    port_stats_frame(&p, f, len, 0);
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX) == 0 && p.asked_count == 0);

    /* Asked for but already a host (heard earlier) is not counted at all: the asker is a host, so the
     * request for it is not an ask. */
    len = arp(f, -1, 1, mac, asker, asker);
    port_stats_frame(&p, f, len, 0);
    len = arp(f, -1, 1, mac, target, asker);
    for (int i = 0; i < 3; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX) == 0);
    CHECK(p.asked_count == 0);

    /* Our own addresses (our IP and the served IP) are left out, before the limit: with a limit of one,
     * the first two asks are ours and the third is the one shown. */
    port_stats_clear(&p);
    uint8_t mine[4], served[4];
    ip_of(mine, 50);
    ip_of(served, 51);
    len = arp(f, -1, 1, mac, asker, mine);
    for (int i = 0; i < 3; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    len = arp(f, -1, 1, mac, asker, served);
    for (int i = 0; i < 3; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    len = arp(f, -1, 1, mac, asker, target);
    for (int i = 0; i < 3; i++) {
        port_stats_frame(&p, f, len, 0);
    }
    uint8_t skip[PORT_SKIP_MAX][4];
    memcpy(skip[0], mine, 4);
    memcpy(skip[1], served, 4);
    CHECK(port_stats_unheard(&p, skip, out, 1) == 1 && memcmp(out[0].ip, target, 4) == 0);
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX) == 3);
    /* A skipped address that is not on the list changes nothing. */
    CHECK(port_stats_unheard(&p, skip, out, PORT_ASKED_MAX) == 1);
}

static void test_capacity(void)
{
    port_stats_t p;
    uint8_t f[64];
    uint8_t ip[4], mac[6];
    port_stats_clear(&p);

    /* Hosts: 33 distinct ARP senders. The first one heard goes. */
    for (int i = 0; i < DEVICES_MAX + 1; i++) {
        ip_of(ip, 300 + i);
        mac_of(mac, 300 + i);
        size_t len = arp(f, -1, 1, mac, ip, ip);
        port_stats_frame(&p, f, len, (uint32_t)i);
    }
    CHECK(p.hosts.count == DEVICES_MAX);
    ip_of(ip, 300);
    int gone = 1;
    for (int i = 0; i < p.hosts.count; i++) {
        gone &= memcmp(p.hosts.items[i].ip, ip, 4) != 0;
    }
    CHECK(gone);

    /* VLANs: 17 distinct. Number 1 goes, the rest stay sorted. */
    port_stats_clear(&p);
    for (int v = 1; v <= PORT_VLANS_MAX + 1; v++) {
        eth(f, k_bcast, k_unicast, v, 0x0800);
        port_stats_frame(&p, f, 18, (uint32_t)v);
    }
    CHECK(p.vlan_count == PORT_VLANS_MAX && p.vlans[0].vlan == 2 && p.vlans[PORT_VLANS_MAX - 1].vlan == PORT_VLANS_MAX + 1);

    /* Broadcast senders: 17 distinct. The list stays 16. */
    port_stats_clear(&p);
    for (int i = 0; i < PORT_SENDERS_MAX + 1; i++) {
        mac_of(mac, 400 + i);
        eth(f, k_bcast, mac, -1, 0x0800);
        port_stats_frame(&p, f, 14, (uint32_t)i);
    }
    CHECK(p.sender_count == PORT_SENDERS_MAX);

    /* Asked-for: 17 distinct addresses, each asked three times. */
    port_stats_clear(&p);
    mac_of(mac, 500);
    ip_of(ip, 500);
    for (int i = 0; i < PORT_ASKED_MAX + 1; i++) {
        uint8_t target[4];
        ip_of(target, 600 + i);
        size_t len = arp(f, -1, 1, mac, ip, target);
        for (int k = 0; k < PORT_ASKED_TIMES; k++) {
            port_stats_frame(&p, f, len, (uint32_t)(i * 10 + k));
        }
    }
    CHECK(p.asked_count == PORT_ASKED_MAX);
    port_asked_t out[PORT_ASKED_MAX + 1];
    uint8_t none[PORT_SKIP_MAX][4] = { { 0 } };
    CHECK(port_stats_unheard(&p, none, out, PORT_ASKED_MAX + 1) == PORT_ASKED_MAX);
}

int main(void)
{
    test_age();
    test_short_frames();
    test_addresses();
    test_arp_hosts();
    test_dhcp();
    test_rates();
    test_clock_wrap();
    test_vlans();
    test_senders();
    test_asked();
    test_capacity();
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
