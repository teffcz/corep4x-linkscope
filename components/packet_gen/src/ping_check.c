#include "ping_check.h"
#include <stddef.h>
#include <string.h>

static ping_bucket_t *bucket(ping_check_t *p, uint64_t now)
{
    const uint32_t index = (uint32_t)(now / PING_BUCKET_US(p->mode));
    ping_bucket_t *b = &p->buckets[index % PING_BUCKETS];
    if (b->index != index) {
        *b = (ping_bucket_t) { .index = index };
    }
    return b;
}

static ping_outage_t *newest_outage(ping_check_t *p)
{
    return &p->outages[(p->outage_head + PING_OUTAGES - 1) % PING_OUTAGES];
}

/* end is when the first answered ping was sent or, until there is one, the last lost ping. */
static void update_outage(ping_check_t *p, uint64_t end, bool ongoing)
{
    if (p->losses_in_row < PING_OUTAGE_LOSSES) {
        return;
    }
    ping_outage_t *o = newest_outage(p);
    o->length_ms = (uint32_t)((end - p->row_start_us) / 1000);
    o->ongoing = ongoing;
    if (o->length_ms > p->longest_outage_ms) {
        p->longest_outage_ms = o->length_ms;
    }
}

static void count_lost(ping_check_t *p, int size, uint64_t sent, uint64_t now)
{
    p->lost[size]++;
    bucket(p, now)->lost[size]++;
    p->last_loss_us = sent;
    if (p->losses_in_row++ == 0) {
        p->row_start_us = sent;
    }
    if (p->losses_in_row == PING_OUTAGE_LOSSES) {
        p->outages[p->outage_head] = (ping_outage_t) { .start_ms = (uint32_t)(p->row_start_us / 1000) };
        p->outage_head = (p->outage_head + 1) % PING_OUTAGES;
        if (p->outage_total < PING_OUTAGES) {
            p->outage_total++;
        }
        p->outage_count++;
    }
}

/* Settles pings strictly in order, so that losses in a row really are in a row. */
static void settle(ping_check_t *p, uint64_t now)
{
    while (p->oldest_seq != p->next_seq) {
        const int slot = p->oldest_seq % PING_PENDING, size = p->oldest_seq % PING_SIZES;
        const uint64_t sent = p->pending[slot].sent_us;
        if (p->pending[slot].answered) {
            p->answered[size]++;
            bucket(p, now)->answered[size]++;
            update_outage(p, sent, false);
            p->losses_in_row = 0;
        } else if (now - sent > PING_TIMEOUT_US) {
            count_lost(p, size, sent, now);
        } else {
            break;
        }
        p->oldest_seq++;
    }
    update_outage(p, p->last_loss_us, true);
}

static void drop_pending(ping_check_t *p, uint64_t now)
{
    settle(p, now);
    p->sent -= p->next_seq - p->oldest_seq;
    p->oldest_seq = p->next_seq;
    update_outage(p, p->last_loss_us, false);
    p->losses_in_row = 0;
}

void ping_check_start(ping_check_t *p, ping_mode_t mode, uint64_t now)
{
    /* Cleared in place: a copy is too big for the stacks this runs on. */
    memset(p, 0, offsetof(ping_check_t, outages));
    p->mode = mode;
    p->state = PING_RUNNING;
    p->start_us = p->next_us = now;
}

void ping_check_end(ping_check_t *p, ping_state_t state, uint64_t now)
{
    if (!ping_check_active(p)) {
        return;
    }
    drop_pending(p, now);
    p->state = state;
    p->end_us = now;
}

void ping_check_offline(ping_check_t *p, uint64_t now)
{
    if (p->state != PING_RUNNING) {
        return;
    }
    if (p->mode == PING_QUICK) {
        ping_check_end(p, PING_LINK_LOST, now);
        return;
    }
    drop_pending(p, now);
    p->link_drops++;
    p->state = PING_PAUSED;
}

void ping_check_resume(ping_check_t *p, uint64_t now)
{
    if (p->state == PING_PAUSED) {
        p->state = PING_RUNNING;
        p->next_us = now;
    }
}

