#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "link_monitor.h"
#include "neighbor.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static link_monitor_t m;
static uint32_t now;

static void begin(uint32_t start)
{
    now = start;
    link_monitor_init(&m, now);
}

static phy_sample_t up_100(void)
{
    return (phy_sample_t) { .link = true, .speed_100 = true, .full_duplex = true, .partner_autoneg = true,
                            .advertised = 0x01e1, .partner = 0x45e1 };
}

static void run(phy_sample_t s, int n)
{
    static uint16_t pkt; /* free-running like the hardware */
    for (int i = 0; i < n; i++) {
        now += LINK_SAMPLE_MS;
        pkt += 1000;
        s.packets = pkt;
        link_monitor_feed(&m, &s, now);
    }
}

static void expect(verdict_level_t level, const char *title, int line)
{
    verdict_t v = link_monitor_verdict(&m, now);
    CHECK(strlen(v.cause) <= 42 && strlen(v.action) <= 42);
    if (v.level != level || strcmp(v.title, title)) {
        printf("FAIL line %d: wanted '%s' (%d), got '%s' (%d)\n", line, title, level, v.title, v.level);
        s_failed++;
    }
}
#define EXPECT(level, title) expect(level, title, __LINE__)

static void test_quality(void)
{
    begin(0);
    EXPECT(VERDICT_BAD, "PHY not responding");
    phy_sample_t s = up_100();
    s.sym_errors = 65535; /* lock-on burst must be ignored */
    run(s, 4);
    s.sym_errors = 0;
    run(s, 10);
    EXPECT(VERDICT_INFO, "Measuring");
    run(s, 40);
    EXPECT(VERDICT_GOOD, "Clean link");
    CHECK(m.sym_total == 0);
    CHECK(link_monitor_window(&m, 1000).pkt == 10000); /* counter wraps many times in this run */

    s.sym_errors = 1;
    run(s, 1);
    s.sym_errors = 0;
    run(s, 5);
    EXPECT(VERDICT_WARN, "Marginal signal");
    run(s, 100);
    EXPECT(VERDICT_GOOD, "Clean link");

    s.sym_errors = 5;
    run(s, 100);
    EXPECT(VERDICT_BAD, "Bad signal");
    s.sym_errors = 0;
    run(s, 100);
    s.crc_errors = 20; /* of 1000 frames per sample */
    run(s, 10);
    EXPECT(VERDICT_BAD, "Corrupted frames");
    link_monitor_reset_counters(&m);
    CHECK(m.crc_total == 0 && !link_monitor_tick(&m, 0));
    link_monitor_feed(&m, NULL, now);
    EXPECT(VERDICT_BAD, "PHY not responding");
}

static void test_down(void)
{
    begin(0);
    phy_sample_t s = { 0 };
    run(s, 5);
    EXPECT(VERDICT_INFO, "No signal");
    CHECK(m.drops == 0 && m.event_count == 0);
    s.page_received = true;
    s.partner = 0x01e1;
    run(s, 5);
    EXPECT(VERDICT_BAD, "Partner can't hear us");
    CHECK(strstr(link_monitor_verdict(&m, now).action, "1-2"));
    s.mdix = true;
    run(s, 1);
    CHECK(strstr(link_monitor_verdict(&m, now).action, "3-6"));
    s.partner |= LPA_ACK;
    run(s, 1);
    EXPECT(VERDICT_INFO, "Negotiating");
    run(s, 40);
    EXPECT(VERDICT_WARN, "Heard, but no link");
    s.page_received = false;
    run(s, 31);
    EXPECT(VERDICT_INFO, "No signal");
}

