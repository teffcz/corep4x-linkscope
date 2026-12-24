/* Router: settings check, served subnet choice, boot mode, DHCP check and VLAN sorting. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "router_core.h"
#include "vlan_tag.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static const uint8_t k_mac[6] = { 0x02, 0, 0, 0, 0, 0x01 };
static const uint8_t k_other_mac[6] = { 0x02, 0, 0, 0, 0, 0x02 };
#define K_XID 0x12345678u
#define ETH   14
#define IP    20
#define UDP   8
#define BOOTP (ETH + IP + UDP)   /* offset of the BOOTP header in a frame */
#define OPTS  (BOOTP + 240)      /* offset of the options in a frame */

static void test_config(void)
{
    CHECK(!router_config_error(&(router_config_t){ 10, 0, false, false }));
    CHECK(!router_config_error(&(router_config_t){ 0, 20, false, false }));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0, false, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 7, 7, false, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 4095, 0, false, false }), "VLANs are 1 to 4094"));
}

static void test_subnet(void)
{
    CHECK(router_pick_subnet(ROUTER_IP(10,0,0,5), 0xffffff00) == 50);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,50,7), 0xffffff00) == 60);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,60,7), 0xffffff00) == 50);
    CHECK(router_pick_subnet(ROUTER_IP(192,168,1,7), 0xffffc000) == 0);    /* 192.168.0-63 covers both */
    CHECK(router_pick_subnet(ROUTER_IP(192,168,3,7), 0xffff0000) == 0);
}

static void test_boot(void)
{
    CHECK(router_boot_wanted(true, ROUTER_BOOT_MARKER));
    CHECK(!router_boot_wanted(false, ROUTER_BOOT_MARKER));   /* power cut or crash */
    CHECK(!router_boot_wanted(true, 0));
}

/* Replaces the options of a probe-shaped frame, zeroing whatever followed them. */
static void set_options(uint8_t *f, const uint8_t *opts, size_t n)
{
    memset(f + OPTS, 0, ROUTER_PROBE_LEN - OPTS);
    memcpy(f + OPTS, opts, n);
}

/* Turns a written probe into an offer from server: op 2, ports swapped, option 53 = 2, option 54 = server. */
static size_t make_offer(uint8_t *f, uint32_t xid, const uint8_t mac[6], uint32_t server)
{
    router_probe_write(f, mac, xid);
    f[BOOTP] = 2;
    f[ETH + IP] = 0; f[ETH + IP + 1] = 67;
    f[ETH + IP + 2] = 0; f[ETH + IP + 3] = 68;
    for (int i = 0; i < 4; i++) {
        f[ETH + 12 + i] = (uint8_t)(server >> (24 - 8 * i));
    }
    f[ETH + 10] = f[ETH + 11] = 0;
    uint32_t sum = 0;
    for (int i = 0; i < IP; i += 2) {
        sum += (uint32_t)f[ETH + i] << 8 | f[ETH + i + 1];
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    f[ETH + 10] = (uint8_t)((~sum) >> 8);
    f[ETH + 11] = (uint8_t)(~sum);
    const uint8_t opts[] = { 53, 1, 2, 54, 4, (uint8_t)(server >> 24), (uint8_t)(server >> 16), (uint8_t)(server >> 8), (uint8_t)server, 255 };
    set_options(f, opts, sizeof(opts));
    return ROUTER_PROBE_LEN;
}

static void test_probe(void)
{
    uint8_t p[ROUTER_PROBE_LEN];
    router_probe_write(p, k_mac, K_XID);
    CHECK(!memcmp(p, "\xff\xff\xff\xff\xff\xff", 6));
    CHECK(!memcmp(p + 6, k_mac, 6));
    CHECK(p[12] == 0x08 && p[13] == 0x00);
    CHECK(p[ETH] == 0x45);
    uint32_t sum = 0;
    for (int i = 0; i < IP; i += 2) {
        sum += (uint32_t)p[ETH + i] << 8 | p[ETH + i + 1];
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    CHECK(sum == 0xffff);
    CHECK(p[ETH + 9] == 17);                                   /* UDP */
    CHECK(p[ETH + IP] == 0 && p[ETH + IP + 1] == 68);          /* from port 68 */
    CHECK(p[ETH + IP + 2] == 0 && p[ETH + IP + 3] == 67);      /* to port 67 */
    CHECK(p[BOOTP] == 1 && p[BOOTP + 1] == 1 && p[BOOTP + 2] == 6);
    CHECK(p[BOOTP + 10] == 0x80 && p[BOOTP + 11] == 0);        /* broadcast flag */
    CHECK(!memcmp(p + BOOTP + 28, k_mac, 6));                  /* chaddr */
    CHECK(!memcmp(p + OPTS, "\x35\x01\x01\xff", 4));           /* option 53 = 1, end */
    CHECK(p[ROUTER_PROBE_LEN - 1] == 0);                       /* zero padded */
}

static void test_reply(void)
{
    uint8_t f[ROUTER_PROBE_LEN], probe[ROUTER_PROBE_LEN];
    const uint32_t server = ROUTER_IP(10, 0, 0, 1);

    router_probe_write(probe, k_mac, K_XID);
    CHECK(router_probe_reply(probe, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);   /* our own probe */

    make_offer(f, K_XID, k_mac, server);
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == server);

    make_offer(f, K_XID + 1, k_mac, server);
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);       /* wrong xid */

    make_offer(f, K_XID, k_other_mac, server);
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);       /* wrong chaddr */

    make_offer(f, K_XID, k_mac, server);
    const uint8_t nak[] = { 53, 1, 6, 54, 4, 10, 0, 0, 1, 255 };
    set_options(f, nak, sizeof(nak));
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);       /* NAK */

    make_offer(f, K_XID, k_mac, server);
    const uint8_t no_server[] = { 53, 1, 2, 255 };
    set_options(f, no_server, sizeof(no_server));
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == server);  /* falls back to the IPv4 source */

    make_offer(f, K_XID, k_mac, server);
    const uint8_t long_opt[] = { 53, 200, 2 };                             /* runs past the end */
    set_options(f, long_opt, sizeof(long_opt));
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);

    make_offer(f, K_XID, k_mac, server);
    const uint8_t bad54[] = { 53, 1, 2, 54, 2, 10, 0, 255 };              /* option 54 not 4 bytes */
    set_options(f, bad54, sizeof(bad54));
    CHECK(router_probe_reply(f, ROUTER_PROBE_LEN, k_mac, K_XID) == 0);
}

