#pragma once
/*
 * Decides when to ping, tracks the replies and turns losses into a verdict on the send side.
 * Times are microseconds since start. Not thread safe: the caller holds a lock.
 */
#include <stdbool.h>
#include <stdint.h>
#include "link_monitor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PING_QUICK_COUNT     1000
#define PING_QUICK_US        10000   /* 100 per second */
#define PING_CONTINUOUS_US   100000  /* 10 per second */
#define PING_TIMEOUT_US      1000000
#define PING_OUTAGE_LOSSES   3       /* this many in a row */
#define PING_PENDING         128     /* more than are sent within the timeout */
#define PING_OUTAGES         16
#define PING_BUCKETS         60      /* steps of history */
#define PING_BUCKET_US(mode) ((mode) == PING_QUICK ? 250000 : 10000000) /* 15 seconds or 10 minutes in all */

/* Starting guesses, like the limits in link_monitor.h: calibrate with a cable known to be bad. */
#define PING_SUSPECT_LOST    5       /* large frames lost, at least */
#define PING_SUSPECT_RATIO   3       /* times the small frames' loss rate */

/* A reply is slow if it takes this many times the usual, and at least this much longer. */
#define PING_SLOW_RATIO      3
#define PING_SLOW_EXTRA_US   5000
#define PING_SLOW_WARMUP     20      /* replies needed to know what is usual */

typedef enum { PING_QUICK, PING_CONTINUOUS } ping_mode_t;
typedef enum {
    PING_IDLE,
    PING_RUNNING,
    PING_PAUSED,    /* continuous only: no link or address */
    PING_DONE,
    PING_STOPPED,
    PING_LINK_LOST, /* quick only */
    PING_NO_TARGET, /* the gateway didn't answer ARP */
} ping_state_t;

enum { PING_SMALL, PING_LARGE, PING_SIZES };

typedef struct {
    uint32_t start_ms, length_ms;
    bool ongoing;
} ping_outage_t;

typedef struct {
    uint32_t index;
    uint32_t answered[PING_SIZES], lost[PING_SIZES], rx_errors;
    uint32_t replies, slow, fastest_us, slowest_us; /* valid if replies > 0 */
    uint64_t rtt_total_us;
} ping_bucket_t;

typedef struct {
    ping_mode_t mode;
    ping_state_t state;
    uint64_t start_us, end_us, next_us;

    uint32_t next_seq, oldest_seq; /* the pings between them await an answer */
    struct {
        uint64_t sent_us;
        bool answered;
    } pending[PING_PENDING];

    uint64_t sent, answered[PING_SIZES], lost[PING_SIZES], rx_errors;
    uint64_t rtt_total_us;
    uint32_t replies, usual_us;
    uint64_t last_loss_us; /* 0 = none */
    ping_bucket_t buckets[PING_BUCKETS];

    uint32_t losses_in_row;
    uint64_t row_start_us;
    uint32_t outage_count, longest_outage_ms, link_drops;
    /* From here on, kept from one run to the next for the event log. */
    ping_outage_t outages[PING_OUTAGES];
    uint8_t outage_head, outage_total;
} ping_check_t;

void ping_check_start(ping_check_t *p, ping_mode_t mode, uint64_t now_us);
/* Ends the run in one of the finished states. Unanswered pings are not counted. */
void ping_check_end(ping_check_t *p, ping_state_t state, uint64_t now_us);
/* The link or our address went away: ends a quick run, pauses a continuous one. */
void ping_check_offline(ping_check_t *p, uint64_t now_us);
void ping_check_resume(ping_check_t *p, uint64_t now_us);

/* True if a ping is due now. The caller sends it at once. Even numbers are small, odd are large. */
bool ping_check_next(ping_check_t *p, uint64_t now_us, uint32_t *seq);
/* Takes back the newest ping, because it couldn't be sent. */
void ping_check_unsent(ping_check_t *p);
void ping_check_reply(ping_check_t *p, uint16_t seq, uint64_t now_us);
void ping_check_rx_errors(ping_check_t *p, uint32_t count, uint64_t now_us);
/* Counts late pings as lost and finishes a quick run. Call often. */
void ping_check_tick(ping_check_t *p, uint64_t now_us);

static inline bool ping_check_active(const ping_check_t *p)
{
    return p->state == PING_RUNNING || p->state == PING_PAUSED;
}

/* What happened in the last 15 seconds (quick, so the whole run) or 10 minutes (continuous). */
ping_bucket_t ping_check_recent(const ping_check_t *p, uint64_t now_us);
/* One step of it; age 0 = now. Returns NULL if nothing happened then. */
const ping_bucket_t *ping_check_bucket(const ping_check_t *p, uint64_t now_us, unsigned age);
/* age 0 = newest. Returns NULL past the end. */
const ping_outage_t *ping_check_outage(const ping_check_t *p, unsigned age);
verdict_t ping_check_verdict(const ping_check_t *p, uint64_t now_us);

#ifdef __cplusplus
}
#endif
