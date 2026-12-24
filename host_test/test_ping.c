/* Send test: frames, pacing, losses, outages and verdicts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ping_check.h"
#include "ping_frame.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)
static int s_failed;

static ping_check_t p;
static uint64_t now;
static uint32_t due[2]; /* replies on their way back */
static bool have[2];

enum { KEEP, LOSE };
typedef int (*fate_t)(uint32_t seq);
static int keep(uint32_t seq) { (void)seq; return KEEP; }
static int lose(uint32_t seq) { (void)seq; return LOSE; }
static int lose_large(uint32_t seq) { return seq % 2 && seq % 20 == 1 ? LOSE : KEEP; }
static int lose_both(uint32_t seq) { return seq % 20 < 2 ? LOSE : KEEP; }
static int lose_four_large(uint32_t seq) { return seq % 2 && seq < 8 ? LOSE : KEEP; }

/* Steps 1 ms at a time; replies come back 2 ms after sending. */
static uint32_t run(uint64_t ms, fate_t fate)
{
    uint32_t sent = 0;
    for (uint64_t i = 0; i < ms; i++) {
        now += 1000;
        if (have[1]) {
            ping_check_reply(&p, (uint16_t)due[1], now);
        }
        have[1] = have[0];
        due[1] = due[0];
        have[0] = false;
        ping_check_tick(&p, now);
        uint32_t seq;
        while (ping_check_next(&p, now, &seq)) {
            sent++;
            if (fate(seq) == KEEP) {
                due[0] = seq;
                have[0] = true;
            }
        }
    }
    return sent;
}

static void begin(ping_mode_t mode)
{
    memset(&p, 0, sizeof(p));
    now = 5000000;
    have[0] = have[1] = false;
    ping_check_start(&p, mode, now);
}

#define EXPECT(l, t) do { const verdict_t v = ping_check_verdict(&p, now); \
    if (v.level != (l) || strcmp(v.title, t)) { \
        printf("FAIL %s:%d: got %d \"%s\"\n", __func__, __LINE__, v.level, v.title); s_failed++; } \
    if (strlen(v.cause) > 42 || strlen(v.action) > 42) { printf("FAIL too long: %s\n", v.title); s_failed++; } } while (0)

static void test_quick(void)
{
    memset(&p, 0, sizeof(p));
    EXPECT(VERDICT_INFO, "Ready");
    begin(PING_QUICK);
    const uint32_t first = run(5000, keep);
    CHECK(first >= 499 && first <= 501);
    EXPECT(VERDICT_INFO, "Testing...");
    run(5100, keep);
    CHECK(p.state == PING_DONE && p.sent == 1000);
    CHECK(p.answered[PING_SMALL] == 500 && p.answered[PING_LARGE] == 500 && p.rtt_total_us == 2000 * 1000);
    EXPECT(VERDICT_GOOD, "Send side looks good");
    CHECK(ping_check_recent(&p, p.end_us).replies == 1000); /* the graph covers the whole run */
    CHECK(ping_check_bucket(&p, p.end_us, 20)->replies == 25);
    now += 3600 * 1000000ull;
    EXPECT(VERDICT_GOOD, "Send side looks good"); /* doesn't fade after the run */

    begin(PING_QUICK);
    run(11200, lose);
    CHECK(p.state == PING_DONE && p.lost[0] + p.lost[1] == 1000);
    CHECK(ping_check_recent(&p, p.end_us).lost[0] == 500);
    EXPECT(VERDICT_INFO, "No answer");

    begin(PING_QUICK);
    run(11200, lose_large);
    CHECK(p.lost[PING_LARGE] == 50 && !p.lost[PING_SMALL] && !p.outage_count);
    EXPECT(VERDICT_BAD, "Send side suspect");

    begin(PING_QUICK);
    run(11200, lose_four_large);
    EXPECT(VERDICT_WARN, "Some replies lost");

    begin(PING_QUICK);
    run(11200, lose_both);
    EXPECT(VERDICT_WARN, "Some replies lost");

    begin(PING_QUICK);
    run(1000, lose_large);
    ping_check_rx_errors(&p, 1, now);
    run(10200, lose_large);
    EXPECT(VERDICT_WARN, "Can't tell");
}

static void test_ending(void)
{
    begin(PING_QUICK);
    run(3000, keep);
    ping_check_offline(&p, now);
    CHECK(p.state == PING_LINK_LOST && !p.lost[0] && !p.lost[1]);
    EXPECT(VERDICT_BAD, "Link dropped");
    CHECK(run(1000, keep) == 0);

    begin(PING_QUICK);
    run(50, keep);
    ping_check_end(&p, PING_STOPPED, now);
    CHECK(p.sent == p.answered[0] + p.answered[1]);
    EXPECT(VERDICT_INFO, "Stopped");
    CHECK(run(1000, keep) == 0);

    begin(PING_QUICK);
    ping_check_end(&p, PING_NO_TARGET, now);
    EXPECT(VERDICT_WARN, "Gateway not found");
    ping_check_end(&p, PING_STOPPED, now); /* already over */
    CHECK(p.state == PING_NO_TARGET);
}

