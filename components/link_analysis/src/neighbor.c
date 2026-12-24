#include "neighbor.h"
#include <stdio.h>
#include <string.h>

/* Everything here comes off the wire, so every length is checked before use. */

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void copy_text(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    size_t n = 0;
    for (size_t i = 0; i < len && src[i] && n + 1 < cap; i++) {
        dst[n++] = (src[i] >= 0x20 && src[i] < 0x7f) ? (char)src[i] : '?';
    }
    dst[n] = 0;
}

static void format_ip(char dst[16], const uint8_t *p)
{
    snprintf(dst, 16, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
}

/* LLDP IDs start with a subtype that says whether the rest is text, a MAC or an address. */
static void copy_id(char *dst, size_t cap, const uint8_t *v, size_t len, uint8_t mac_subtype)
{
    if (len < 2) {
        return;
    }
    if (v[0] == mac_subtype && len == 7) {
        snprintf(dst, cap, "%02x:%02x:%02x:%02x:%02x:%02x", v[1], v[2], v[3], v[4], v[5], v[6]);
    } else {
        copy_text(dst, cap, v + 1, len - 1);
    }
}

static bool parse_lldp(const uint8_t *p, size_t len, neighbor_t *n)
{
    char chassis[sizeof(n->name)] = "";
    bool have_chassis = false, have_port = false;
    while (len >= 2) {
        const unsigned type = p[0] >> 1;
        const size_t tl = (size_t)(p[0] & 1) << 8 | p[1];
        const uint8_t *v = p + 2;
        if (tl > len - 2) {
            return false;
        }
        switch (type) {
        case 0:
            goto done;
        case 1:
            copy_id(chassis, sizeof(chassis), v, tl, 4);
            have_chassis = true;
            break;
        case 2:
            copy_id(n->port, sizeof(n->port), v, tl, 3);
            have_port = true;
            break;
        case 3:
            if (tl >= 2) {
                n->ttl_s = be16(v);
            }
            break;
        case 4:
            copy_text(n->description, sizeof(n->description), v, tl);
            break;
        case 5:
            copy_text(n->name, sizeof(n->name), v, tl);
            break;
        case 8: /* management address: length, family, address... */
            if (tl >= 6 && v[0] == 5 && v[1] == 1) {
                format_ip(n->mgmt_ip, v + 2);
            }
            break;
        case 127: /* IEEE 802.1 port VLAN ID */
            if (tl >= 6 && v[0] == 0x00 && v[1] == 0x80 && v[2] == 0xc2 && v[3] == 1) {
                n->vlan = be16(v + 4);
            }
            break;
        default:
            break;
        }
        p += 2 + tl;
        len -= 2 + tl;
    }
done:
    if (!n->name[0]) {
        memcpy(n->name, chassis, sizeof(chassis));
    }
    return have_chassis && have_port;
}

static bool parse_cdp(const uint8_t *p, size_t len, neighbor_t *n)
{
    if (len < 4) {
        return false;
    }
    n->cdp = true;
    n->ttl_s = p[1];
    p += 4;
    len -= 4;
    while (len >= 4) {
        const unsigned type = be16(p);
        const size_t tl = be16(p + 2); /* includes this 4-byte header */
        if (tl < 4 || tl > len) {
            break; /* trailing padding */
        }
        const uint8_t *v = p + 4;
        const size_t vl = tl - 4;
        switch (type) {
        case 0x0001:
            copy_text(n->name, sizeof(n->name), v, vl);
            break;
        case 0x0002: /* count(4), protocol type(1) length(1) value, address length(2), address */
            if (vl >= 13 && v[4] == 1 && v[5] == 1 && v[6] == 0xcc && be16(v + 7) == 4) {
                format_ip(n->mgmt_ip, v + 9);
            }
            break;
        case 0x0003:
            copy_text(n->port, sizeof(n->port), v, vl);
            break;
        case 0x0006:
            copy_text(n->description, sizeof(n->description), v, vl);
            break;
        case 0x000a:
            if (vl >= 2) {
                n->vlan = be16(v);
            }
            break;
        default:
            break;
        }
        p += tl;
        len -= tl;
    }
    return n->name[0] || n->port[0];
}

bool neighbor_parse(const uint8_t *f, size_t len, uint32_t now_ms, neighbor_t *out)
{
    static const uint8_t cdp_snap[] = { 0xaa, 0xaa, 0x03, 0x00, 0x00, 0x0c, 0x20, 0x00 };
    if (len < 14) {
        return false;
    }
    size_t off = 12;
    if (be16(f + off) == 0x8100) {
        off += 4;
        if (len < off + 2) {
            return false;
        }
    }
    const uint16_t type = be16(f + off);
    off += 2;

    neighbor_t n = { .seen_ms = now_ms };
    memcpy(n.src, f + 6, sizeof(n.src));
    if (type == 0x88cc) {
        n.valid = parse_lldp(f + off, len - off, &n);
    } else if (type <= 1500 && len - off >= sizeof(cdp_snap) && !memcmp(f + off, cdp_snap, sizeof(cdp_snap))) {
        const size_t body = type < len - off ? type : len - off;
        n.valid = body > sizeof(cdp_snap) && parse_cdp(f + off + sizeof(cdp_snap), body - sizeof(cdp_snap), &n);
    }
    if (n.valid) {
        *out = n;
    }
    return n.valid;
}

/* CDP names are often fully qualified where LLDP names are not. */
static bool same_name(const char *a, const char *b)
{
    const size_t la = strlen(a), lb = strlen(b);
    const size_t n = la < lb ? la : lb;
    return n && !memcmp(a, b, n) && (!a[n] || a[n] == '.') && (!b[n] || b[n] == '.');
}

static bool same_device(const neighbor_t *a, const neighbor_t *b)
{
    return !memcmp(a->src, b->src, sizeof(a->src)) || same_name(a->name, b->name);
}

void neighbors_add(neighbors_t *ns, const neighbor_t *n)
{
    if (n->cdp) {
        if (!ns->lldp.valid || !same_device(&ns->lldp, n)) {
            ns->cdp = *n;
            ns->cdp.valid = n->ttl_s != 0;
        }
        return;
    }
    ns->lldp = *n;
    ns->lldp.valid = n->ttl_s != 0;
    if (ns->lldp.valid && ns->cdp.valid && same_device(n, &ns->cdp)) {
        ns->cdp.valid = false;
    }
}

static void expire(neighbor_t *n, uint32_t now_ms)
{
    /* Signed, because the announcement can be slightly newer than now_ms. */
    if (n->valid && (int32_t)(now_ms - n->seen_ms) > n->ttl_s * INT32_C(1000)) {
        n->valid = false;
    }
}

void neighbors_expire(neighbors_t *ns, uint32_t now_ms)
{
    expire(&ns->lldp, now_ms);
    expire(&ns->cdp, now_ms);
}