bool ping_check_next(ping_check_t *p, uint64_t now, uint32_t *seq)
{
    if (p->state != PING_RUNNING || now < p->next_us || p->next_seq - p->oldest_seq >= PING_PENDING
            || (p->mode == PING_QUICK && p->next_seq >= PING_QUICK_COUNT)) {
        return false;
    }
    const uint32_t interval = p->mode == PING_QUICK ? PING_QUICK_US : PING_CONTINUOUS_US;
    p->next_us += interval;
    if (p->next_us + 2 * interval < now) {
        p->next_us = now + interval; /* far behind: skip ahead instead of bursting */
    }
    *seq = p->next_seq++;
    p->pending[*seq % PING_PENDING].sent_us = now;
    p->pending[*seq % PING_PENDING].answered = false;
    p->sent++;
    return true;
}

void ping_check_unsent(ping_check_t *p)
{
    if (p->next_seq != p->oldest_seq) {
        p->next_seq--;
        p->sent--;
    }
}

static void add_replies(ping_bucket_t *to, const ping_bucket_t *b)
{
    if (!b->replies) {
        return;
    }
    if (!to->replies || b->fastest_us < to->fastest_us) {
        to->fastest_us = b->fastest_us;
    }
    if (b->slowest_us > to->slowest_us) {
        to->slowest_us = b->slowest_us;
    }
    to->replies += b->replies;
    to->slow += b->slow;
    to->rtt_total_us += b->rtt_total_us;
}

static void count_rtt(ping_check_t *p, uint32_t rtt, uint64_t now)
{
    const uint32_t limit = p->usual_us * PING_SLOW_RATIO;
    const bool slow = p->replies >= PING_SLOW_WARMUP && rtt > limit && rtt > p->usual_us + PING_SLOW_EXTRA_US;
    const ping_bucket_t one = {
        .replies = 1, .slow = slow, .fastest_us = rtt, .slowest_us = rtt, .rtt_total_us = rtt,
    };
    add_replies(bucket(p, now), &one);
    /* A moving average. Outliers count only up to the limit, so they can't become the new usual. */
    const int64_t capped = p->replies && rtt > limit ? limit : rtt;
    const int64_t weight = p->replies < 64 ? p->replies + 1 : 64;
    p->usual_us = (uint32_t)(p->usual_us + (capped - (int64_t)p->usual_us) / weight);
    p->rtt_total_us += rtt;
    p->replies++;
}

void ping_check_reply(ping_check_t *p, uint16_t seq, uint64_t now)
{
    const uint16_t back = (uint16_t)(p->next_seq - seq); /* 1 = the newest ping */
    if (p->state != PING_RUNNING || back == 0 || back > p->next_seq - p->oldest_seq) {
        return;
    }
    const int slot = (p->next_seq - back) % PING_PENDING;
    const uint64_t rtt = now - p->pending[slot].sent_us;
    if (p->pending[slot].answered || rtt > PING_TIMEOUT_US) {
        return;
    }
    p->pending[slot].answered = true;
    count_rtt(p, (uint32_t)rtt, now);
    settle(p, now);
}

void ping_check_rx_errors(ping_check_t *p, uint32_t count, uint64_t now)
{
    if (p->state == PING_RUNNING && count) {
        p->rx_errors += count;
        bucket(p, now)->rx_errors += count;
    }
}

void ping_check_tick(ping_check_t *p, uint64_t now)
{
    if (p->state != PING_RUNNING) {
        return;
    }
    settle(p, now);
    if (p->mode == PING_QUICK && p->next_seq == PING_QUICK_COUNT && p->oldest_seq == p->next_seq) {
        ping_check_end(p, PING_DONE, now);
    }
}

ping_bucket_t ping_check_recent(const ping_check_t *p, uint64_t now)
{
    const uint32_t index = (uint32_t)(now / PING_BUCKET_US(p->mode));
    ping_bucket_t sum = { .index = index };
    for (int i = 0; i < PING_BUCKETS; i++) {
        const ping_bucket_t *b = &p->buckets[i];
        if (index - b->index < PING_BUCKETS) {
            for (int s = 0; s < PING_SIZES; s++) {
                sum.answered[s] += b->answered[s];
                sum.lost[s] += b->lost[s];
            }
            sum.rx_errors += b->rx_errors;
            add_replies(&sum, b);
        }
    }
    return sum;
}

