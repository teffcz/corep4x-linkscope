#pragma once
/*
 * Turns raw PHY samples into error rates, an event log and a plain-language verdict.
 * No ESP-IDF dependencies. Not thread safe: the caller holds a lock.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_SAMPLE_MS   100
#define LINK_TICKS       300 /* 30 s of history */
#define LINK_EVENTS      32
#define LINK_WINDOW_MS   10000

/* IEEE 802.3 advertisement bits, registers 4 and 5 */
#define ADV_10_HD   0x0020
#define ADV_10_FD   0x0040
#define ADV_100_HD  0x0080
#define ADV_100_FD  0x0100
#define ADV_ANY_100 (ADV_100_HD | ADV_100_FD)
#define ADV_ANY_10  (ADV_10_HD | ADV_10_FD)
#define LPA_ACK     0x4000

/*
 * Verdict thresholds. These are starting points, not values from a standard:
 * calibrate them against cables you know to be good and bad.
 */
#define SYM_BAD_PER_S       10  /* symbol errors per second, averaged over the window */
#define CRC_BAD_PER_MILLE   1   /* bad frames per 1000 received */
#define FLAP_WINDOW_MS      30000
#define FLAP_COUNT          3
#define PARTNER_FRESH_MS    3000

typedef struct {
    bool link;
    bool link_dropped;   /* link was lost and regained between two samples */
    bool speed_100;
    bool full_duplex;
    bool mdix;
    bool polarity_reversed;
    bool remote_fault;
    bool partner_autoneg;
    bool page_received;  /* a negotiation page arrived since the last sample */
    uint16_t advertised;
    uint16_t partner;    /* link partner ability register */
    uint16_t sym_errors; /* since the last sample, stops at 65535 */
    uint16_t crc_errors; /* since the last sample, stops at 65535 */
    uint16_t packets;    /* free-running, wraps at 65536 */
} phy_sample_t;

typedef struct {
    uint16_t sym;
    uint16_t crc;
    uint16_t pkt;
    bool measured; /* false while the link is down or settling */
} link_tick_t;

typedef enum { LINK_EV_UP, LINK_EV_DOWN, LINK_EV_GLITCH } link_event_type_t;

typedef struct {
    uint32_t time_ms;
    link_event_type_t type;
    bool speed_100;
    bool full_duplex;
    bool expected; /* caused by our own mode change */
} link_event_t;

typedef struct {
    bool phy_ok;
    bool have_sample;
    phy_sample_t last;
    uint32_t state_since_ms; /* last up/down change */
    uint32_t settle_until_ms;
    uint32_t page_ms, ack_ms;
    bool page_seen, ack_seen, page_mdix;

    link_tick_t ticks[LINK_TICKS];
    uint16_t tick_head; /* next slot to write */
    uint16_t tick_count;

    link_event_t events[LINK_EVENTS];
    uint16_t event_head;
    uint16_t event_count;

    uint64_t sym_total, crc_total, pkt_total;
    uint32_t drops;
    uint32_t expected_drop_until_ms;
    bool expecting_drop;
    uint16_t sym_peak; /* worst single sample */
} link_monitor_t;

typedef struct {
    uint32_t measured_ms;
    uint32_t sym, crc, pkt;
} link_window_t;

typedef enum { VERDICT_INFO, VERDICT_GOOD, VERDICT_WARN, VERDICT_BAD } verdict_level_t;

typedef struct {
    verdict_level_t level;
    const char *title;
    const char *cause;  /* cause and action: 42 characters at most, to fit the screen */
    const char *action;
} verdict_t;

void link_monitor_init(link_monitor_t *m, uint32_t now_ms);
/* Clears totals, history and peak; keeps the event log and current link state. */
void link_monitor_reset_counters(link_monitor_t *m);
/* Call before changing speed or pairs, so the drop it causes isn't blamed on the cable. */
void link_monitor_expect_drop(link_monitor_t *m, uint32_t now_ms);
/* sample == NULL means the PHY could not be read. */
void link_monitor_feed(link_monitor_t *m, const phy_sample_t *sample, uint32_t now_ms);
link_window_t link_monitor_window(const link_monitor_t *m, uint32_t window_ms);
/* age 0 = newest. Returns NULL past the end. */
const link_event_t *link_monitor_event(const link_monitor_t *m, unsigned age);
const link_tick_t *link_monitor_tick(const link_monitor_t *m, unsigned age);
verdict_t link_monitor_verdict(const link_monitor_t *m, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
