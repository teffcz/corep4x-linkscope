#include <stdint.h>
#include <string.h>
#include "router_core.h"

#define RESCAN_MS        10000u   /* while nothing is joined */
#define RETRY_MS         5000u    /* reconnect to a lost network */
#define REJOIN_GIVE_UP_MS 30000u  /* after this, try the saved networks in order */
#define JOIN_WAIT_MS     20000u   /* a join with no result yet counts as not found */
#define ALL_BITS         0xffu    /* every saved network: none joins by itself */

/* Copies a string, truncated to fit and always terminated. NULL is empty. */
static void copy_str(char *dst, size_t size, const char *src)
{
    size_t i = 0;
    if (src) {
        for (; i + 1 < size && src[i]; i++) {
            dst[i] = src[i];
        }
    }
    dst[i] = '\0';
}

/* True if the time at (now) is not before (at); safe across the 32-bit wrap. */
static bool due(uint32_t now, uint32_t at)
{
    return (int32_t)(now - at) >= 0;
}

static bool terminated(const char *p, size_t size)
{
    return memchr(p, '\0', size) != NULL;
}

int router_saved_find(const router_saved_t *s, const char *ssid)
{
    for (unsigned i = 0; i < s->count; i++) {
        if (!strcmp(s->net[i].ssid, ssid)) {
            return (int)i;
        }
    }
    return -1;
}

void router_saved_add(router_saved_t *s, const char *ssid, const char *password)
{
    int found = router_saved_find(s, ssid);
    unsigned i;
    if (found >= 0) {
        i = (unsigned)found;
    } else {
        if (s->count < ROUTER_SAVED_MAX) {
            s->count++;
        }
        i = s->count - 1;   /* when full, the last entry is overwritten */
    }
    memmove(&s->net[1], &s->net[0], i * sizeof(s->net[0]));
    copy_str(s->net[0].ssid, ROUTER_NET_SSID, ssid);
    copy_str(s->net[0].password, ROUTER_NET_PASSWORD, password);
}

void router_saved_up(router_saved_t *s, unsigned i)
{
    if (i == 0 || i >= s->count) {
        return;
    }
    router_saved_net_t tmp = s->net[i];
    s->net[i] = s->net[i - 1];
    s->net[i - 1] = tmp;
}

void router_saved_forget(router_saved_t *s, unsigned i)
{
    if (i >= s->count) {
        return;
    }
    memmove(&s->net[i], &s->net[i + 1], (s->count - i - 1) * sizeof(s->net[0]));
    s->count--;
    memset(&s->net[s->count], 0, sizeof(s->net[0]));   /* no password left behind */
}

void router_saved_clean(router_saved_t *s)
{
    bool ok = s->count <= ROUTER_SAVED_MAX;
    for (unsigned i = 0; ok && i < s->count; i++) {
        ok = s->net[i].ssid[0] != '\0'
             && terminated(s->net[i].ssid, ROUTER_NET_SSID)
             && terminated(s->net[i].password, ROUTER_NET_PASSWORD);
    }
    if (!ok) {
        memset(s, 0, sizeof(*s));
    }
}

const char *router_signal(int8_t rssi)
{
    if (rssi == 0) {
        return "-";
    }
    if (rssi >= -60) {
        return "strong";
    }
    if (rssi >= -72) {
        return "fair";
    }
    return "weak";
}

static bool is_seen(const router_join_in_t *in, const char *ssid)
{
    for (unsigned i = 0; i < in->seen_count; i++) {
        if (!strcmp(in->seen[i].ssid, ssid)) {
            return true;
        }
    }
    return false;
}

static int target_index(const router_join_t *j, const router_join_in_t *in)
{
    return in->saved ? router_saved_find(in->saved, j->target.ssid) : -1;
}

/* Starts a join of the target: its own retries, and the 20 s window from now. */
static void join_started(router_join_t *j, uint32_t now_ms, bool by_user)
{
    j->by_user = by_user;
    j->state = ROUTER_WIFI_JOINING;
    j->since_ms = now_ms;
    j->next_ms = now_ms + JOIN_WAIT_MS;
    j->retries = 0;
    j->fails = 0;
    j->fail_hist = 0;
}

/* The join worked: the marks go, and a user's network is saved by the caller. */
static router_join_action_t joined_now(router_join_t *j)
{
    j->state = ROUTER_WIFI_JOINED;
    j->tried = 0;
    j->bad = 0;
    return j->by_user ? ROUTER_JOIN_SAVE : ROUTER_JOIN_NOTHING;
}

