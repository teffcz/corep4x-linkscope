#include <stddef.h>
#include "router_core.h"

/* Elapsed time since an earlier stamp; unsigned arithmetic makes the uint32_t wrap harmless. */
static uint32_t elapsed(uint32_t now_ms, uint32_t then_ms)
{
    return now_ms - then_ms;
}

void router_serve_failed(router_serve_t *s, router_state_t failed, uint32_t now_ms)
{
    s->state = failed;
    s->failed = true;
    s->failed_ms = now_ms;
}

router_action_t router_serve_step(router_serve_t *s, const router_inputs_t *in, uint32_t now_ms)
{
    if (s->failed) {
        if (elapsed(now_ms, s->failed_ms) < ROUTER_RETRY_MS) {
            return ROUTER_DO_NOTHING;
        }
        s->failed = false;
    }

    if (!in->link) {
        if (s->state == ROUTER_SERVING && in->own_network) {
            return ROUTER_DO_NOTHING;   /* the Wi-Fi network does not depend on the upstream link */
        }
        router_action_t act = s->state == ROUTER_SERVING ? ROUTER_STOP_SERVING : ROUTER_DO_NOTHING;
        s->state = ROUTER_NO_LINK;
        return act;
    }

    if (s->state == ROUTER_SERVING) {
        if (in->up_ip != 0 && !router_subnet_free(s->subnet, in->up_ip, in->up_mask)) {
            /* Leave serving; the next call picks the other subnet and checks again. */
            s->state = ROUTER_NO_UPSTREAM;
            return ROUTER_STOP_SERVING;
        }
        return ROUTER_DO_NOTHING;
    }

    if (s->state == ROUTER_OTHER_SERVER) {
        return ROUTER_DO_NOTHING;
    }

    if (in->up_ip == 0) {
        s->state = ROUTER_NO_UPSTREAM;
        return ROUTER_DO_NOTHING;
    }

    uint8_t subnet = router_pick_subnet(in->up_ip, in->up_mask);
    if (subnet == 0) {
        s->state = ROUTER_NO_SUBNET;
        return ROUTER_DO_NOTHING;
    }

    if (in->own_network) {
        s->state = ROUTER_SERVING;
        s->subnet = subnet;
        return ROUTER_START_SERVING;
    }

    if (s->state != ROUTER_CHECKING) {
        s->state = ROUTER_CHECKING;
        s->subnet = subnet;
        s->check_start_ms = now_ms;
        s->last_probe_ms = now_ms;
        return ROUTER_SEND_PROBE;
    }

    s->subnet = subnet;
    if (in->offer_from != 0) {
        s->state = ROUTER_OTHER_SERVER;
        s->other_server = in->offer_from;
        return ROUTER_DO_NOTHING;
    }
    if (elapsed(now_ms, s->check_start_ms) >= ROUTER_CHECK_MS) {
        s->state = ROUTER_SERVING;
        return ROUTER_START_SERVING;
    }
    if (elapsed(now_ms, s->last_probe_ms) >= ROUTER_PROBE_EVERY_MS) {
        s->last_probe_ms = now_ms;
        return ROUTER_SEND_PROBE;
    }
    return ROUTER_DO_NOTHING;
}