static void test_drops(void)
{
    begin(UINT32_MAX - 2000); /* timestamps wrap during the test */
    phy_sample_t s = up_100(), down = { 0 }, glitch = up_100();
    glitch.link_dropped = true;
    run(s, 50);
    run(glitch, 1);
    run(s, 50);
    CHECK(m.drops == 1);
    EXPECT(VERDICT_WARN, "Link dropped");
    CHECK(strstr(link_monitor_verdict(&m, now).action, "Cable check"));
    CHECK(!strstr(link_monitor_verdict(&m, now).action, "Cable tab"));
    run(down, 1);
    CHECK(link_monitor_event(&m, 0)->speed_100); /* records the mode that was lost */
    run(s, 10);
    run(down, 1);
    EXPECT(VERDICT_BAD, "Link is flapping");
    run(s, 10);
    EXPECT(VERDICT_BAD, "Link is flapping");
    run(s, 310);
    EXPECT(VERDICT_GOOD, "Clean link");
    CHECK(m.drops == 3);

    link_monitor_expect_drop(&m, now);
    run(down, 20);
    run(s, 50);
    CHECK(m.drops == 3);
    EXPECT(VERDICT_GOOD, "Clean link");
    run(down, 1);
    CHECK(m.drops == 4); /* only one drop is excused */
    for (int i = 0; i < 40; i++) {
        run(s, 1);
        run(down, 1);
    }
    CHECK(m.event_count == LINK_EVENTS && link_monitor_event(&m, LINK_EVENTS - 1) && !link_monitor_event(&m, LINK_EVENTS));
}

static void test_modes(void)
{
    begin(0);
    phy_sample_t s = up_100();
    s.speed_100 = false;
    s.partner = 0x4061;
    run(s, 50);
    EXPECT(VERDICT_INFO, "Linked at 10M");
    s.full_duplex = false;
    s.partner_autoneg = false;
    run(s, 50);
    EXPECT(VERDICT_WARN, "Duplex mismatch risk");
}

static const uint8_t s_lldp[] = {
    0x01, 0x80, 0xc2, 0, 0, 0x0e, 2, 0, 0, 0, 0, 1, 0x88, 0xcc,
    0x02, 7, 4, 2, 0, 0, 0, 0, 1,                  /* chassis: MAC */
    0x04, 6, 5, 'G', 'i', '0', '/', '7',           /* port: name */
    0x06, 2, 0, 120,
    0x08, 4, 'd', 'e', 's', 'k',
    0x0a, 3, 's', 'w', '1',
    0x10, 12, 5, 1, 10, 0, 0, 2, 2, 0, 0, 0, 1, 0, /* management IPv4 */
    0xfe, 6, 0x00, 0x80, 0xc2, 1, 0, 42,           /* port VLAN */
    0, 0,
};
static const uint8_t s_cdp[] = {
    0x01, 0, 0x0c, 0xcc, 0xcc, 0xcc, 2, 0, 0, 0, 0, 1, 0, 56, 0xaa, 0xaa, 3, 0, 0, 0x0c, 0x20, 0,
    2, 180, 0, 0,
    0, 1, 0, 7, 's', 'w', '2',
    0, 2, 0, 17, 0, 0, 0, 1, 1, 1, 0xcc, 0, 4, 10, 0, 0, 3,
    0, 3, 0, 9, 'F', 'a', '0', '/', '1',
    0, 10, 0, 6, 0, 7,
    0, 6, 0, 5, 'X',
};