/* Mark bit at i moves to i - 1 (and the one there moves down). */
static uint8_t mark_up(uint8_t m, unsigned i)
{
    if (i == 0 || i >= ROUTER_SAVED_MAX) {
        return m;
    }
    const unsigned below = (m >> (i - 1)) & 1u, here = (m >> i) & 1u;
    m = (uint8_t)(m & ~((1u << (i - 1)) | (1u << i)));
    return (uint8_t)(m | (here << (i - 1)) | (below << i));
}

/* Entry i is removed: the marks above it move down one place. The top mark is cleared. */
static uint8_t mark_forget(uint8_t m, unsigned i)
{
    if (i >= ROUTER_SAVED_MAX) {
        return m;
    }
    for (unsigned k = i; k + 1 < ROUTER_SAVED_MAX; k++) {
        const unsigned above = (m >> (k + 1)) & 1u;
        m = (uint8_t)((m & ~(1u << k)) | (above << k));
    }
    return (uint8_t)(m & ~(1u << (ROUTER_SAVED_MAX - 1)));
}

/* First saved network that is in range and has not failed since the last join; else back to the list. */
static router_join_action_t pick_saved(router_join_t *j, const router_join_in_t *in, uint32_t now_ms)
{
    if (in->saved) {
        const unsigned n = in->saved->count < ROUTER_SAVED_MAX ? in->saved->count : ROUTER_SAVED_MAX;
        for (unsigned i = 0; i < n; i++) {
            if (!((j->tried | j->bad) & (1u << i)) && is_seen(in, in->saved->net[i].ssid)) {
                j->target = in->saved->net[i];
                join_started(j, now_ms, false);
                return ROUTER_JOIN_CONNECT;
            }
        }
    }
    /* Nothing joinable now: the list waits, and the timeouts are retried at the next rescan. */
    j->tried = 0;
    j->state = ROUTER_WIFI_PICK;
    j->next_ms = now_ms + RESCAN_MS;
    return ROUTER_JOIN_NOTHING;
}

/* A join failed for good: a wrong password goes to bad, anything else to tried; the scan restarts the search.
 * A saved network, not the user's, is never reported to the user. */
static router_join_action_t saved_failed(router_join_t *j, const router_join_in_t *in, uint32_t now_ms,
                                         bool password)
{
    const int i = target_index(j, in);
    if (i >= 0) {
        if (password) {
            j->bad |= (uint8_t)(1u << i);
        } else {
            j->tried |= (uint8_t)(1u << i);
        }
    }
    j->state = ROUTER_WIFI_SEARCHING;
    j->since_ms = now_ms;
    j->next_ms = now_ms + RESCAN_MS;   /* nonzero: marks the search as started */
    return ROUTER_JOIN_SCAN;
}

/* A connect attempt failed (attempt) or the join window ran out (not attempt). A failed attempt is connected again
 * while the retries last and the attempt's window has not ended, each retry with its own window; two password failures
 * in a row are reported at once, without another attempt. Otherwise the join is reported: a password failure only if the last two failures were both
 * passwords; anything else is not found. */
static router_join_action_t join_failed(router_join_t *j, const router_join_in_t *in, uint32_t now_ms, bool attempt,
                                        bool password)
{
    if (attempt) {
        if (j->fails < 2) {
            j->fails++;
        }
        j->fail_hist = (uint8_t)(((j->fail_hist << 1) | (password ? 1u : 0u)) & 3u);
        const bool two_passwords = j->fails >= 2 && j->fail_hist == 3u;
        if (!two_passwords && j->retries < ROUTER_JOIN_RETRIES && !due(now_ms, j->next_ms)) {
            j->retries++;
            j->next_ms = now_ms + JOIN_WAIT_MS;   /* the retry's own window */
            return ROUTER_JOIN_CONNECT;
        }
    }
    const bool wrong_password = j->fails >= 2 && j->fail_hist == 3u;
    if (j->by_user) {
        j->state = wrong_password ? ROUTER_WIFI_WRONG_PASSWORD : ROUTER_WIFI_NOT_FOUND;
        return ROUTER_JOIN_NOTHING;
    }
    return saved_failed(j, in, now_ms, wrong_password);
}