static void test_reply_truncated(void)
{
    uint8_t f[ROUTER_PROBE_LEN];
    make_offer(f, K_XID, k_mac, ROUTER_IP(10, 0, 0, 1));
    for (size_t len = 0; len < ROUTER_PROBE_LEN; len++) {
        uint8_t *p = malloc(len ? len : 1);   /* exact size, so ASan sees any read past len */
        CHECK(p != NULL);
        if (!p) {
            return;
        }
        memcpy(p, f, len);
        CHECK(router_probe_reply(p, len, k_mac, K_XID) == 0);
        free(p);
    }
}

/* Inserts a VLAN tag after the addresses. Returns the new length. */
static size_t tag_frame(const uint8_t *src, size_t len, uint16_t vid, uint8_t *dst)
{
    memcpy(dst, src, VLAN_TAG_AT);
    vlan_tag_write(dst + VLAN_TAG_AT, vid);
    memcpy(dst + VLAN_TAG_AT + VLAN_TAG_LEN, src + VLAN_TAG_AT, len - VLAN_TAG_AT);
    return len + VLAN_TAG_LEN;
}

static void sort_case(const uint8_t *in, size_t in_len, const router_config_t *c, router_side_t want,
                      const uint8_t *want_bytes, size_t want_len)
{
    uint8_t frame[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    memcpy(frame, in, in_len);
    size_t len = in_len;
    CHECK(router_sort(frame, &len, c) == want);
    CHECK(len == want_len);
    CHECK(!memcmp(frame, want_bytes, want_len));
}

static void test_sort(void)
{
    uint8_t plain[ROUTER_PROBE_LEN], t10[ROUTER_PROBE_LEN + VLAN_TAG_LEN], t0[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    uint8_t t30[ROUTER_PROBE_LEN + VLAN_TAG_LEN], t20[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    router_probe_write(plain, k_mac, K_XID);
    const size_t n10 = tag_frame(plain, ROUTER_PROBE_LEN, 10, t10);
    const size_t n0 = tag_frame(plain, ROUTER_PROBE_LEN, 0, t0);
    const size_t n30 = tag_frame(plain, ROUTER_PROBE_LEN, 30, t30);
    const size_t n20 = tag_frame(plain, ROUTER_PROBE_LEN, 20, t20);
    const router_config_t served10 = { 10, 0, false, false }, served0 = { 0, 20, false, false };

    sort_case(t10, n10, &served10, ROUTER_SIDE_SERVED, plain, ROUTER_PROBE_LEN);
    sort_case(plain, ROUTER_PROBE_LEN, &served10, ROUTER_SIDE_UPSTREAM, plain, ROUTER_PROBE_LEN);
    sort_case(t0, n0, &served10, ROUTER_SIDE_UPSTREAM, plain, ROUTER_PROBE_LEN);
    sort_case(t30, n30, &served10, ROUTER_SIDE_NONE, t30, n30);

    sort_case(plain, ROUTER_PROBE_LEN, &served0, ROUTER_SIDE_SERVED, plain, ROUTER_PROBE_LEN);
    sort_case(t20, n20, &served0, ROUTER_SIDE_UPSTREAM, plain, ROUTER_PROBE_LEN);
}

/* Steps every 100 ms from t0 for 5 s. Returns the index of the start action (-1 if none) and counts probes. */
static int run_to_start(router_serve_t *s, const router_inputs_t *in, uint32_t t0, int *probes)
{
    int start_at = -1;
    *probes = 0;
    for (uint32_t i = 0; i <= 50; i++) {
        router_action_t a = router_serve_step(s, in, t0 + i * 100);
        if (a == ROUTER_SEND_PROBE) {
            (*probes)++;
        }
        if (a == ROUTER_START_SERVING) {
            start_at = (int)i;
        }
    }
    return start_at;
}

static void test_serve_subnet_free(void)
{
    CHECK(router_subnet_free(60, ROUTER_IP(192,168,50,7), 0xffffff00));
    CHECK(!router_subnet_free(50, ROUTER_IP(192,168,50,7), 0xffffff00));
    CHECK(router_subnet_free(50, ROUTER_IP(10,0,0,5), 0xffffff00));
    CHECK(!router_subnet_free(60, ROUTER_IP(192,168,1,5), 0xffff0000));
}

static void test_serve_no_link_and_upstream(void)
{
    router_serve_t s = { 0 };
    router_inputs_t down = { false, 0, 0, 0, false };
    CHECK(router_serve_step(&s, &down, 1000) == ROUTER_DO_NOTHING);
    CHECK(s.state == ROUTER_NO_LINK);

    router_inputs_t no_ip = { true, 0, 0, 0, false };
    for (uint32_t i = 0; i <= 600; i++) {
        CHECK(router_serve_step(&s, &no_ip, 1000 + i * 100) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_NO_UPSTREAM);
}

static void test_serve_timeline(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    int probes;
    int start_at = run_to_start(&s, &up, 1000, &probes);
    CHECK(probes == 4);              /* t, t+1500, t+3000, t+4500 */
    CHECK(start_at == 50);           /* once, at t+5000 */
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 50);
}

static void test_serve_offer(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    CHECK(router_serve_step(&s, &up, 1000) == ROUTER_SEND_PROBE);

    router_inputs_t offer = { true, ROUTER_IP(10,0,0,5), 0xffffff00, ROUTER_IP(10,0,0,1), false };
    CHECK(router_serve_step(&s, &offer, 1100) == ROUTER_DO_NOTHING);
    CHECK(s.state == ROUTER_OTHER_SERVER);
    CHECK(s.other_server == ROUTER_IP(10,0,0,1));

    for (uint32_t i = 2; i <= 200; i++) {
        CHECK(router_serve_step(&s, &up, 1000 + i * 100) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_OTHER_SERVER);
    CHECK(s.other_server == ROUTER_IP(10,0,0,1));

    router_inputs_t down = { false, 0, 0, 0, false };
    CHECK(router_serve_step(&s, &down, 30000) == ROUTER_DO_NOTHING);
    CHECK(s.state == ROUTER_NO_LINK);

    CHECK(router_serve_step(&s, &up, 31000) == ROUTER_SEND_PROBE);   /* checks anew */
    CHECK(s.state == ROUTER_CHECKING);
    int probes;
    CHECK(run_to_start(&s, &up, 31100, &probes) == 49);
}

static void test_serve_link_down_while_serving(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    int probes;
    run_to_start(&s, &up, 1000, &probes);
    CHECK(s.state == ROUTER_SERVING);

    router_inputs_t down = { false, 0, 0, 0, false };
    CHECK(router_serve_step(&s, &down, 7000) == ROUTER_STOP_SERVING);
    CHECK(s.state == ROUTER_NO_LINK);
    CHECK(router_serve_step(&s, &down, 7100) == ROUTER_DO_NOTHING);
    CHECK(s.state == ROUTER_NO_LINK);
}

static void test_serve_upstream_no_address_while_serving(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    int probes;
    run_to_start(&s, &up, 1000, &probes);

    router_inputs_t no_ip = { true, 0, 0, 0, false };
    for (uint32_t i = 0; i <= 100; i++) {
        CHECK(router_serve_step(&s, &no_ip, 7000 + i * 100) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 50);
}

static void test_serve_upstream_moves_onto_subnet(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    int probes;
    run_to_start(&s, &up, 1000, &probes);
    CHECK(s.subnet == 50);

    router_inputs_t moved = { true, ROUTER_IP(192,168,50,7), 0xffffff00, 0, false };
    CHECK(router_serve_step(&s, &moved, 7000) == ROUTER_STOP_SERVING);
    CHECK(s.state != ROUTER_SERVING);
    CHECK(router_serve_step(&s, &moved, 7100) == ROUTER_SEND_PROBE);
    CHECK(s.state == ROUTER_CHECKING);
    CHECK(s.subnet == 60);
    CHECK(run_to_start(&s, &moved, 7200, &probes) == 49);
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 60);
}

static void test_serve_keeps_subnet_60(void)
{
    router_serve_t s = { 0 };
    router_inputs_t on60 = { true, ROUTER_IP(192,168,50,7), 0xffffff00, 0, false };
    int probes;
    run_to_start(&s, &on60, 1000, &probes);
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 60);

    router_inputs_t moved = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    for (uint32_t i = 0; i <= 100; i++) {
        CHECK(router_serve_step(&s, &moved, 7000 + i * 100) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 60);
}

static void test_serve_no_subnet(void)
{
    router_serve_t s = { 0 };
    router_inputs_t slash16 = { true, ROUTER_IP(192,168,1,5), 0xffff0000, 0, false };
    for (uint32_t i = 0; i <= 600; i++) {
        CHECK(router_serve_step(&s, &slash16, 1000 + i * 100) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_NO_SUBNET);
}

static void test_serve_wrap(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    int probes;
    CHECK(run_to_start(&s, &up, 0xFFFFF000u, &probes) == 50);
    CHECK(probes == 4);
    CHECK(s.state == ROUTER_SERVING);
}

static void test_wifi_config(void)
{
    CHECK(!router_config_error(&(router_config_t){ 0, 0, true, false }));
    CHECK(!router_config_error(&(router_config_t){ 7, 0, true, false }));
    CHECK(!router_config_error(&(router_config_t){ 4095, 0, true, false }));   /* served is ignored with Wi-Fi */
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0, false, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 4095, true, false }), "VLANs are 1 to 4094"));
}

static void test_wifi_sort(void)
{
    uint8_t plain[ROUTER_PROBE_LEN], t10[ROUTER_PROBE_LEN + VLAN_TAG_LEN], t20[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    router_probe_write(plain, k_mac, K_XID);
    const size_t n10 = tag_frame(plain, ROUTER_PROBE_LEN, 10, t10);
    const size_t n20 = tag_frame(plain, ROUTER_PROBE_LEN, 20, t20);
    const router_config_t wifi_untagged = { 0, 0, true, false }, wifi20 = { 0, 20, true, false };

    sort_case(plain, ROUTER_PROBE_LEN, &wifi_untagged, ROUTER_SIDE_UPSTREAM, plain, ROUTER_PROBE_LEN);
    sort_case(t10, n10, &wifi_untagged, ROUTER_SIDE_NONE, t10, n10);

    sort_case(plain, ROUTER_PROBE_LEN, &wifi20, ROUTER_SIDE_NONE, plain, ROUTER_PROBE_LEN);
    sort_case(t20, n20, &wifi20, ROUTER_SIDE_UPSTREAM, plain, ROUTER_PROBE_LEN);
    sort_case(t10, n10, &wifi20, ROUTER_SIDE_NONE, t10, n10);
}

static void test_wifi_ssid(void)
{
    const uint8_t mac[6] = { 1, 2, 3, 4, 0x1a, 0x2b };
    char ssid[ROUTER_SSID_SIZE];
    router_ssid(mac, ssid);
    CHECK(!strcmp(ssid, "LinkScope-1A2B"));
}

static void test_wifi_password(void)
{
    const uint8_t zeros[8] = { 0 };
    char pw[ROUTER_PASSWORD_SIZE];
    router_password_make(zeros, pw);
    CHECK(!strcmp(pw, "aaaaaaaa"));
    CHECK(router_password_ok(pw));

    for (unsigned v = 0; v < 256; v++) {
        uint8_t rnd[8];
        memset(rnd, (int)v, sizeof(rnd));
        router_password_make(rnd, pw);
        CHECK(router_password_ok(pw));
    }

    CHECK(!router_password_ok(""));
    CHECK(!router_password_ok("aaaaaaa"));
    CHECK(!router_password_ok("aaaaaaa0"));
    CHECK(!router_password_ok("aaaaaaaaa"));
    CHECK(!router_password_ok("aaaaaaai"));   /* i is left out of the alphabet */
    CHECK(router_password_ok("23456789"));
}

static void test_wifi_qr(void)
{
    char qr[ROUTER_QR_SIZE];
    router_wifi_qr("LinkScope-1A2B", "aaaaaaaa", qr);
    CHECK(!strcmp(qr, "WIFI:T:WPA;S:LinkScope-1A2B;P:aaaaaaaa;;"));
}

static void test_wifi_serve(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, true };
    CHECK(router_serve_step(&s, &up, 1000) == ROUTER_START_SERVING);    /* no probe */
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 50);

    router_inputs_t down = { false, 0, 0, 0, true };
    CHECK(router_serve_step(&s, &down, 7000) == ROUTER_DO_NOTHING);     /* the Wi-Fi network stays up */
    CHECK(s.state == ROUTER_SERVING);

    router_inputs_t moved = { true, ROUTER_IP(192,168,50,7), 0xffffff00, 0, true };
    CHECK(router_serve_step(&s, &moved, 8000) == ROUTER_STOP_SERVING);
    CHECK(router_serve_step(&s, &moved, 8100) == ROUTER_START_SERVING);
    CHECK(s.state == ROUTER_SERVING);
    CHECK(s.subnet == 60);
}