static void test_replies(void)
{
    begin(PING_CONTINUOUS);
    uint32_t seq;
    CHECK(ping_check_next(&p, now, &seq) && seq == 0);
    CHECK(!ping_check_next(&p, now, &seq));
    ping_check_reply(&p, 1, now);     /* not sent yet */
    ping_check_reply(&p, 0xffff, now);
    CHECK(!p.answered[0] && !p.answered[1]);
    ping_check_reply(&p, 0, now + 100);
    ping_check_reply(&p, 0, now + 200); /* duplicate */
    CHECK(p.answered[0] == 1 && p.rtt_total_us == 100);

    now += PING_CONTINUOUS_US;
    CHECK(ping_check_next(&p, now, &seq) && seq == 1);
    ping_check_reply(&p, 1, now + PING_TIMEOUT_US + 1); /* too late */
    CHECK(!p.answered[1]);
    ping_check_tick(&p, now + PING_TIMEOUT_US + 1);
    CHECK(p.lost[1] == 1);

    now += PING_CONTINUOUS_US;
    CHECK(ping_check_next(&p, now, &seq));
    ping_check_unsent(&p);
    CHECK(p.sent == 2 && p.next_seq == 2);

    /* A stalled sender skips ahead instead of bursting. */
    now += 60 * 1000000ull;
    int burst = 0;
    while (ping_check_next(&p, now, &seq)) {
        burst++;
    }
    CHECK(burst == 1);
}

static void test_continuous(void)
{
    begin(PING_CONTINUOUS);
    run(1000, keep);
    EXPECT(VERDICT_INFO, "Measuring");
    run(60000, keep);
    CHECK(p.sent >= 609 && p.sent <= 611);
    EXPECT(VERDICT_GOOD, "Send side looks good");

    run(1400, lose);
    CHECK(p.outage_count == 1 && ping_check_outage(&p, 0)->ongoing);
    run(2000, keep);
    const ping_outage_t *o = ping_check_outage(&p, 0);
    CHECK(o && !o->ongoing && o->length_ms >= 1300 && o->length_ms <= 1500 && p.longest_outage_ms == o->length_ms);
    CHECK(o->start_ms > 65900 && o->start_ms < 66200 && !ping_check_outage(&p, 1));
    CHECK(p.lost[0] + p.lost[1] == 14);
    EXPECT(VERDICT_WARN, "Some replies lost");
    run(11 * 60000, keep);
    EXPECT(VERDICT_GOOD, "Clean now, losses earlier");
    CHECK(p.outage_count == 1);

    /* The link goes away and comes back: nothing is lost meanwhile. */
    const uint64_t lost = p.lost[0] + p.lost[1];
    ping_check_offline(&p, now);
    ping_check_offline(&p, now);
    CHECK(p.state == PING_PAUSED && p.link_drops == 1);
    EXPECT(VERDICT_WARN, "Waiting for the link");
    CHECK(run(30000, keep) == 0);
    ping_check_resume(&p, now);
    const uint32_t n = run(10000, keep);
    CHECK(n >= 99 && n <= 101 && p.lost[0] + p.lost[1] == lost);

    run(11 * 60000, lose);
    EXPECT(VERDICT_BAD, "Stopped answering");
    CHECK(p.outage_count == 2 && ping_check_outage(&p, 0)->ongoing);
    ping_check_end(&p, PING_STOPPED, now);
    CHECK(!ping_check_outage(&p, 0)->ongoing);
    ping_check_start(&p, PING_QUICK, now); /* a new run keeps the log */
    CHECK(p.outage_count == 0 && ping_check_outage(&p, 1) && !p.lost[0]);
}

static void test_long_run(void)
{
    begin(PING_CONTINUOUS);
    run(4 * 3600 * 1000, keep); /* the 16-bit number on the wire wraps twice */
    CHECK(p.next_seq > 2 * 65536 && !p.lost[0] && !p.lost[1] && !p.outage_count);
    CHECK(p.answered[0] + p.answered[1] + 1 >= p.sent);
    CHECK(ping_check_recent(&p, now).answered[0] <= 3000 && ping_check_recent(&p, now).answered[0] >= 2900);
}

/* One ping, answered after rtt_us. */
static void answer(uint32_t rtt_us)
{
    uint32_t seq;
    now += PING_CONTINUOUS_US;
    CHECK(ping_check_next(&p, now, &seq));
    ping_check_reply(&p, (uint16_t)seq, now + rtt_us);
}