const ping_bucket_t *ping_check_bucket(const ping_check_t *p, uint64_t now, unsigned age)
{
    const uint32_t index = (uint32_t)(now / PING_BUCKET_US(p->mode));
    if (age >= PING_BUCKETS || age > index) {
        return NULL;
    }
    const ping_bucket_t *b = &p->buckets[(index - age) % PING_BUCKETS];
    return b->index == index - age && (b->replies || b->lost[PING_SMALL] || b->lost[PING_LARGE]) ? b : NULL;
}

const ping_outage_t *ping_check_outage(const ping_check_t *p, unsigned age)
{
    if (age >= p->outage_total) {
        return NULL;
    }
    return &p->outages[(p->outage_head + PING_OUTAGES - 1 - age) % PING_OUTAGES];
}

static verdict_t verdict(verdict_level_t level, const char *title, const char *cause, const char *action)
{
    return (verdict_t) { .level = level, .title = title, .cause = cause, .action = action };
}

verdict_t ping_check_verdict(const ping_check_t *p, uint64_t now)
{
    const bool quick = p->mode == PING_QUICK;
    switch (p->state) {
    case PING_IDLE:
        return verdict(VERDICT_INFO, "Ready", "Pings the gateway in two sizes, to find", "faults in the pair we send on.");
    case PING_PAUSED:
        return verdict(VERDICT_WARN, "Waiting for the link", "Paused: no link or IP address.",
                       "Continues by itself.");
    case PING_LINK_LOST:
        return verdict(VERDICT_BAD, "Link dropped", "The test stopped early.", "See the Log tab.");
    case PING_NO_TARGET:
        return verdict(VERDICT_WARN, "Gateway not found", "It didn't answer when we asked for its",
                       "hardware address (ARP).");
    case PING_RUNNING:
        if (quick) {
            return verdict(VERDICT_INFO, "Testing...", "Sending 1000 pings to the gateway.", "Takes about 10 seconds.");
        }
        break;
    default:
        break;
    }

    /* A finished run keeps the verdict it ended with. */
    const ping_bucket_t w = ping_check_recent(p, p->state == PING_RUNNING ? now : p->end_us);
    const uint64_t small = (uint64_t)w.answered[PING_SMALL] + w.lost[PING_SMALL];
    const uint64_t large = (uint64_t)w.answered[PING_LARGE] + w.lost[PING_LARGE];
    const uint32_t lost = w.lost[PING_SMALL] + w.lost[PING_LARGE];
    if (small + large < 20) {
        return p->state == PING_RUNNING
               ? verdict(VERDICT_INFO, "Measuring", "Waiting for enough replies.", "Wait a few seconds.")
               : verdict(VERDICT_INFO, "Stopped", "Too few pings to judge.", "Let it run longer.");
    }
    if (!w.answered[PING_SMALL] && !w.answered[PING_LARGE]) {
        return p->answered[PING_SMALL] + p->answered[PING_LARGE]
               ? verdict(VERDICT_BAD, "Stopped answering", "It answered earlier in this run.",
                         "Check the gateway and the cable.")
               : verdict(VERDICT_INFO, "No answer", "The gateway may ignore pings.", "This says nothing about the cable.");
    }
    if (!lost) {
        return p->last_loss_us
               ? verdict(VERDICT_GOOD, "Clean now, losses earlier", "Every ping in the last 10 minutes was",
                         "answered. See the Log tab for outages.")
               : verdict(VERDICT_GOOD, "Send side looks good", "Every ping was answered.",
                         "Pins 4-5 and 7-8 are not tested.");
    }
    if (w.rx_errors) {
        return verdict(VERDICT_WARN, "Can't tell", "Replies may be lost on the way in.",
                       "Fix receive errors first: see Link tab.");
    }
    if (w.lost[PING_LARGE] >= PING_SUSPECT_LOST
            && w.lost[PING_LARGE] * small >= PING_SUSPECT_RATIO * w.lost[PING_SMALL] * large) {
        return verdict(VERDICT_BAD, "Send side suspect", "Mostly large frames get lost.",
                       "Try another cable, then test again.");
    }
    return verdict(VERDICT_WARN, "Some replies lost", "No clear sign of a cable fault.",
                   quick ? "The gateway may be busy. Test again." : "Compare the times in the Log tab.");
}