static void test_wifi_serve_before_start(void)
{
    router_serve_t s = { 0 };
    router_inputs_t down = { false, 0, 0, 0, true };
    CHECK(router_serve_step(&s, &down, 1000) == ROUTER_DO_NOTHING);
    CHECK(s.state == ROUTER_NO_LINK);

    router_serve_t t = { 0 };
    router_inputs_t no_ip = { true, 0, 0, 0, true };
    CHECK(router_serve_step(&t, &no_ip, 1000) == ROUTER_DO_NOTHING);
    CHECK(t.state == ROUTER_NO_UPSTREAM);
}

static void test_wifi_serve_failed(void)
{
    const uint32_t t = 0xfffffc00u;   /* the retry wait crosses the uint32_t wrap */
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, true };
    CHECK(router_serve_step(&s, &up, t - 100) == ROUTER_START_SERVING);
    router_serve_failed(&s, ROUTER_NO_WIFI, t);
    CHECK(s.state == ROUTER_NO_WIFI);
    for (uint32_t i = 0; i < ROUTER_RETRY_MS; i += 100) {
        CHECK(router_serve_step(&s, &up, t + i) == ROUTER_DO_NOTHING);
    }
    CHECK(s.state == ROUTER_NO_WIFI);
    CHECK(router_serve_step(&s, &up, t + ROUTER_RETRY_MS) == ROUTER_START_SERVING);
    CHECK(s.state == ROUTER_SERVING);
}

