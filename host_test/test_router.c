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
    CHECK(!router_config_error(&(router_config_t){ 10, 0, false }));
    CHECK(!router_config_error(&(router_config_t){ 0, 20, false }));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 7, 7, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 4095, 0, false }), "VLANs are 1 to 4094"));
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
    const router_config_t served10 = { 10, 0, false }, served0 = { 0, 20, false };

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
    CHECK(!router_config_error(&(router_config_t){ 0, 0, true }));
    CHECK(!router_config_error(&(router_config_t){ 7, 0, true }));
    CHECK(!router_config_error(&(router_config_t){ 4095, 0, true }));   /* served is ignored with Wi-Fi */
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0, false }), "Served and upstream must differ"));
    CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 4095, true }), "VLANs are 1 to 4094"));
}

static void test_wifi_sort(void)
{
    uint8_t plain[ROUTER_PROBE_LEN], t10[ROUTER_PROBE_LEN + VLAN_TAG_LEN], t20[ROUTER_PROBE_LEN + VLAN_TAG_LEN];
    router_probe_write(plain, k_mac, K_XID);
    const size_t n10 = tag_frame(plain, ROUTER_PROBE_LEN, 10, t10);
    const size_t n20 = tag_frame(plain, ROUTER_PROBE_LEN, 20, t20);
    const router_config_t wifi_untagged = { 0, 0, true }, wifi20 = { 0, 20, true };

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

int main(void)
{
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