static void test_reply_times(void)
{
    begin(PING_CONTINUOUS);
    CHECK(!ping_check_bucket(&p, now, 0) && !ping_check_bucket(&p, now, 5000));
    answer(40000); /* too early to know what is usual */
    for (int i = 0; i < 200; i++) {
        answer(3000);
    }
    CHECK(p.usual_us > 2900 && p.usual_us < 3500);
    answer(7900);  /* over twice the usual, but not much longer */
    CHECK(ping_check_recent(&p, now).slow == 0);
    answer(17000);
    answer(500000);
    ping_bucket_t w = ping_check_recent(&p, now);
    CHECK(w.slow == 2 && w.slowest_us == 500000 && w.fastest_us == 3000 && w.replies == 204);
    CHECK(w.rtt_total_us == p.rtt_total_us && p.usual_us < 3700);

    /* On a very fast network, triple the usual is still nothing. */
    begin(PING_CONTINUOUS);
    for (int i = 0; i < 100; i++) {
        answer(200);
    }
    answer(4000);
    CHECK(ping_check_recent(&p, now).slow == 0);
    /* A lasting change becomes the new usual. */
    for (int i = 0; i < 1000; i++) {
        answer(20000);
    }
    const uint32_t slow = ping_check_recent(&p, now).slow;
    answer(20000);
    CHECK(slow > 0 && ping_check_recent(&p, now).slow == slow);

    /* Steps on the graph. */
    begin(PING_CONTINUOUS);
    run(9000, keep);
    const ping_bucket_t *b = ping_check_bucket(&p, now, 0);
    CHECK(b && b->replies > 30 && b->slowest_us == 2000 && ping_check_bucket(&p, now, 1));
    now += 30 * 1000000ull;
    CHECK(!ping_check_bucket(&p, now, 0) && ping_check_bucket(&p, now, 3));
    now += 600 * 1000000ull;
    CHECK(ping_check_recent(&p, now).replies == 0 && !ping_check_bucket(&p, now, 3));
}

static uint16_t sum16(const uint8_t *b, size_t len)
{
    uint32_t s = 0;
    for (size_t i = 0; i < len; i++) {
        s += i % 2 ? b[i] : b[i] << 8;
    }
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return s;
}

static void test_frame(void)
{
    const ping_route_t r = { { 2, 0, 0, 0, 0, 1 }, { 2, 0, 0, 0, 0, 2 }, { 10, 0, 0, 5 }, { 10, 0, 0, 1 } };
    static const size_t sizes[] = { FRAME_SMALL, FRAME_LARGE };
    for (int i = 0; i < 2; i++) {
        const size_t len = sizes[i] - 4;
        uint8_t *f = malloc(len); /* exact size, so the sanitizer catches overruns */
        CHECK(ping_frame_build(f, sizes[i], &r, 0xbeef, 0x1234) == len);
        CHECK(!memcmp(f, r.dst_mac, 6) && !memcmp(f + 6, r.src_mac, 6) && f[12] == 8 && !f[13]);
        CHECK((size_t)(f[16] << 8 | f[17]) == len - 14 && f[23] == 1);
        CHECK(sum16(f + 14, 20) == 0xffff && sum16(f + 34, len - 34) == 0xffff);
        uint16_t seq = 0;
        CHECK(!ping_reply_parse(f, len, &r, 0xbeef, &seq)); /* a request, not a reply */

        memcpy(f + 26, r.dst_ip, 4);
        memcpy(f + 30, r.src_ip, 4);
        f[34] = 0;
        CHECK(ping_reply_parse(f, len, &r, 0xbeef, &seq) && seq == 0x1234);
        CHECK(!ping_reply_parse(f, len, &r, 0xbeee, &seq) && !ping_reply_parse(f, 41, &r, 0xbeef, &seq));
        f[29] ^= 1; /* from someone else */
        CHECK(!ping_reply_parse(f, len, &r, 0xbeef, &seq));
        free(f);
    }
    srand(1);
    for (int i = 0; i < 200000; i++) {
        const size_t len = (size_t)rand() % 80;
        uint8_t *f = malloc(len ? len : 1);
        for (size_t k = 0; k < len; k++) {
            f[k] = (uint8_t)rand();
        }
        if (len > 23) {
            f[12] = 8; f[13] = 0; f[14] = 0x40 | (f[14] & 0xf); f[23] = 1; f[20] = f[21] = 0;
        }
        if (len > 33) {
            memcpy(f + 26, r.dst_ip, 4);
            memcpy(f + 30, r.src_ip, 4);
        }
        uint16_t seq;
        ping_reply_parse(f, len, &r, 0, &seq);
        free(f);
    }
}

int main(void)
{
    test_quick();
    test_ending();
    test_replies();
    test_continuous();
    test_long_run();
    test_reply_times();
    test_frame();
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