static void test_serve_failed_vlan_retries(void)
{
    router_serve_t s = { 0 };
    router_inputs_t up = { true, ROUTER_IP(10,0,0,5), 0xffffff00, 0, false };
    CHECK(router_serve_step(&s, &up, 1000) == ROUTER_SEND_PROBE);
    router_serve_failed(&s, ROUTER_NO_UPSTREAM, 2000);
    CHECK(s.state == ROUTER_NO_UPSTREAM);
    CHECK(router_serve_step(&s, &up, 2000 + ROUTER_RETRY_MS - 1) == ROUTER_DO_NOTHING);
    CHECK(router_serve_step(&s, &up, 2000 + ROUTER_RETRY_MS) == ROUTER_SEND_PROBE);
    CHECK(s.state == ROUTER_CHECKING);
}

static void test_up_wifi_config(void)
{
    CHECK(!router_config_error(&(router_config_t){ .up_wifi = true }));
    CHECK(!router_config_error(&(router_config_t){ .served = 10, .up_wifi = true }));
    CHECK(!strcmp(router_config_error(&(router_config_t){ .wifi = true, .up_wifi = true }),
                  "Wi-Fi can be on one side only"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ .served = 4095, .up_wifi = true }),
                  "VLANs are 1 to 4094"));
}

