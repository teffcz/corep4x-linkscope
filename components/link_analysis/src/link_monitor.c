#include "link_monitor.h"
#include <stddef.h>
#include <string.h>

/* The PHY counts a burst of errors while its receiver locks on; ignore that period. */
#define SETTLE_MS        500
#define MIN_MEASURED_MS  3000
#define EXPECTED_DROP_MS 1000

void link_monitor_init(link_monitor_t *m, uint32_t now_ms)
{
    memset(m, 0, sizeof(*m));
    m->state_since_ms = now_ms;
}

void link_monitor_reset_counters(link_monitor_t *m)
{
    m->tick_head = m->tick_count = 0;
    m->sym_total = m->crc_total = m->pkt_total = 0;
    m->drops = 0;
    m->sym_peak = 0;
}

static bool reached(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

void link_monitor_expect_drop(link_monitor_t *m, uint32_t now)
{
    m->expecting_drop = true;
    m->expected_drop_until_ms = now + EXPECTED_DROP_MS;
}

static void log_event(link_monitor_t *m, link_event_type_t type, const phy_sample_t *s, uint32_t now)
{
    bool expected = false;
    if (type != LINK_EV_UP && m->expecting_drop) {
        expected = !reached(now, m->expected_drop_until_ms);
        m->expecting_drop = false;
    }
    m->events[m->event_head] = (link_event_t) {
        .time_ms = now, .type = type, .speed_100 = s->speed_100, .full_duplex = s->full_duplex,
        .expected = expected,
    };
    m->event_head = (m->event_head + 1) % LINK_EVENTS;
    if (m->event_count < LINK_EVENTS) {
        m->event_count++;
    }
    if (type != LINK_EV_UP && !expected) {
        m->drops++;
    }
}

void link_monitor_feed(link_monitor_t *m, const phy_sample_t *s, uint32_t now)
{
    m->phy_ok = s != NULL;
    if (!s) {
        return;
    }
    const bool was_up = m->have_sample && m->last.link;

    if (s->page_received) {
        m->page_seen = true;
        m->page_ms = now;
        m->page_mdix = s->mdix;
        if (s->partner & LPA_ACK) {
            m->ack_seen = true;
            m->ack_ms = now;
        }
    }

    if (s->link != was_up) {
        /* A down event reports the mode that was lost, not the undefined mode after it. */
        log_event(m, s->link ? LINK_EV_UP : LINK_EV_DOWN, s->link ? s : &m->last, now);
        m->state_since_ms = now;
        m->settle_until_ms = now + SETTLE_MS;
    } else if (s->link && s->link_dropped) {
        log_event(m, LINK_EV_GLITCH, s, now);
        m->settle_until_ms = now + SETTLE_MS;
    }

    link_tick_t t = { 0 };
    if (s->link && reached(now, m->settle_until_ms)) {
        t.measured = true;
        t.sym = s->sym_errors;
        t.crc = s->crc_errors;
        t.pkt = (uint16_t)(s->packets - m->last.packets);
        m->sym_total += t.sym;
        m->crc_total += t.crc;
        m->pkt_total += t.pkt;
        if (t.sym > m->sym_peak) {
            m->sym_peak = t.sym;
        }
    }
    m->ticks[m->tick_head] = t;
    m->tick_head = (m->tick_head + 1) % LINK_TICKS;
    if (m->tick_count < LINK_TICKS) {
        m->tick_count++;
    }
    m->last = *s;
    m->have_sample = true;
}

const link_tick_t *link_monitor_tick(const link_monitor_t *m, unsigned age)
{
    if (age >= m->tick_count) {
        return NULL;
    }
    return &m->ticks[(m->tick_head + LINK_TICKS - 1 - age) % LINK_TICKS];
}

const link_event_t *link_monitor_event(const link_monitor_t *m, unsigned age)
{
    if (age >= m->event_count) {
        return NULL;
    }
    return &m->events[(m->event_head + LINK_EVENTS - 1 - age) % LINK_EVENTS];
}

link_window_t link_monitor_window(const link_monitor_t *m, uint32_t window_ms)
{
    link_window_t w = { 0 };
    const link_tick_t *t;
    for (unsigned i = 0; i < window_ms / LINK_SAMPLE_MS && (t = link_monitor_tick(m, i)); i++) {
        if (t->measured) {
            w.measured_ms += LINK_SAMPLE_MS;
            w.sym += t->sym;
            w.crc += t->crc;
            w.pkt += t->pkt;
        }
    }
    return w;
}

static unsigned recent_drops(const link_monitor_t *m, uint32_t now)
{
    unsigned n = 0;
    const link_event_t *e;
    for (unsigned i = 0; (e = link_monitor_event(m, i)) && now - e->time_ms <= FLAP_WINDOW_MS; i++) {
        n += e->type != LINK_EV_UP && !e->expected;
    }
    return n;
}

static verdict_t verdict(verdict_level_t level, const char *title, const char *cause, const char *action)
{
    return (verdict_t) { .level = level, .title = title, .cause = cause, .action = action };
}

static verdict_t verdict_down(const link_monitor_t *m, uint32_t now, unsigned drops)
{
    if (drops >= FLAP_COUNT) {
        return verdict(VERDICT_BAD, "Link is flapping", "It keeps connecting and dropping.",
                       "Try another cable, then another port.");
    }
    if (m->ack_seen && now - m->ack_ms < PARTNER_FRESH_MS) {
        if (now - m->state_since_ms < PARTNER_FRESH_MS) {
            return verdict(VERDICT_INFO, "Negotiating", "Both ends hear each other.", "Wait a moment.");
        }
        return verdict(VERDICT_WARN, "Heard, but no link", "Both ends negotiate, but the link fails.",
                       "If 10M works in Test, suspect the cable.");
    }
    if (m->page_seen && now - m->page_ms < PARTNER_FRESH_MS) {
        /* In MDI the PHY transmits on pins 1-2; in MDIX on 3-6. */
        return verdict(VERDICT_BAD, "Partner can't hear us", "We receive, but get no acknowledgement.",
                       m->page_mdix ? "Check the pair on pins 3-6." : "Check the pair on pins 1-2.");
    }
    return verdict(VERDICT_INFO, "No signal", "Nothing is arriving on either pair.",
                   "Check the cable is in and the port is on.");
}

verdict_t link_monitor_verdict(const link_monitor_t *m, uint32_t now)
{
    if (!m->phy_ok) {
        return verdict(VERDICT_BAD, "PHY not responding", "The Ethernet chip can't be read.",
                       "Restart, or see the serial console.");
    }
    const unsigned drops = recent_drops(m, now);
    const phy_sample_t *s = &m->last;
    if (!s->link) {
        return verdict_down(m, now, drops);
    }
    if (drops >= FLAP_COUNT) {
        return verdict(VERDICT_BAD, "Link is flapping", "It keeps connecting and dropping.",
                       "Try another cable, then another port.");
    }

    const link_window_t w = link_monitor_window(m, LINK_WINDOW_MS);
    /* A half-duplex end sees CRC errors when the other end is full duplex, so test this first. */
    if (!s->full_duplex && !s->partner_autoneg) {
        return verdict(VERDICT_WARN, "Duplex mismatch risk", "The other end isn't negotiating.",
                       "Set the other end to auto-negotiate.");
    }
    if (w.crc && (uint64_t)w.crc * 1000 >= (uint64_t)w.pkt * CRC_BAD_PER_MILLE) {
        return verdict(VERDICT_BAD, "Corrupted frames", "Received frames fail their checksum.",
                       "Reseat or replace the cable.");
    }
    if (s->speed_100 && w.measured_ms && (uint64_t)w.sym * 1000 >= (uint64_t)SYM_BAD_PER_S * w.measured_ms) {
        return verdict(VERDICT_BAD, "Bad signal", "Many symbol errors on the receive pair.",
                       "Reseat or replace the cable.");
    }
    if (w.sym || w.crc) {
        return verdict(VERDICT_WARN, "Marginal signal", "Some errors in the last 10 seconds.",
                       "Wiggle each plug in the Cable tab.");
    }
    if (drops) {
        return verdict(VERDICT_WARN, "Link dropped", "It was lost in the last 30 seconds.",
                       "Wiggle each plug in the Cable tab.");
    }
    if (w.measured_ms < MIN_MEASURED_MS) {
        return verdict(VERDICT_INFO, "Measuring", "The link is up. Counting errors.", "Wait a few seconds.");
    }
    if (!s->speed_100) {
        return verdict(VERDICT_INFO, "Linked at 10M", "Cable quality can't be judged at 10M.",
                       (s->advertised & ADV_ANY_100) ? "The other end offers 10M only." : "Set speed to Auto in Test.");
    }
    return verdict(VERDICT_GOOD, "Clean link", "No receive errors in the last 10 seconds.",
                   "Pins 4-5 and 7-8 are not tested.");
}
