#include "custom_gen.h"
#include <stdlib.h>
#include <string.h>
#include "net_bytes.h"
#include "vlan_tag.h"

#define HEADER_AND_CHECKSUM 18

custom_config_t custom_defaults(void)
{
    return (custom_config_t) { .to_gateway = true, .type = 0x88b5, .size = FRAME_SMALL, .rate = 1, .count = 1 };
}

const char *custom_config_error(const custom_config_t *c)
{
    static const uint8_t none[6] = { 0 };
    if (!c->to_gateway && !memcmp(c->mac, none, 6)) {
        return "The MAC address can't be all zeros";
    }
    if (c->vlan > 4094) {
        return "VLAN must be 1 to 4094";
    }
    if (c->type < 0x600) {
        return "Type must be 0600 to FFFF";
    }
    if (c->size < FRAME_SMALL || c->size > FRAME_LARGE) {
        return "Size must be 64 to 1518 bytes";
    }
    if (c->rate < 1 || c->rate > CUSTOM_MAX_RATE) {
        return "Rate must be 1 to 1000 per second";
    }
    if (c->count < 1 || c->count > CUSTOM_MAX_COUNT) {
        return "Count must be 1 to 600000";
    }
    if (c->data_len > CUSTOM_DATA_MAX || c->data_len > c->size - HEADER_AND_CHECKSUM) {
        return "The data doesn't fit in this size";
    }
    if (custom_to_group(c) && c->rate > CUSTOM_MAX_GROUP_RATE) {
        return "To many devices: 100 per second at most";
    }
    if (c->count > c->rate * (uint32_t)CUSTOM_MAX_SECONDS) {
        return "Over 10 minutes: raise rate or cut count";
    }
    return NULL;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* One byte from two hex digits, or -1. */
static int hex_byte(const char *s)
{
    const int high = hex_digit(s[0]);
    const int low = high < 0 ? -1 : hex_digit(s[1]);
    return low < 0 ? -1 : high << 4 | low;
}

bool custom_parse_mac(const char *s, uint8_t mac[6])
{
    uint8_t out[6];
    const char gap = strlen(s) == 17 ? s[2] : 0;
    if (gap && gap != ':' && gap != '-') {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        const int v = hex_byte(s);
        if (v < 0) {
            return false;
        }
        out[i] = (uint8_t)v;
        s += 2;
        if (gap && i < 5 && *s++ != gap) {
            return false;
        }
    }
    if (*s) {
        return false;
    }
    memcpy(mac, out, 6);
    return true;
}

static bool parse_number(const char *s, int base, unsigned long max, unsigned long *out)
{
    char *end;
    if (hex_digit(*s) < 0) { /* strtoul would take spaces and signs */
        return false;
    }
    *out = strtoul(s, &end, base);
    return !*end && *out <= max;
}

const char *custom_parse(int argc, char **argv, custom_config_t *c)
{
    *c = custom_defaults();
    if (argc < 2 || argc % 2 || strcmp(argv[0], "to")) {
        return "Start with: to <mac>";
    }
    for (int i = 0; i < argc; i += 2) {
        const char *name = argv[i], *value = argv[i + 1];
        unsigned long n = 0;
        if (!strcmp(name, "to")) {
            c->to_gateway = !strcmp(value, "gateway");
            if (!strcmp(value, "broadcast")) {
                memset(c->mac, 0xff, 6);
            } else if (!c->to_gateway && !custom_parse_mac(value, c->mac)) {
                return "The MAC address must look like 02:00:00:00:00:01";
            }
        } else if (!strcmp(name, "vlan")) {
            if (!parse_number(value, 10, 4094, &n) || !n) {
                return "VLAN must be 1 to 4094";
            }
            c->vlan = (uint16_t)n;
        } else if (!strcmp(name, "type")) {
            if (!parse_number(value, 16, 0xffff, &n)) {
                return "Type must be 0600 to FFFF";
            }
            c->type = (uint16_t)n;
        } else if (!strcmp(name, "size")) {
            if (!parse_number(value, 10, FRAME_LARGE, &n)) {
                return "Size must be 64 to 1518 bytes";
            }
            c->size = (uint16_t)n;
        } else if (!strcmp(name, "rate")) {
            if (!parse_number(value, 10, CUSTOM_MAX_RATE, &n)) {
                return "Rate must be 1 to 1000 per second";
            }
            c->rate = (uint16_t)n;
        } else if (!strcmp(name, "count")) {
            if (!parse_number(value, 10, CUSTOM_MAX_COUNT, &n)) {
                return "Count must be 1 to 600000";
            }
            c->count = (uint32_t)n;
        } else if (!strcmp(name, "data")) {
            const size_t len = strlen(value);
            if (!len || len % 2 || len / 2 > CUSTOM_DATA_MAX) {
                return "Data must be 1 to 64 bytes, two hex digits each";
            }
            for (size_t k = 0; k < len / 2; k++) {
                const int v = hex_byte(value + 2 * k);
                if (v < 0) {
                    return "Data must be 1 to 64 bytes, two hex digits each";
                }
                c->data[k] = (uint8_t)v;
            }
            c->data_len = (uint8_t)(len / 2);
        } else {
            return "Unknown setting";
        }
    }
    return custom_config_error(c);
}

size_t custom_frame_build(uint8_t *f, const custom_config_t *c, const uint8_t dst[6], const uint8_t src[6])
{
    memcpy(f, dst, 6);
    memcpy(f + 6, src, 6);
    uint8_t *p = f + 12;
    if (c->vlan) {
        vlan_tag_write(p, c->vlan);
        p += VLAN_TAG_LEN;
    }
    net_put16(p, c->type);
    p += 2;
    const size_t len = c->size - (size_t)HEADER_AND_CHECKSUM;
    if (c->data_len) {
        memcpy(p, c->data, c->data_len);
        memset(p + c->data_len, 0, len - c->data_len);
    } else if (c->fill == FILL_PATTERN) {
        for (size_t i = 0; i < len; i++) {
            p[i] = (uint8_t)i;
        }
    } else {
        memset(p, c->fill == FILL_ONES ? 0xff : 0, len);
    }
    return (size_t)(p - f) + len;
}

void custom_start(custom_run_t *r, const custom_config_t *c, uint64_t now)
{
    r->config = *c;
    r->state = LOAD_RESOLVING;
    r->start_us = now;
    r->end_us = 0;
    r->sent = 0;
}

void custom_begin(custom_run_t *r, uint64_t now)
{
    if (r->state == LOAD_RESOLVING) {
        r->state = LOAD_RUNNING;
        r->start_us = now;
    }
}

void custom_end(custom_run_t *r, load_state_t state, uint64_t now)
{
    if (custom_active(r)) {
        r->state = state;
        r->end_us = now;
    }
}

unsigned custom_due(custom_run_t *r, uint64_t now)
{
    if (r->state != LOAD_RUNNING) {
        return 0;
    }
    /* Only reached if the link is too slow for the rate. */
    if (now - r->start_us > (CUSTOM_MAX_SECONDS + 1) * UINT64_C(1000000)) {
        custom_end(r, LOAD_STOPPED, now);
        return 0;
    }
    uint64_t target = (now - r->start_us) * r->config.rate / 1000000 + 1; /* the first is due at once */
    if (target > r->config.count) {
        target = r->config.count;
    }
    const uint64_t due = target - r->sent;
    return due > LOAD_BURST ? LOAD_BURST : (unsigned)due;
}

void custom_sent(custom_run_t *r, unsigned frames, uint64_t now)
{
    r->sent += frames;
    if (r->sent >= r->config.count) {
        custom_end(r, LOAD_DONE, now);
    }
}