static void test_up_wifi_sort(void)
{
    uint8_t plain[ROUTER_PROBE_LEN], t10[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    router_probe_write(plain, k_mac, K_XID);
    const size_t n10 = tag_frame(plain, ROUTER_PROBE_LEN, 10, t10);
    const router_config_t up0 = { .served = 0, .up_wifi = true }, up10 = { .served = 10, .up_wifi = true };

    sort_case(plain, ROUTER_PROBE_LEN, &up0, ROUTER_SIDE_SERVED, plain, ROUTER_PROBE_LEN);
    sort_case(t10, n10, &up0, ROUTER_SIDE_NONE, t10, n10);

    sort_case(t10, n10, &up10, ROUTER_SIDE_SERVED, plain, ROUTER_PROBE_LEN);
    sort_case(plain, ROUTER_PROBE_LEN, &up10, ROUTER_SIDE_NONE, plain, ROUTER_PROBE_LEN);
}

static void test_saved_list(void)
{
    router_saved_t s = { 0 };
    char name[8], pw[8];
    for (int i = 1; i <= 6; i++) {
        snprintf(name, sizeof(name), "net%d", i);
        snprintf(pw, sizeof(pw), "pw%d", i);
        router_saved_add(&s, name, pw);
    }
    CHECK(s.count == ROUTER_SAVED_MAX);
    CHECK(!strcmp(s.net[0].ssid, "net6") && !strcmp(s.net[4].ssid, "net2"));
    CHECK(router_saved_find(&s, "net1") == -1);
    CHECK(router_saved_find(&s, "net4") == 2);

    router_saved_add(&s, "net3", "new");        /* existing name: to the top, new password */
    CHECK(s.count == ROUTER_SAVED_MAX);
    CHECK(!strcmp(s.net[0].ssid, "net3") && !strcmp(s.net[0].password, "new"));
    CHECK(!strcmp(s.net[1].ssid, "net6") && !strcmp(s.net[4].ssid, "net2"));

    router_saved_up(&s, 2);                     /* swaps 2 and 1 */
    CHECK(!strcmp(s.net[1].ssid, "net5") && !strcmp(s.net[2].ssid, "net6"));
    router_saved_up(&s, 0);
    CHECK(!strcmp(s.net[0].ssid, "net3"));
    router_saved_up(&s, 5);
    router_saved_up(&s, 9);
    CHECK(s.count == ROUTER_SAVED_MAX);
    CHECK(!strcmp(s.net[0].ssid, "net3") && !strcmp(s.net[1].ssid, "net5"));

    router_saved_forget(&s, 1);                 /* closes the gap */
    CHECK(s.count == ROUTER_SAVED_MAX - 1);
    CHECK(!strcmp(s.net[1].ssid, "net6") && !strcmp(s.net[3].ssid, "net2"));
    router_saved_forget(&s, 9);
    CHECK(s.count == ROUTER_SAVED_MAX - 1);
}

static void test_saved_clean(void)
{
    router_saved_t s = { 0 };
    router_saved_add(&s, "home", "password1");
    s.count = 9;
    router_saved_clean(&s);
    CHECK(s.count == 0);

    router_saved_add(&s, "home", "password1");
    memset(s.net[0].ssid, 'x', ROUTER_NET_SSID);   /* no terminator */
    router_saved_clean(&s);
    CHECK(s.count == 0);

    router_saved_add(&s, "home", "password1");
    router_saved_clean(&s);
    CHECK(s.count == 1);
}

static void test_signal(void)
{
    CHECK(!strcmp(router_signal(-60), "strong"));
    CHECK(!strcmp(router_signal(-61), "fair"));
    CHECK(!strcmp(router_signal(-72), "fair"));
    CHECK(!strcmp(router_signal(-73), "weak"));
    CHECK(!strcmp(router_signal(0), "-"));        /* 0 is unknown, not strong */
}

/* Steps from t0 to t1 every 100 ms. Returns the actions seen as a count of CONNECT and the last SCAN time (0 if none). */
static int count_action(router_join_t *j, const router_join_in_t *in, uint32_t t0, uint32_t t1,
                        router_join_action_t want, uint32_t *last_at)
{
    int n = 0;
    *last_at = 0;
    for (uint32_t t = t0; t <= t1; t += 100) {
        if (router_join_step(j, in, t) == want) {
            n++;
            *last_at = t;
        }
    }
    return n;
}

static void test_join_prefers_order(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "second", "password2");
    router_saved_add(&saved, "first", "password1");
    const router_net_t seen[] = { { "first", -80, ROUTER_NET_PASSWORD_NEEDED }, { "second", -40, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 2 };

    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_SCAN);
    CHECK(j.state == ROUTER_WIFI_SEARCHING);
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_NOTHING);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 200) == ROUTER_JOIN_CONNECT);
    CHECK(j.state == ROUTER_WIFI_JOINING);
    CHECK(!strcmp(j.target.ssid, "first"));    /* first saved, not the stronger one */
}

static void test_join_none_in_range(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "elsewhere", -50, ROUTER_NET_OPEN } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_SCAN);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_PICK);
    in.scan_done = false;
    CHECK(router_join_step(&j, &in, 9900) == ROUTER_JOIN_NOTHING);
    CHECK(router_join_step(&j, &in, 10000) == ROUTER_JOIN_SCAN);
    CHECK(j.state == ROUTER_WIFI_PICK);
}