router_join_action_t router_join_step(router_join_t *j, const router_join_in_t *in, uint32_t now_ms)
{
    /* Zeroed: the first step starts a scan. next_ms is never 0 once started. */
    if (j->state == ROUTER_WIFI_SEARCHING && j->since_ms == 0 && j->next_ms == 0) {
        j->since_ms = now_ms;
        j->next_ms = now_ms + RESCAN_MS;
        return ROUTER_JOIN_SCAN;
    }

    switch (j->state) {
    case ROUTER_WIFI_SEARCHING:
    case ROUTER_WIFI_PICK:
        if (in->scan_done) {
            return pick_saved(j, in, now_ms);
        }
        if (j->state == ROUTER_WIFI_PICK && (j->next_ms == 0 || due(now_ms, j->next_ms))) {
            j->next_ms = now_ms + RESCAN_MS;
            return ROUTER_JOIN_SCAN;
        }
        return ROUTER_JOIN_NOTHING;

    case ROUTER_WIFI_JOINING:
        if (j->next_ms == 0) {             /* a user choice: connect now, whatever the old link says */
            j->next_ms = now_ms + JOIN_WAIT_MS;
            return ROUTER_JOIN_CONNECT;
        }
        if (in->joined) {
            return joined_now(j);
        }
        if (in->fail != ROUTER_FAIL_NONE) {
            return join_failed(j, in, now_ms, true, in->fail == ROUTER_FAIL_PASSWORD);
        }
        if (due(now_ms, j->next_ms)) {
            return join_failed(j, in, now_ms, false, false);
        }
        return ROUTER_JOIN_NOTHING;

    case ROUTER_WIFI_JOINED:
        if (!in->joined) {
            j->state = ROUTER_WIFI_REJOINING;
            j->since_ms = now_ms;
            j->next_ms = now_ms + RETRY_MS;
            return ROUTER_JOIN_CONNECT;
        }
        return ROUTER_JOIN_NOTHING;

    case ROUTER_WIFI_REJOINING:
        if (in->joined) {
            j->state = ROUTER_WIFI_JOINED;
            j->tried = 0;
            j->bad = 0;
            return ROUTER_JOIN_NOTHING;
        }
        if (due(now_ms, j->since_ms + REJOIN_GIVE_UP_MS)) {
            j->tried = 0;
            j->bad = 0;
            j->state = ROUTER_WIFI_SEARCHING;
            j->since_ms = now_ms;
            j->next_ms = now_ms + RESCAN_MS;
            return ROUTER_JOIN_SCAN;
        }
        if (due(now_ms, j->next_ms)) {
            j->next_ms = now_ms + RETRY_MS;
            return ROUTER_JOIN_CONNECT;
        }
        return ROUTER_JOIN_NOTHING;

    case ROUTER_WIFI_WRONG_PASSWORD:
    case ROUTER_WIFI_NOT_FOUND:
        /* The address can come after the 20 s: a join that works now is a join. */
        if (in->joined) {
            return joined_now(j);
        }
        return ROUTER_JOIN_NOTHING;

    default:
        return ROUTER_JOIN_NOTHING;
    }
}

void router_join_user(router_join_t *j, const char *ssid, const char *password, uint32_t now_ms)
{
    memset(&j->target, 0, sizeof(j->target));
    copy_str(j->target.ssid, ROUTER_NET_SSID, ssid);
    copy_str(j->target.password, ROUTER_NET_PASSWORD, password);
    join_started(j, now_ms, true);
    j->next_ms = 0;                    /* connect at the next step */
}

void router_join_rescan(router_join_t *j)
{
    memset(&j->target, 0, sizeof(j->target));
    j->by_user = false;
    j->tried = 0;
    j->bad = ALL_BITS;                 /* the scan only lists networks; the user picks one */
    j->state = ROUTER_WIFI_PICK;
    j->next_ms = 0;                    /* scan at the next step */
}

void router_join_rescan_keep(router_join_t *j)
{
    if (j->state == ROUTER_WIFI_PICK) {
        j->next_ms = 0;                /* scan at the next step; the marks and the target stay */
    }
}

void router_join_forgot(router_join_t *j, unsigned i)
{
    j->tried = mark_forget(j->tried, i);
    j->bad = mark_forget(j->bad, i);
}

void router_join_moved_up(router_join_t *j, unsigned i)
{
    j->tried = mark_up(j->tried, i);
    j->bad = mark_up(j->bad, i);
}
