/* Load: allowed settings, frames, pacing and the device list. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "device_list.h"
#include "load_gen.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static void test_config(void)
{
    load_config_t c = load_defaults();
    CHECK(c.to == LOAD_TO_GATEWAY && !load_config_error(&c));
    c.packet = LOAD_PING;
    c.percent = 100;
    c.seconds = 600;
    CHECK(!load_config_error(&c));
    load_set_target(&c, LOAD_TO_BROADCAST);
    CHECK(c.percent == 1 && c.packet == LOAD_TEST_FRAME && c.seconds == 600 && !load_config_error(&c));
    c.percent = 50; /* chosen on purpose, so kept between groups */
    load_set_target(&c, LOAD_TO_MULTICAST);
    CHECK(c.percent == 50 && !load_config_error(&c));
    c.packet = LOAD_PING;
    CHECK(load_config_error(&c));
    c = load_defaults();
    c.size = 63;
    CHECK(load_config_error(&c));
    c.size = 1519;
    CHECK(load_config_error(&c));
    c = load_defaults();
    c.percent = 101;
    CHECK(load_config_error(&c));
    c.percent = 0;
    CHECK(load_config_error(&c));
    c = load_defaults();
    c.seconds = 1801;
    CHECK(load_config_error(&c));
    c.seconds = LOAD_UNTIL_STOPPED;
    CHECK(!load_config_error(&c));
    load_set_target(&c, LOAD_TO_MULTICAST);
    CHECK(c.seconds == LOAD_UNTIL_STOPPED && !load_config_error(&c));

    uint8_t ip[4] = { 9, 9, 9, 9 };
    static const char *const bad[] = { "", "1", "1.2.3", "1.2.3.", "1.2.3.256", "1.2.3.4.", "1.2.3.4.5", "1..3.4",
                                       "0.1.2.3", "127.0.0.1", "224.0.0.1", "255.255.255.255", "1.2.3.0004", "a.b.c.d", " 1.2.3.4" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (load_parse_ip(bad[i], ip)) {
            printf("FAIL accepted \"%s\"\n", bad[i]);
            s_failed++;
        }
    }
    CHECK(ip[0] == 9);
    CHECK(load_parse_ip("192.168.1.20", ip) && ip[0] == 192 && ip[1] == 168 && ip[2] == 1 && ip[3] == 20);
}

static uint16_t sum16(const uint8_t *b, size_t len, uint32_t s)
{
    for (size_t i = 0; i < len; i++) {
        s += i % 2 ? b[i] : b[i] << 8;
    }
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return s;
}

static void test_frames(void)
{
    ping_route_t r = { { 2, 0, 0, 0, 0, 1 }, { 2, 0, 0, 0, 0, 2 }, { 10, 0, 0, 5 }, { 10, 0, 0, 1 } };
    static const uint16_t sizes[] = { 64, 65, 512, 1518 };
    for (int i = 0; i < 4; i++) {
        load_config_t c = load_defaults();
        c.size = sizes[i];
        const size_t len = c.size - 4u;
        uint8_t *f = malloc(len); /* exact size, so the sanitizer catches overruns */
        CHECK(load_frame_build(f, &c, &r, 0xbeef, 0x12345678) == len);
        CHECK(!memcmp(f, r.dst_mac, 6) && !memcmp(f + 6, r.src_mac, 6) && f[12] == 0x88 && f[13] == 0xb5);
        CHECK(!memcmp(f + 14, "\xbe\xef\x12\x34\x56\x78", 6));

        c.packet = LOAD_UDP;
        CHECK(load_frame_build(f, &c, &r, 0xbeef, 0x12345678) == len);
        CHECK(f[12] == 8 && f[13] == 0 && f[23] == 17 && f[22] == 64 && f[36] == 0 && f[37] == 9);
        CHECK(sum16(f + 14, 20, 0) == 0xffff);
        CHECK((size_t)(f[38] << 8 | f[39]) == len - 34);
        const uint32_t pseudo = 17 + (uint32_t)(len - 34) + 0x0a00 + 5 + 0x0a00 + 1;
        CHECK(sum16(f + 34, len - 34, pseudo) == 0xffff);
        CHECK(!memcmp(f + 42, "\xbe\xef\x12\x34\x56\x78", 6));

        c.packet = LOAD_PING;
        CHECK(load_frame_build(f, &c, &r, 0xbeef, 0x12345678) == len && f[23] == 1 && f[34] == 8);
        free(f);
    }

    uint8_t f[64];
    load_config_t c = load_defaults();
    c.size = 64;
    c.packet = LOAD_UDP;
    load_set_target(&c, LOAD_TO_MULTICAST);
    load_group_route(c.to, &r);
    load_frame_build(f, &c, &r, 1, 1);
    CHECK(!memcmp(f, "\x01\x00\x5e\x7f\x00\x01", 6) && !memcmp(f + 30, "\xef\xff\x00\x01", 4) && f[22] == 1);
    load_set_target(&c, LOAD_TO_BROADCAST);
    load_group_route(c.to, &r);
    load_frame_build(f, &c, &r, 1, 1);
    CHECK(!memcmp(f, "\xff\xff\xff\xff\xff\xff", 6) && !memcmp(f + 30, "\xff\xff\xff\xff", 4));
}

/* Wakes every step_us; the "driver" takes at most cap frames each time. */
static unsigned simulate(load_run_t *l, uint16_t size, uint8_t percent, unsigned step_us, unsigned cap)
{
    load_config_t c = load_defaults();
    c.size = size;
    c.percent = percent;
    uint64_t now = 7000000;
    load_start(l, &c, now);
    CHECK(load_due(l, now) == 0 && load_active(l)); /* no target yet */
    now += 40000;
    load_begin(l, 100000, now);
    unsigned worst = 0;
    while (l->state == LOAD_RUNNING) {
        unsigned n = load_due(l, now);
        worst = n > worst ? n : worst;
        load_sent(l, n > cap ? cap : n);
        now += step_us;
    }
    return worst;
}