static void test_join_user_wrong_password(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "wrongpass", 1000);
    CHECK(j.state == ROUTER_WIFI_JOINING && j.by_user);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 1100) == ROUTER_JOIN_CONNECT);   /* retried */
    CHECK(router_join_step(&j, &in, 1200) == ROUTER_JOIN_NOTHING);   /* two in a row: reported at once */
    CHECK(j.state == ROUTER_WIFI_WRONG_PASSWORD);
    in.fail = ROUTER_FAIL_NONE;
    uint32_t last;
    CHECK(count_action(&j, &in, 1200, 61000, ROUTER_JOIN_CONNECT, &last) == 0);
    CHECK(j.state == ROUTER_WIFI_WRONG_PASSWORD);
}

static void test_join_user_success_saves(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "password1", 1000);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.joined = true;
    CHECK(router_join_step(&j, &in, 3000) == ROUTER_JOIN_SAVE);
    CHECK(j.state == ROUTER_WIFI_JOINED);
    CHECK(!strcmp(j.target.password, "password1"));
    CHECK(router_join_step(&j, &in, 3100) == ROUTER_JOIN_NOTHING);
}

/* Plays the router: a scan finishes at the step after it is asked for. Counts CONNECT and SCAN actions. */
static int play_scans(router_join_t *j, router_join_in_t *in, uint32_t t0, uint32_t t1, bool pending, int *scans)
{
    int connects = 0;
    *scans = 0;
    for (uint32_t t = t0; t <= t1; t += 100) {
        in->scan_done = pending;
        pending = false;
        router_join_action_t a = router_join_step(j, in, t);
        if (a == ROUTER_JOIN_SCAN) {
            (*scans)++;
            pending = true;
        }
        if (a == ROUTER_JOIN_CONNECT) {
            connects++;
        }
    }
    in->scan_done = false;
    return connects;
}

static void test_join_saved_bad_falls_back(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "second", "password2");
    router_saved_add(&saved, "first", "password1");
    const router_net_t seen[] = { { "first", -50, ROUTER_NET_PASSWORD_NEEDED }, { "second", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 2 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 200) == ROUTER_JOIN_CONNECT);   /* retry 1 */
    CHECK(router_join_step(&j, &in, 300) == ROUTER_JOIN_SCAN);      /* two in a row: bad at once */
    CHECK(j.state == ROUTER_WIFI_SEARCHING);
    in.fail = ROUTER_FAIL_NONE;

    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 500) == ROUTER_JOIN_CONNECT);
    CHECK(!strcmp(j.target.ssid, "second"));
    in.scan_done = false;
    in.fail = ROUTER_FAIL_NOT_FOUND;
    CHECK(router_join_step(&j, &in, 600) == ROUTER_JOIN_CONNECT);
    CHECK(router_join_step(&j, &in, 700) == ROUTER_JOIN_CONNECT);
    CHECK(router_join_step(&j, &in, 800) == ROUTER_JOIN_SCAN);
    in.fail = ROUTER_FAIL_NONE;

    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 900) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_PICK);
    in.scan_done = false;
    int scans;
    CHECK(play_scans(&j, &in, 1000, 30000, false, &scans) == 1);  /* the not-found one is retried at a rescan */
    CHECK(!strcmp(j.target.ssid, "second"));                     /* the password one never is */
    CHECK(scans == 1);                                           /* one rescan at 10.9 s, then joining */
}

static void test_join_user_while_joined(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    in.joined = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_JOINED);

    router_join_user(&j, "other", "password2", 1000);      /* still joined on this step */
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    CHECK(j.state == ROUTER_WIFI_JOINING);
    in.joined = false;
    CHECK(router_join_step(&j, &in, 1100) == ROUTER_JOIN_NOTHING);
    in.joined = true;
    CHECK(router_join_step(&j, &in, 3000) == ROUTER_JOIN_SAVE);
    CHECK(!strcmp(j.target.ssid, "other"));
}

static void test_join_timeout_retried(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    CHECK(router_join_step(&j, &in, 19900) == ROUTER_JOIN_NOTHING);
    CHECK(router_join_step(&j, &in, 20000) == ROUTER_JOIN_SCAN);   /* no answer in 20 s */
    CHECK(j.state == ROUTER_WIFI_SEARCHING);

    int scans;
    CHECK(play_scans(&j, &in, 20100, 40000, true, &scans) == 1);   /* PICK, then the 10 s rescan connects again */
    CHECK(j.state == ROUTER_WIFI_JOINING);
    CHECK(!strcmp(j.target.ssid, "home"));
}

static void test_join_password_not_retried(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_CONNECT);
    CHECK(router_join_step(&j, &in, 200) == ROUTER_JOIN_SCAN);
    in.fail = ROUTER_FAIL_NONE;

    int scans;
    CHECK(play_scans(&j, &in, 300, 60000, true, &scans) == 0);
    CHECK(scans >= 5);                                             /* still rescanning every 10 s */
    CHECK(j.state == ROUTER_WIFI_PICK);
}

static void test_join_rescan_never_joins(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    in.joined = true;
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_NOTHING);

    in.joined = false;
    router_join_rescan(&j);                                        /* Change network */
    CHECK(j.state == ROUTER_WIFI_PICK);
    int scans;
    CHECK(play_scans(&j, &in, 200, 60000, false, &scans) == 0);    /* the saved network is listed, not joined */
    CHECK(scans >= 5);
    CHECK(j.state == ROUTER_WIFI_PICK);
}

