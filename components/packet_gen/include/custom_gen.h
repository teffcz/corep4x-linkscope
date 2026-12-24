#pragma once
/*
 * Custom packets: one frame, set field by field, sent a number of times.
 * Times are microseconds since start. Not thread safe: the caller holds a lock.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "load_gen.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CUSTOM_DATA_MAX       64  /* a pasted command must fit the console's 256-byte input buffer */
#define CUSTOM_MAX_RATE       1000
#define CUSTOM_MAX_GROUP_RATE 100 /* for broadcast and multicast */
#define CUSTOM_MAX_SECONDS    600
#define CUSTOM_MAX_COUNT      (CUSTOM_MAX_RATE * CUSTOM_MAX_SECONDS)

typedef enum { FILL_PATTERN, FILL_ZEROS, FILL_ONES } custom_fill_t; /* the pattern is 00 01 02 ... */

typedef struct {
    bool to_gateway; /* or else to mac */
    uint8_t mac[6];
    uint16_t vlan;   /* 0: the port's VLAN, if it has one */
    uint16_t type;
    uint16_t size;   /* on the wire, with checksum: 64 to 1518. A VLAN tag adds 4 bytes */
    uint16_t rate;   /* per second */
    uint32_t count;
    custom_fill_t fill;
    uint8_t data_len; /* if set, the payload is data, then zeros */
    uint8_t data[CUSTOM_DATA_MAX];
} custom_config_t;

typedef struct {
    custom_config_t config;
    load_state_t state;
    uint64_t start_us, end_us;
    uint32_t sent;
} custom_run_t;

/* One 64-byte test frame to the gateway. */
custom_config_t custom_defaults(void);
/* NULL if the run is allowed, or else what is wrong. */
const char *custom_config_error(const custom_config_t *c);
/* Twelve hex digits, with or without ':' or '-' between the bytes. */
bool custom_parse_mac(const char *text, uint8_t mac[6]);
/* The arguments of the send command, starting with "to". NULL if they are valid, or else what is wrong. */
const char *custom_parse(int argc, char **argv, custom_config_t *c);

static inline bool custom_to_group(const custom_config_t *c)
{
    return !c->to_gateway && (c->mac[0] & 1);
}

/* Writes the frame without its Ethernet checksum and returns its length: at most FRAME_LARGE. */
size_t custom_frame_build(uint8_t *buf, const custom_config_t *c, const uint8_t dst[6], const uint8_t src[6]);

void custom_start(custom_run_t *r, const custom_config_t *c, uint64_t now_us);
/* The target is known: begin sending. */
void custom_begin(custom_run_t *r, uint64_t now_us);
void custom_end(custom_run_t *r, load_state_t state, uint64_t now_us);
/* How many frames to send now. */
unsigned custom_due(custom_run_t *r, uint64_t now_us);
/* Ends the run after the last frame. */
void custom_sent(custom_run_t *r, unsigned frames, uint64_t now_us);

static inline bool custom_active(const custom_run_t *r)
{
    return r->state == LOAD_RESOLVING || r->state == LOAD_RUNNING;
}

#ifdef __cplusplus
}
#endif
