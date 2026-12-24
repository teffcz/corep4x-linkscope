/* Custom packets: the send command, frames and pacing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "custom_gen.h"
#include "vlan_tag.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static const char *parse(const char *line, custom_config_t *c)
{
    static char buf[600];
    char *argv[32];
    int argc = 0;
    snprintf(buf, sizeof(buf), "%s", line);
    for (char *p = strtok(buf, " "); p && argc < 32; p = strtok(NULL, " ")) {
        argv[argc++] = p;
    }
    return custom_parse(argc, argv, c);
}

static void test_command(void)
{
    custom_config_t c;
    CHECK(!parse("to 02:00:00:00:00:01", &c));
    CHECK(!c.to_gateway && !memcmp(c.mac, "\x02\0\0\0\0\x01", 6) && c.vlan == 0 && c.type == 0x88b5 && c.size == 64
          && c.rate == 1 && c.count == 1 && c.data_len == 0 && !custom_to_group(&c));
    CHECK(!parse("to 02-aB-00-00-00-01 vlan 20 type 0x0800 size 1518 rate 1000 count 600000 data 00fF10", &c));
    CHECK(c.mac[1] == 0xab && c.vlan == 20 && c.type == 0x800 && c.size == 1518 && c.rate == 1000 && c.count == 600000);
    CHECK(c.data_len == 3 && !memcmp(c.data, "\x00\xff\x10", 3));
    CHECK(!parse("to gateway type 86dd", &c) && c.to_gateway && c.type == 0x86dd);
    CHECK(!parse("to broadcast rate 100 count 100", &c) && custom_to_group(&c));
    CHECK(!parse("to 0200000000ff", &c) && c.mac[5] == 0xff);

    static const char *const bad[] = {
        "", "to", "02:00:00:00:00:01", "vlan 5 to 02:00:00:00:00:01", "to 02:00:00:00:00", "to 02:00:00:00:00:01:02",
        "to 02:00-00:00:00:01", "to 02.00.00.00.00.01", "to 0g0000000001", "to 00:00:00:00:00:00", "to 02:00:00:00:00:01 vlan",
        "to gateway vlan 0", "to gateway vlan 4095", "to gateway vlan -1", "to gateway vlan 1x", "to gateway type 5ff",
        "to gateway type 10000", "to gateway type +800", "to gateway size 63", "to gateway size 1519", "to gateway rate 0",
        "to gateway rate 1001", "to gateway count 0", "to gateway count 600001 rate 1000", "to gateway count 601",
        "to broadcast rate 101", "to 01:00:5e:00:00:01 rate 101", "to gateway data 0", "to gateway data 0x", "to gateway data 00zz",
        "to gateway colour red", "to gateway count 99999999999999999999",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (!parse(bad[i], &c)) {
            printf("FAIL accepted \"%s\"\n", bad[i]);
            s_failed++;
        }
    }

    /* The data has to fit: 46 bytes at size 64, and 64 at most. */
    char line[400] = "to gateway data ";
    for (int bytes = 1; bytes <= 65; bytes++) {
        strcat(line, "a5");
        CHECK(!parse(line, &c) == (bytes <= 46));
        char big[420];
        snprintf(big, sizeof(big), "%s size 200", line);
        CHECK(!parse(big, &c) == (bytes <= 64));
    }
}