static void test_pacing(void)
{
    load_run_t l;
    simulate(&l, 1518, 10, 1000, 30);
    CHECK(l.state == LOAD_DONE && l.sent >= 8125 && l.sent <= 8129);
    CHECK(load_asked_kbps(&l) == 10000 && load_achieved_kbps(&l) >= 9990 && load_achieved_kbps(&l) <= 10010);
    simulate(&l, 1518, 100, 1000, 30);
    CHECK(l.sent >= 81265 && l.sent <= 81280);
    simulate(&l, 64, 1, 1000, 30);
    CHECK(l.sent >= 14878 && l.sent <= 14884);
    /* Too fast for the driver: never more than one burst, and the shortfall shows. */
    CHECK(simulate(&l, 64, 100, 1000, 30) == LOAD_BURST);
    CHECK(l.sent >= 299000 && l.sent <= 300100 && load_achieved_kbps(&l) < 21000);
    /* The driver stalls, then recovers: no catching up beyond one burst. */
    simulate(&l, 1518, 50, 1000, 0);
    CHECK(l.sent == 0 && load_achieved_kbps(&l) == 0);
    CHECK(simulate(&l, 1518, 50, 200000, 1000) == LOAD_BURST);

    load_config_t c = load_defaults();
    /* A month without a limit, waking every 100 seconds, then normally: still paced right. */
    c.seconds = LOAD_UNTIL_STOPPED;
    load_start(&l, &c, 0);
    load_begin(&l, 100000, 0);
    uint64_t now = 0;
    for (int i = 0; i < 26000; i++) {
        load_sent(&l, load_due(&l, now += 100000000));
    }
    const uint64_t before = l.sent;
    for (int i = 0; i < 10000; i++) {
        load_sent(&l, load_due(&l, now += 1000));
    }
    CHECK(l.state == LOAD_RUNNING && l.sent - before >= 8120 && l.sent - before <= 8160);
    CHECK(load_achieved_kbps(&l) >= 9900 && load_achieved_kbps(&l) <= 10100);

    c = load_defaults();
    load_start(&l, &c, 5);
    load_end(&l, LOAD_NO_TARGET, 10);
    load_end(&l, LOAD_STOPPED, 20);
    CHECK(l.state == LOAD_NO_TARGET && load_achieved_kbps(&l) == 0);
    load_begin(&l, 100000, 30);
    CHECK(l.state == LOAD_NO_TARGET);

    load_start(&l, &c, 0);
    load_answered(&l, 1);
    CHECK(l.answered == 0);
    load_begin(&l, 100000, 0);
    load_answered(&l, 1);
    load_due(&l, 10000000);
    CHECK(l.state == LOAD_DONE);
    load_answered(&l, 10500000);
    load_answered(&l, 11000001); /* too late */
    CHECK(l.answered == 2);
}

static void hear(device_list_t *l, uint8_t last, uint8_t mac, uint32_t now)
{
    uint8_t f[42] = { [12] = 8, 6, 0, 1, 8, 0, 6, 4, 0, 1, 2, 0, 0, 0, 0, mac, 10, 0, 0, last };
    device_list_learn(l, f, sizeof(f), now);
}

static void test_devices(void)
{
    device_list_t l = { 0 };
    hear(&l, 30, 1, 0);
    hear(&l, 10, 2, 0);
    hear(&l, 20, 3, 0);
    hear(&l, 10, 4, 5); /* same address, new hardware */
    CHECK(l.count == 3 && l.items[0].ip[3] == 10 && l.items[1].ip[3] == 20 && l.items[2].ip[3] == 30);
    CHECK(l.items[0].mac[5] == 4 && l.items[0].seen_ms == 5);

    uint8_t f[42] = { [12] = 8, 6, 0, 1, 8, 0, 6, 4, 0, 1, 2, 0, 0, 0, 0, 9, 0, 0, 0, 0 };
    device_list_learn(&l, f, sizeof(f), 0); /* a probe has no address yet */
    f[28] = 10;
    device_list_learn(&l, f, 41, 0);
    f[22] = 3; /* a group address can't send */
    device_list_learn(&l, f, sizeof(f), 0);
    CHECK(l.count == 3);

    l = (device_list_t) { 0 };
    const uint32_t t = UINT32_MAX - 10; /* the clock wraps on the way */
    for (int i = 0; i < DEVICES_MAX; i++) {
        hear(&l, (uint8_t)(100 + i), 1, t + (uint32_t)(i == 7 ? 0 : 1 + i));
    }
    CHECK(l.count == DEVICES_MAX);
    hear(&l, 50, 1, t + 100);
    CHECK(l.count == DEVICES_MAX && l.items[0].ip[3] == 50);
    hear(&l, 200, 1, t + 101); /* drops .100, heard longest ago after .107 */
    CHECK(l.items[1].ip[3] == 101 && l.items[DEVICES_MAX - 1].ip[3] == 200);
    for (int i = 0; i < DEVICES_MAX; i++) {
        CHECK(l.items[i].ip[3] != 107 && (!i || l.items[i].ip[3] > l.items[i - 1].ip[3]));
    }
    srand(1);
    for (int i = 0; i < 100000; i++) {
        hear(&l, (uint8_t)(1 + rand() % 255), 1, (uint32_t)i);
        CHECK(l.count == DEVICES_MAX);
    }
}

int main(void)
{
    test_config();
    test_frames();
    test_pacing();
    test_devices();
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
