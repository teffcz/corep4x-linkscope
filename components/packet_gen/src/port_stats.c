#include "port_stats.h"
#include <string.h>
#include "net_bytes.h"
#include "vlan_tag.h"

#define ETHERTYPE_IPV4 0x0800
#define ETHERTYPE_ARP  0x0806
#define ARP_PACKET     28
#define DHCP_PORT      67
#define IP_PROTO_UDP   17

static const uint8_t k_zero_ip[4];
static const uint8_t k_broadcast_mac[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* Index of the device with this IP, or -1. */
static int host_at(const device_list_t *l, const uint8_t ip[4])
{
    for (int i = 0; i < l->count; i++) {
        if (!memcmp(l->items[i].ip, ip, 4)) {
            return i;
        }
    }
    return -1;
}

static void add_vlan(port_stats_t *p, uint16_t vlan, uint32_t now_ms)
{
    int at = 0;
    while (at < p->vlan_count && p->vlans[at].vlan < vlan) {
        at++;
    }
    if (at < p->vlan_count && p->vlans[at].vlan == vlan) {
        p->vlans[at].frames++;
        p->vlans[at].seen_ms = now_ms;
        return;
    }
    if (p->vlan_count == PORT_VLANS_MAX) {
        int oldest = 0;
        for (int i = 1; i < p->vlan_count; i++) {
            if (now_ms - p->vlans[i].seen_ms > now_ms - p->vlans[oldest].seen_ms) {
                oldest = i;
            }
        }
        memmove(&p->vlans[oldest], &p->vlans[oldest + 1], (size_t)(p->vlan_count - oldest - 1) * sizeof(port_vlan_t));
        p->vlan_count--;
        at -= oldest < at;
    }
    memmove(&p->vlans[at + 1], &p->vlans[at], (size_t)(p->vlan_count - at) * sizeof(port_vlan_t));
    p->vlan_count++;
    p->vlans[at].vlan = vlan;
    p->vlans[at].frames = 1;
    p->vlans[at].seen_ms = now_ms;
}

/* A full table drops the sender with the fewest frames, the longest unheard among those. Busy senders stay. */
static void add_sender(port_stats_t *p, const uint8_t mac[6], uint32_t now_ms)
{
    for (int i = 0; i < p->sender_count; i++) {
        if (!memcmp(p->senders[i].mac, mac, 6)) {
            p->senders[i].frames++;
            p->senders[i].seen_ms = now_ms;
            return;
        }
    }
    if (p->sender_count == PORT_SENDERS_MAX) {
        int drop = 0;
        for (int i = 1; i < p->sender_count; i++) {
            port_sender_t *s = &p->senders[i], *d = &p->senders[drop];
            if (s->frames < d->frames || (s->frames == d->frames && now_ms - s->seen_ms > now_ms - d->seen_ms)) {
                drop = i;
            }
        }
        p->senders[drop] = p->senders[--p->sender_count];
    }
    port_sender_t *s = &p->senders[p->sender_count++];
    memcpy(s->mac, mac, 6);
    s->frames = 1;
    s->seen_ms = now_ms;
}

static void add_asked(port_stats_t *p, const uint8_t ip[4], uint32_t now_ms)
{
    for (int i = 0; i < p->asked_count; i++) {
        if (!memcmp(p->asked[i].ip, ip, 4)) {
            if (p->asked[i].times < UINT8_MAX) {
                p->asked[i].times++;
            }
            p->asked[i].seen_ms = now_ms;
            return;
        }
    }
    if (p->asked_count == PORT_ASKED_MAX) {
        int oldest = 0;
        for (int i = 1; i < p->asked_count; i++) {
            if (now_ms - p->asked[i].seen_ms > now_ms - p->asked[oldest].seen_ms) {
                oldest = i;
            }
        }
        p->asked[oldest] = p->asked[--p->asked_count];
    }
    port_asked_t *a = &p->asked[p->asked_count++];
    memcpy(a->ip, ip, 4);
    a->times = 1;
    a->seen_ms = now_ms;
}

static void remove_asked(port_stats_t *p, const uint8_t ip[4])
{
    for (int i = 0; i < p->asked_count; i++) {
        if (!memcmp(p->asked[i].ip, ip, 4)) {
            p->asked[i] = p->asked[--p->asked_count];
            return;
        }
    }
}

static uint32_t per_second(uint32_t frames, uint32_t ms)
{
    return (uint32_t)((uint64_t)frames * 1000 / ms);
}

void port_stats_clear(port_stats_t *p)
{
    memset(p, 0, sizeof(*p));
}

void port_stats_frame(port_stats_t *p, const uint8_t *f, size_t len, uint32_t now_ms)
{
    if (len < 14) {
        return;
    }
    const uint8_t *dst = f, *src = f + 6;
    size_t type_at = VLAN_TAG_AT;
    if (vlan_tagged(f, len)) {
        uint16_t vlan = (uint16_t)((f[VLAN_TAG_AT + 2] & 0x0f) << 8 | f[VLAN_TAG_AT + 3]);
        if (vlan) { /* priority tags (VLAN 0) are traffic, not a VLAN */
            add_vlan(p, vlan, now_ms);
        }
        type_at += VLAN_TAG_LEN;
    }
    uint16_t type = net_get16(f + type_at);
    size_t l3 = type_at + 2;

    if (!memcmp(dst, k_broadcast_mac, 6)) {
        p->broadcast++;
        add_sender(p, src, now_ms);
    } else if (dst[0] & 1) {
        p->multicast++;
    }

    if (type == ETHERTYPE_ARP) {
        p->arp++;
        if (len < type_at + 2 + ARP_PACKET) {
            return;
        }
        /* device_list_learn wants the untagged 42 bytes: addresses, type, ARP packet. */
        uint8_t plain[14 + ARP_PACKET];
        memcpy(plain, f, 12);
        memcpy(plain + 12, f + type_at, 2 + ARP_PACKET);
        device_list_learn(&p->hosts, plain, sizeof(plain), now_ms);

        uint16_t op = net_get16(plain + 20);
        const uint8_t *sip = plain + 28, *tip = plain + 38;
        /* A probe has sender 0.0.0.0 and an announcement has target equal to sender: neither is an ask.
         * Nor is a request for a host already known: it was heard. */
        if (op == 1 && memcmp(sip, k_zero_ip, 4) && memcmp(tip, k_zero_ip, 4) && memcmp(tip, sip, 4) &&
            host_at(&p->hosts, tip) < 0) {
            add_asked(p, tip, now_ms);
        }
        if (host_at(&p->hosts, sip) >= 0) {
            remove_asked(p, sip);
        }
        return;
    }

    if (type == ETHERTYPE_IPV4 && len >= l3 + 20 && f[l3] >> 4 == 4 && (f[l3] & 0x0f) >= 5 &&
        f[l3 + 9] == IP_PROTO_UDP) {
        size_t udp_at = l3 + (size_t)(f[l3] & 0x0f) * 4;
        if (len >= udp_at + 4) {
            uint16_t sport = net_get16(f + udp_at), dport = net_get16(f + udp_at + 2);
            if (dport == DHCP_PORT) {
                p->dhcp_requests++;
            }
            if (sport == DHCP_PORT && memcmp(f + l3 + 12, k_zero_ip, 4)) {
                memcpy(p->dhcp_server, f + l3 + 12, 4);
            }
        }
    }
}

void port_stats_tick(port_stats_t *p, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - p->last_ms;
    if (elapsed < 1000) {
        return;
    }
    p->broadcast_per_s = per_second(p->broadcast - p->last_broadcast, elapsed);
    p->multicast_per_s = per_second(p->multicast - p->last_multicast, elapsed);
    p->arp_per_s = per_second(p->arp - p->last_arp, elapsed);
    p->last_broadcast = p->broadcast;
    p->last_multicast = p->multicast;
    p->last_arp = p->arp;
    p->last_ms = now_ms;
}

size_t port_stats_top(const port_stats_t *p, port_sender_t out[PORT_TOP])
{
    uint8_t used[PORT_SENDERS_MAX] = { 0 };
    size_t n = 0;
    while (n < PORT_TOP && n < p->sender_count) {
        int best = -1;
        for (int i = 0; i < p->sender_count; i++) {
            if (!used[i] && (best < 0 || p->senders[i].frames > p->senders[best].frames)) {
                best = i;
            }
        }
        used[best] = 1;
        out[n++] = p->senders[best];
    }
    return n;
}

/* True if ip is one of the skipped addresses. An all-zero entry skips nothing: no ask is for 0.0.0.0. */
static bool skipped(const uint8_t skip[PORT_SKIP_MAX][4], const uint8_t ip[4])
{
    for (int k = 0; k < PORT_SKIP_MAX; k++) {
        if (memcmp(skip[k], k_zero_ip, 4) && !memcmp(skip[k], ip, 4)) {
            return true;
        }
    }
    return false;
}

size_t port_stats_unheard(const port_stats_t *p, const uint8_t skip[PORT_SKIP_MAX][4], port_asked_t *out, size_t max)
{
    size_t n = 0;
    for (int i = 0; i < p->asked_count && n < max; i++) {
        if (p->asked[i].times >= PORT_ASKED_TIMES && host_at(&p->hosts, p->asked[i].ip) < 0 &&
            !skipped(skip, p->asked[i].ip)) {
            out[n++] = p->asked[i];
        }
    }
    return n;
}
