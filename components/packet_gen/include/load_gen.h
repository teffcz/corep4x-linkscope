#pragma once
/*
 * Network load: what to send, how fast, and what was achieved.
 * Times are microseconds since start. Not thread safe: the caller holds a lock.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ping_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOAD_MAX_SECONDS       1800
#define LOAD_UNTIL_STOPPED     0   /* instead of a number of seconds */
#define LOAD_BURST             30  /* most frames to catch up on at once: the driver's queue */
#define LOAD_REPLY_US          1000000
/* Preamble and gap between frames, so that 100% really is a full link. */
#define LOAD_FRAME_OVERHEAD    20

typedef enum { LOAD_TO_GATEWAY, LOAD_TO_DEVICE, LOAD_TO_MULTICAST, LOAD_TO_BROADCAST } load_to_t;
typedef enum { LOAD_TEST_FRAME, LOAD_UDP, LOAD_PING } load_packet_t;
typedef enum {
    LOAD_IDLE,
    LOAD_RESOLVING, /* asking for the target's hardware address */
    LOAD_RUNNING,
    LOAD_DONE,
    LOAD_STOPPED,
    LOAD_LINK_LOST,
    LOAD_NO_TARGET,
} load_state_t;

typedef struct {
    load_to_t to;
    uint8_t ip[4];  /* for LOAD_TO_DEVICE */
    load_packet_t packet;
    uint16_t size;  /* on the wire, with checksum: 64 to 1518 */
    uint8_t percent; /* of link speed */
    uint16_t seconds; /* or LOAD_UNTIL_STOPPED */
} load_config_t;

typedef struct {
    load_config_t config;
    load_state_t state;
    uint32_t link_kbps;
    uint64_t start_us, end_us;
    uint64_t sent, answered;
    /* Pacing: frames due are counted from here. */
    uint64_t pace_us, pace_sent;
    /* Rate over the last half second. */
    uint64_t rate_us, rate_sent;
    uint32_t now_kbps;
} load_run_t;

static inline bool load_to_group(load_to_t to)
{
    return to == LOAD_TO_MULTICAST || to == LOAD_TO_BROADCAST;
}

/* The gateway, test frames, 1518 bytes, 10%, 10 seconds. */
load_config_t load_defaults(void);
/* Changes the target, and whatever the new target doesn't allow or that would be harsh on it. */
void load_set_target(load_config_t *c, load_to_t to);
/* NULL if the run is allowed, or else what is wrong. */
const char *load_config_error(const load_config_t *c);
/* A single device's address, like "192.168.1.20". */
bool load_parse_ip(const char *text, uint8_t ip[4]);

/* Fills in the destination for multicast and broadcast. */
void load_group_route(load_to_t to, ping_route_t *r);
/* Writes a frame without its Ethernet checksum and returns its length. */
size_t load_frame_build(uint8_t *buf, const load_config_t *c, const ping_route_t *r, uint16_t id, uint32_t seq);

void load_start(load_run_t *l, const load_config_t *c, uint64_t now_us);
/* The target was found: begin sending. */
void load_begin(load_run_t *l, uint32_t link_kbps, uint64_t now_us);
void load_end(load_run_t *l, load_state_t state, uint64_t now_us);
/* How many frames to send now. Ends the run when its time is up. */
unsigned load_due(load_run_t *l, uint64_t now_us);
void load_sent(load_run_t *l, unsigned frames);
void load_answered(load_run_t *l, uint64_t now_us);

static inline bool load_active(const load_run_t *l)
{
    return l->state == LOAD_RESOLVING || l->state == LOAD_RUNNING;
}

uint32_t load_asked_kbps(const load_run_t *l);
/* The current rate, or the average once the run is over. */
uint32_t load_achieved_kbps(const load_run_t *l);

#ifdef __cplusplus
}
#endif
