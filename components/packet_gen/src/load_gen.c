#include "load_gen.h"
#include <stdlib.h>
#include <string.h>
#include "net_bytes.h"

#define TEST_ETHERTYPE 0x88b5 /* reserved by IEEE for local experiments */
#define DISCARD_PORT   9
#define SOURCE_PORT    49009

load_config_t load_defaults(void)
{
    return (load_config_t) {
        .to = LOAD_TO_GATEWAY, .packet = LOAD_TEST_FRAME, .size = FRAME_LARGE, .percent = 10,
        .seconds = 10,
    };
}

void load_set_target(load_config_t *c, load_to_t to)
{
    if (load_to_group(to) && !load_to_group(c->to)) {
        c->percent = 1;
        if (c->packet == LOAD_PING) {
            c->packet = LOAD_TEST_FRAME;
        }
    }
    c->to = to;
}

const char *load_config_error(const load_config_t *c)
{
    if (c->size < FRAME_SMALL || c->size > FRAME_LARGE) {
        return "Size must be 64 to 1518 bytes";
    }
    if (c->percent < 1 || c->percent > 100) {
        return "Rate must be 1 to 100 percent";
    }
    if (c->seconds > LOAD_MAX_SECONDS) {
        return "Time must be 1 to 1800 seconds, or 0 to run until stopped";
    }
    if (load_to_group(c->to) && c->packet == LOAD_PING) {
        return "Ping only goes to one device: every device could answer at once";
    }
    return NULL;
}

bool load_parse_ip(const char *text, uint8_t ip[4])
{
    uint8_t out[4];
    for (int i = 0; i < 4; i++) {
        unsigned v = 0;
        int digits = 0;
        while (*text >= '0' && *text <= '9' && digits < 3) {
            v = v * 10 + (unsigned)(*text++ - '0');
            digits++;
        }
        if (!digits || v > 255 || *text++ != (i < 3 ? '.' : 0)) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    if (out[0] == 0 || out[0] == 127 || out[0] >= 224) { /* not one device */
        return false;
    }
    memcpy(ip, out, 4);
    return true;
}

void load_group_route(load_to_t to, ping_route_t *r)
{
    if (to == LOAD_TO_BROADCAST) {
        memset(r->dst_mac, 0xff, 6);
        memset(r->dst_ip, 0xff, 4);
    } else {
        /* 239.255.0.1 and the hardware address that IP multicast derives from it */
        memcpy(r->dst_mac, (const uint8_t[]) { 0x01, 0x00, 0x5e, 0x7f, 0x00, 0x01 }, 6);
        memcpy(r->dst_ip, (const uint8_t[]) { 239, 255, 0, 1 }, 4);
    }
}

/* Run ID and frame number, so that a receiver could count, then a pattern. */
static void fill(uint8_t *p, size_t len, uint16_t id, uint32_t seq)
{
    net_put16(p, id);
    net_put16(p + 2, seq >> 16);
    net_put16(p + 4, seq & 0xffff);
    for (size_t i = 6; i < len; i++) {
        p[i] = (uint8_t)(i * 31);
    }
}

size_t load_frame_build(uint8_t *f, const load_config_t *c, const ping_route_t *r, uint16_t id, uint32_t seq)
{
    if (c->packet == LOAD_PING) {
        return ping_frame_build(f, c->size, r, id, (uint16_t)seq);
    }
    const size_t len = c->size - 4u;
    memcpy(f, r->dst_mac, 6);
    memcpy(f + 6, r->src_mac, 6);
    if (c->packet == LOAD_TEST_FRAME) {
        net_put16(f + 12, TEST_ETHERTYPE);
        fill(f + 14, len - 14, id, seq);
        return len;
    }
    /* Multicast stays on this network. */
    net_put_ipv4(f + 14, len - 14, 17, c->to == LOAD_TO_MULTICAST ? 1 : 64, r->src_ip, r->dst_ip);
    net_put16(f + 12, 0x0800);
    uint8_t *udp = f + 34;
    const size_t udp_len = len - 34;
    net_put16(udp, SOURCE_PORT);
    net_put16(udp + 2, DISCARD_PORT);
    net_put16(udp + 4, udp_len);
    net_put16(udp + 6, 0);
    fill(udp + 8, udp_len - 8, id, seq);
    uint32_t sum = net_sum(f + 26, 8, 17 + (uint32_t)udp_len); /* addresses, protocol and length */
    const uint16_t check = net_checksum(net_sum(udp, udp_len, sum));
    net_put16(udp + 6, check ? check : 0xffff);
    return len;
}

void load_start(load_run_t *l, const load_config_t *c, uint64_t now)
{
    *l = (load_run_t) { .config = *c, .state = LOAD_RESOLVING, .start_us = now };
}

void load_begin(load_run_t *l, uint32_t link_kbps, uint64_t now)
{
    if (l->state == LOAD_RESOLVING) {
        l->state = LOAD_RUNNING;
        l->link_kbps = link_kbps;
        l->start_us = l->pace_us = l->rate_us = now;
    }
}

void load_end(load_run_t *l, load_state_t state, uint64_t now)
{
    if (load_active(l)) {
        l->state = state;
        l->end_us = now;
    }
}

static uint32_t frame_bits(const load_run_t *l)
{
    return (l->config.size + LOAD_FRAME_OVERHEAD) * 8u;
}

uint32_t load_asked_kbps(const load_run_t *l)
{
    return l->link_kbps / 100 * l->config.percent;
}

unsigned load_due(load_run_t *l, uint64_t now)
{
    if (l->state != LOAD_RUNNING) {
        return 0;
    }
    if (l->config.seconds != LOAD_UNTIL_STOPPED && now - l->start_us >= l->config.seconds * UINT64_C(1000000)) {
        load_end(l, LOAD_DONE, now);
        return 0;
    }
    if (now - l->rate_us >= 500000) {
        l->now_kbps = (uint32_t)((l->sent - l->rate_sent) * frame_bits(l) * 1000 / (now - l->rate_us));
        l->rate_us = now;
        l->rate_sent = l->sent;
    }
    /* The first frame is due at once. */
    const uint64_t target = (now - l->pace_us) * load_asked_kbps(l) / 1000 / frame_bits(l) + 1;
    const uint64_t due = target - l->pace_sent;
    if (due > LOAD_BURST) {
        l->pace_us = now; /* can't keep up: forget the backlog instead of bursting later */
        l->pace_sent = 1 - (uint64_t)LOAD_BURST;
        return LOAD_BURST;
    }
    return (unsigned)due;
}

void load_sent(load_run_t *l, unsigned frames)
{
    l->sent += frames;
    l->pace_sent += frames;
}

void load_answered(load_run_t *l, uint64_t now)
{
    if (l->state == LOAD_RUNNING || (l->state == LOAD_DONE && now - l->end_us <= LOAD_REPLY_US)) {
        l->answered++;
    }
}

uint32_t load_achieved_kbps(const load_run_t *l)
{
    if (l->state == LOAD_RUNNING) {
        return l->now_kbps;
    }
    const uint64_t us = l->end_us - l->start_us;
    return l->link_kbps && us ? (uint32_t)(l->sent * frame_bits(l) * 1000 / us) : 0;
}