static void test_frames(void)
{
    static const uint8_t dst[6] = { 2, 0, 0, 0, 0, 1 }, src[6] = { 2, 0, 0, 0, 0, 2 };
    static const uint16_t sizes[] = { 64, 65, 1518 };
    for (int i = 0; i < 3; i++) {
        for (int tagged = 0; tagged < 2; tagged++) {
            custom_config_t c = custom_defaults();
            c.size = sizes[i];
            c.vlan = tagged ? 4094 : 0;
            c.type = 0x1234;
            const size_t len = c.size - 4u + (tagged ? 4 : 0), head = tagged ? 18 : 14;
            CHECK(len <= FRAME_LARGE);
            uint8_t *f = malloc(len); /* exact size, so the sanitizer catches overruns */
            CHECK(custom_frame_build(f, &c, dst, src) == len);
            CHECK(!memcmp(f, dst, 6) && !memcmp(f + 6, src, 6));
            CHECK(!tagged || !memcmp(f + 12, "\x81\x00\x0f\xfe", 4));
            CHECK(f[head - 2] == 0x12 && f[head - 1] == 0x34 && f[head] == 0 && f[head + 1] == 1);
            CHECK(f[len - 1] == (uint8_t)(len - head - 1));
            c.fill = FILL_ONES;
            custom_frame_build(f, &c, dst, src);
            CHECK(f[head] == 0xff && f[len - 1] == 0xff);
            c.fill = FILL_ZEROS;
            custom_frame_build(f, &c, dst, src);
            CHECK(f[head] == 0 && f[len - 1] == 0);
            c.fill = FILL_ONES; /* data wins, with zeros after it */
            c.data_len = 2;
            c.data[0] = 0xca;
            c.data[1] = 0xfe;
            custom_frame_build(f, &c, dst, src);
            CHECK(f[head] == 0xca && f[head + 1] == 0xfe && f[head + 2] == 0 && f[len - 1] == 0);
            free(f);
        }
    }
}

static void test_vlan(void)
{
    static const uint8_t dst[6] = { 2, 0, 0, 0, 0, 1 }, src[6] = { 2, 0, 0, 0, 0, 2 };
    custom_config_t c = custom_defaults();
    c.vlan = 0x123;
    uint8_t tagged[68], plain[64], copy[68];
    const size_t len = custom_frame_build(tagged, &c, dst, src);
    c.vlan = 0;
    CHECK(len == 64 && custom_frame_build(plain, &c, dst, src) == 60);
    CHECK(vlan_tagged(tagged, len) && !vlan_tagged(plain, 60) && !vlan_tagged(tagged, 17));
    tagged[14] |= 0xe0; /* a priority isn't part of the VLAN number */
    memcpy(copy, tagged, len);
    CHECK(vlan_strip(tagged, len, 0x124) == 0 && vlan_strip(tagged, len, 0x23) == 0 && !memcmp(copy, tagged, len));
    CHECK(vlan_strip(plain, 60, 0x123) == 0);
    CHECK(vlan_strip(tagged, len, 0x123) == 60 && !memcmp(tagged, plain, 60));
}

/* Wakes every step_us until the run ends, and returns how long it took. */
static uint64_t simulate(custom_run_t *r, uint16_t rate, uint32_t count, unsigned step_us, unsigned cap)
{
    custom_config_t c = custom_defaults();
    c.rate = rate;
    c.count = count;
    uint64_t now = 5000000;
    custom_start(r, &c, now);
    CHECK(custom_due(r, now) == 0 && custom_active(r));
    custom_begin(r, now);
    while (custom_active(r)) {
        const unsigned n = custom_due(r, now);
        CHECK(n <= LOAD_BURST);
        custom_sent(r, n > cap ? cap : n, now);
        now += step_us;
    }
    return r->end_us - r->start_us;
}

static void test_pacing(void)
{
    custom_run_t r = { 0 };
    CHECK(simulate(&r, 1, 1, 1000, 30) == 0 && r.sent == 1 && r.state == LOAD_DONE);
    CHECK(simulate(&r, 1, 5, 1000, 30) == 4000000 && r.sent == 5);
    CHECK(simulate(&r, 1000, 3000, 1000, 30) == 2999000 && r.sent == 3000);
    CHECK(simulate(&r, 100, 1000, 7000, 30) < 10000000 && r.sent == 1000);
    CHECK(simulate(&r, 1000, 600000, 1000, 30) == 599999000 && r.sent == 600000);
    /* The link never takes a frame: still ends. */
    CHECK(simulate(&r, 1000, 600000, 1000, 0) <= 601100000 && r.sent == 0 && r.state == LOAD_STOPPED);
    custom_end(&r, LOAD_LINK_LOST, 1);
    CHECK(r.state == LOAD_STOPPED);
    custom_begin(&r, 1);
    CHECK(r.state == LOAD_STOPPED && custom_due(&r, 2) == 0);
}

int main(void)
{
    test_command();
    test_frames();
    test_vlan();
    test_pacing();
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