static void test_neighbor(void)
{
    neighbor_t n = { 0 };
    CHECK(neighbor_parse(s_lldp, sizeof(s_lldp), 5, &n));
    CHECK(!n.cdp && !strcmp(n.name, "sw1") && !strcmp(n.port, "Gi0/7") && !strcmp(n.description, "desk"));
    CHECK(n.src[0] == 2 && n.src[5] == 1);
    CHECK(n.vlan == 42 && !strcmp(n.mgmt_ip, "10.0.0.2") && n.ttl_s == 120 && n.seen_ms == 5);
    CHECK(neighbor_parse(s_cdp, sizeof(s_cdp), 6, &n));
    CHECK(n.cdp && !strcmp(n.name, "sw2") && !strcmp(n.port, "Fa0/1") && n.vlan == 7);
    CHECK(!strcmp(n.mgmt_ip, "10.0.0.3") && !strcmp(n.description, "X"));

    /* Truncated and corrupted frames. Exact-size heap copies let the sanitizer catch overreads. */
    const struct { const uint8_t *p; size_t len; } frames[] = { { s_lldp, sizeof(s_lldp) }, { s_cdp, sizeof(s_cdp) } };
    srand(1);
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < 200000; i++) {
            size_t len = (size_t)rand() % (frames[f].len + 1);
            uint8_t *c = malloc(len ? len : 1);
            memcpy(c, frames[f].p, len);
            for (int k = rand() % 4; k && len > 14; k--) {
                c[14 + (size_t)rand() % (len - 14)] = (uint8_t)rand();
            }
            neighbor_parse(c, len, 0, &n);
            free(c);
        }
    }
}

static neighbor_t announce(bool cdp, uint8_t mac, const char *name, uint16_t ttl_s, uint32_t seen_ms)
{
    neighbor_t n = { .valid = true, .cdp = cdp, .src = { 2, 0, 0, 0, 0, mac }, .ttl_s = ttl_s, .seen_ms = seen_ms };
    snprintf(n.name, sizeof(n.name), "%s", name);
    return n;
}

static void add(neighbors_t *ns, neighbor_t n)
{
    neighbors_add(ns, &n);
}

static void test_neighbors(void)
{
    /* Seen on a real port: an access point sends LLDP and passes on CDP from the switch behind it. */
    neighbors_t ns = { 0 };
    add(&ns, announce(true, 1, "router", 121, 0));
    add(&ns, announce(false, 2, "ap", 180, 10));
    add(&ns, announce(true, 1, "router", 121, 20));
    CHECK(ns.lldp.valid && !strcmp(ns.lldp.name, "ap"));
    CHECK(ns.cdp.valid && !strcmp(ns.cdp.name, "router") && ns.cdp.seen_ms == 20);

    /* One switch speaking both protocols is not behind itself, whichever arrives first... */
    ns = (neighbors_t) { 0 };
    add(&ns, announce(true, 1, "sw.example.net", 180, 0));
    add(&ns, announce(false, 1, "sw", 120, 0));
    CHECK(ns.lldp.valid && !ns.cdp.valid);
    add(&ns, announce(true, 1, "sw.example.net", 180, 0));
    CHECK(ns.lldp.valid && !ns.cdp.valid);
    /* ...or if it uses a different address for each. */
    add(&ns, announce(true, 9, "sw", 180, 0));
    CHECK(!ns.cdp.valid);
    /* Its own CDP must not hide the switch behind it. */
    add(&ns, announce(true, 3, "far", 180, 0));
    add(&ns, announce(true, 1, "sw", 180, 0));
    CHECK(ns.cdp.valid && !strcmp(ns.cdp.name, "far"));

    /* Each lasts for its own hold time, across clock wrap-around. */
    ns = (neighbors_t) { 0 };
    const uint32_t t = UINT32_MAX - 5000;
    add(&ns, announce(false, 1, "a", 10, t));
    add(&ns, announce(true, 2, "b", 20, t));
    neighbors_expire(&ns, t - 1); /* the clock was read just before the frame arrived */
    neighbors_expire(&ns, t + 10000);
    CHECK(ns.lldp.valid && ns.cdp.valid);
    neighbors_expire(&ns, t + 10001);
    CHECK(!ns.lldp.valid && ns.cdp.valid);
    neighbors_expire(&ns, t + 20001);
    CHECK(!ns.cdp.valid);

    /* A hold time of 0 means the sender is going away. */
    add(&ns, announce(false, 1, "a", 120, 0));
    add(&ns, announce(false, 1, "a", 0, 0));
    CHECK(!ns.lldp.valid);
}

int main(void)
{
    test_quality();
    test_down();
    test_drops();
    test_modes();
    test_neighbor();
    test_neighbors();
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