static void test_join_lost_then_others(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.scan_done = false;
    in.joined = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_JOINED);

    in.joined = false;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    CHECK(j.state == ROUTER_WIFI_REJOINING);
    uint32_t last;
    CHECK(count_action(&j, &in, 100, 25000, ROUTER_JOIN_CONNECT, &last) == 5);
    CHECK(last == 25000);
    CHECK(router_join_step(&j, &in, 29900) == ROUTER_JOIN_NOTHING);
    CHECK(router_join_step(&j, &in, 30000) == ROUTER_JOIN_SCAN);
    CHECK(j.state == ROUTER_WIFI_SEARCHING);
    CHECK(j.tried == 0);

    in.joined = true;
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 31000) == ROUTER_JOIN_CONNECT);   /* seen again: back to the saved network */
}

static void test_join_retries_before_reporting(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "wrongpass", 1000);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_NOT_FOUND;                                /* a radio failure first */
    CHECK(router_join_step(&j, &in, 1100) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 1200) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_NOT_FOUND;                                /* last two: not both passwords */
    CHECK(router_join_step(&j, &in, 1300) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_NOT_FOUND);
    in.fail = ROUTER_FAIL_NONE;

    router_join_user(&j, "home", "wrongpass", 2000);                /* a new join has its own retries */
    CHECK(router_join_step(&j, &in, 2000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 2100) == ROUTER_JOIN_CONNECT);
    CHECK(router_join_step(&j, &in, 2200) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_WRONG_PASSWORD);
}

static void test_join_mixed_is_not_password(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "password1", 1000);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 1100) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_NOT_FOUND;
    CHECK(router_join_step(&j, &in, 1200) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 1300) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_NOT_FOUND);                       /* P, N, P: the last two differ */
}

static void test_join_window_ends_without_retry(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "password1", 1000);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_NOT_FOUND;
    CHECK(router_join_step(&j, &in, 21000) == ROUTER_JOIN_NOTHING); /* after 20 s: no retry, reported */
    CHECK(j.state == ROUTER_WIFI_NOT_FOUND);
}

static void test_join_failed_then_joined(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "password1", 1000);
    CHECK(router_join_step(&j, &in, 1000) == ROUTER_JOIN_CONNECT);
    in.joined = false;
    CHECK(router_join_step(&j, &in, 21000) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_NOT_FOUND);
    in.joined = true;                                              /* the address came after the 20 s */
    CHECK(router_join_step(&j, &in, 22000) == ROUTER_JOIN_SAVE);
    CHECK(j.state == ROUTER_WIFI_JOINED);
    CHECK(!strcmp(j.target.password, "password1"));

    router_join_user(&j, "home", "wrongpass", 30000);
    in.joined = false;
    CHECK(router_join_step(&j, &in, 30000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 30100) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&j, &in, 30200) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_WRONG_PASSWORD);
    in.fail = ROUTER_FAIL_NONE;
    in.joined = true;
    CHECK(router_join_step(&j, &in, 31000) == ROUTER_JOIN_SAVE);  /* the address came late: the join is good */
    CHECK(j.state == ROUTER_WIFI_JOINED && !strcmp(j.target.ssid, "home"));
}

static void test_join_marks_follow_forget_and_up(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "third", "password3");
    router_saved_add(&saved, "second", "password2");
    router_saved_add(&saved, "first", "password1");   /* first, second, third */
    const router_net_t seen[] = { { "second", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    /* "second" failed for a password: bad at index 1 */
    j.bad = 1u << 1;
    router_join_forgot(&j, 0);                  /* first is removed; second is now at 0 */
    router_saved_forget(&saved, 0);
    CHECK(j.bad == 1u << 0);
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_SCAN);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_NOTHING);  /* second is still bad: nothing to join */
    CHECK(j.state == ROUTER_WIFI_PICK);

    router_saved_up(&saved, 1);                 /* third moves above second */
    router_join_moved_up(&j, 1);
    CHECK(j.bad == 1u << 1);                    /* the mark stays on second */
    router_join_rescan_keep(&j);
    in.scan_done = false;
    CHECK(router_join_step(&j, &in, 200) == ROUTER_JOIN_SCAN);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 300) == ROUTER_JOIN_NOTHING);  /* second still barred */
    CHECK(j.state == ROUTER_WIFI_PICK);
}

static void test_join_marks_tried_follow(void)
{
    router_join_t j = { 0 };
    j.tried = 1u << 2;
    router_join_forgot(&j, 0);
    CHECK(j.tried == 1u << 1);
    router_join_moved_up(&j, 1);
    CHECK(j.tried == 1u << 0);
}

static void test_join_change_keeps_never_join(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "second", "password2");
    router_saved_add(&saved, "first", "password1");
    const router_net_t seen[] = { { "first", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = seen, .seen_count = 1 };

    router_join_rescan(&j);                     /* Change network: nothing joins by itself */
    router_join_forgot(&j, 0);                  /* forget the first one: the second is now at 0 */
    router_saved_forget(&saved, 0);
    int scans;
    in.scan_done = false;
    const router_net_t seen2[] = { { "second", -50, ROUTER_NET_PASSWORD_NEEDED } };
    in.seen = seen2;
    in.seen_count = 1;
    CHECK(play_scans(&j, &in, 0, 30000, false, &scans) == 0);
    CHECK(j.state == ROUTER_WIFI_PICK);
}

static void test_join_rescan_keeps_marks(void)
{
    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "password1");
    const router_net_t none[] = { { "elsewhere", -50, ROUTER_NET_OPEN } };
    const router_net_t home[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t j = { 0 };
    router_join_in_t in = { .saved = &saved, .seen = none, .seen_count = 1 };

    router_join_step(&j, &in, 0);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_NOTHING);     /* PICK: home is not in range */
    in.scan_done = false;

    j.bad = 1u << 0;                            /* home failed for its password earlier */
    router_join_rescan_keep(&j);                /* Rescan: a scan only */
    CHECK(router_join_step(&j, &in, 100) == ROUTER_JOIN_SCAN);
    in.scan_done = true;
    in.seen = home;
    CHECK(router_join_step(&j, &in, 200) == ROUTER_JOIN_NOTHING);  /* marked: not joined */
    in.scan_done = false;

    j.bad = 0;                                  /* a saved network that appears joins by itself */
    router_join_rescan_keep(&j);
    CHECK(router_join_step(&j, &in, 300) == ROUTER_JOIN_SCAN);
    in.scan_done = true;
    CHECK(router_join_step(&j, &in, 400) == ROUTER_JOIN_CONNECT);
    CHECK(!strcmp(j.target.ssid, "home"));
}

/* One attempt takes about 12 s on the board: each retry has its own 20 s window, so the second password
 * failure at 24 s is still a failure of the join, and two in a row are reported without a third attempt. */
static void test_join_slow_attempts_report_password(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "wrongpass", 0);
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;                                /* at 12 s */
    CHECK(router_join_step(&j, &in, 12000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;                                /* at 24 s, past the first 20 s window */
    CHECK(router_join_step(&j, &in, 24000) == ROUTER_JOIN_NOTHING);
    CHECK(j.state == ROUTER_WIFI_WRONG_PASSWORD);
    in.fail = ROUTER_FAIL_NONE;

    router_saved_t saved = { 0 };
    router_saved_add(&saved, "home", "wrongpass");
    const router_net_t seen[] = { { "home", -50, ROUTER_NET_PASSWORD_NEEDED } };
    router_join_t k = { 0 };
    router_join_in_t kin = { .saved = &saved, .seen = seen, .seen_count = 1 };
    router_join_step(&k, &kin, 0);
    kin.scan_done = true;
    CHECK(router_join_step(&k, &kin, 0) == ROUTER_JOIN_CONNECT);
    kin.scan_done = false;
    kin.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&k, &kin, 12000) == ROUTER_JOIN_CONNECT);
    kin.fail = ROUTER_FAIL_PASSWORD;
    CHECK(router_join_step(&k, &kin, 24000) == ROUTER_JOIN_SCAN);  /* bad at once, not a third attempt */
    CHECK(k.bad == 1u << 0);
    kin.fail = ROUTER_FAIL_NONE;
}

/* A window that runs out with no failure event still reports, as before. */
static void test_join_window_timeout_still_reports(void)
{
    router_join_t j = { 0 };
    router_join_in_t in = { 0 };
    router_join_step(&j, &in, 0);
    router_join_user(&j, "home", "password1", 0);
    CHECK(router_join_step(&j, &in, 0) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_PASSWORD;                                /* at 12 s */
    CHECK(router_join_step(&j, &in, 12000) == ROUTER_JOIN_CONNECT);
    in.fail = ROUTER_FAIL_NONE;
    CHECK(router_join_step(&j, &in, 31999) == ROUTER_JOIN_NOTHING);
    CHECK(router_join_step(&j, &in, 32000) == ROUTER_JOIN_NOTHING);  /* the second window ends: one failure */
    CHECK(j.state == ROUTER_WIFI_NOT_FOUND);
}

int main(void)
{
    test_up_wifi_config();
    test_up_wifi_sort();
    test_saved_list();
    test_saved_clean();
    test_signal();
    test_join_prefers_order();
    test_join_none_in_range();
    test_join_user_wrong_password();
    test_join_user_success_saves();
    test_join_saved_bad_falls_back();
    test_join_lost_then_others();
    test_join_user_while_joined();
    test_join_timeout_retried();
    test_join_password_not_retried();
    test_join_rescan_never_joins();
    test_join_retries_before_reporting();
    test_join_slow_attempts_report_password();
    test_join_window_timeout_still_reports();
    test_join_mixed_is_not_password();
    test_join_window_ends_without_retry();
    test_join_failed_then_joined();
    test_join_marks_follow_forget_and_up();
    test_join_marks_tried_follow();
    test_join_change_keeps_never_join();
    test_join_rescan_keeps_marks();
    test_wifi_config();
    test_wifi_sort();
    test_wifi_ssid();
    test_wifi_password();
    test_wifi_qr();
    test_wifi_serve();
    test_wifi_serve_before_start();
    test_wifi_serve_failed();
    test_serve_failed_vlan_retries();
    test_config();
    test_subnet();
    test_boot();
    test_probe();
    test_reply();
    test_reply_truncated();
    test_sort();
    test_serve_subnet_free();
    test_serve_no_link_and_upstream();
    test_serve_timeline();
    test_serve_offer();
    test_serve_link_down_while_serving();
    test_serve_upstream_no_address_while_serving();
    test_serve_upstream_moves_onto_subnet();
    test_serve_keeps_subnet_60();
    test_serve_no_subnet();
    test_serve_wrap();
    if (s_failed) {
        printf("%d failed\n", s_failed);
        return 1;
    }
    printf("router: all passed\n");
    return 0;
}
