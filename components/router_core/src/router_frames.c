#include <string.h>
#include "router_core.h"
#include "net_bytes.h"
#include "vlan_tag.h"

#define ETH_LEN      14
#define IP_MIN       20
#define UDP_LEN      8
#define BOOTP_FIXED  236   /* up to the magic cookie */
#define BOOTP_MIN    240   /* with the cookie: options start here */
#define BOOTP_PAD    300   /* DHCP messages are at least this long */
#define DHCP_SERVER  67
#define DHCP_CLIENT  68
#define DHCP_OFFER   2
#define DHCP_DISCOVER 1
#define OPT_MSG_TYPE 53
#define OPT_SERVER   54

static const uint8_t k_cookie[4] = { 99, 130, 83, 99 };

static void put32(uint8_t *p, uint32_t v)
{
    net_put16(p, v >> 16);
    net_put16(p + 2, v & 0xffffu);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)net_get16(p) << 16 | net_get16(p + 2);
}

void router_probe_write(uint8_t frame[ROUTER_PROBE_LEN], const uint8_t mac[6], uint32_t xid)
{
    static const uint8_t any[4] = { 0, 0, 0, 0 }, all[4] = { 255, 255, 255, 255 };
    const size_t udp_len = UDP_LEN + BOOTP_PAD;
    const size_t ip_len = IP_MIN + udp_len;
    uint8_t *ip = frame + ETH_LEN, *udp = ip + IP_MIN, *bootp = udp + UDP_LEN;

    memset(frame, 0, ROUTER_PROBE_LEN);
    memset(frame, 0xff, 6);
    memcpy(frame + 6, mac, 6);
    net_put16(frame + 12, 0x0800);

    net_put_ipv4(ip, ip_len, 17, 64, any, all);
    net_put16(udp, DHCP_CLIENT);
    net_put16(udp + 2, DHCP_SERVER);
    net_put16(udp + 4, udp_len);     /* checksum 0: not computed */

    bootp[0] = 1;                    /* BOOTREQUEST */
    bootp[1] = 1;                    /* Ethernet */
    bootp[2] = 6;                    /* hardware address length */
    put32(bootp + 4, xid);
    net_put16(bootp + 10, 0x8000);   /* ask for a broadcast reply */
    memcpy(bootp + 28, mac, 6);
    memcpy(bootp + BOOTP_FIXED, k_cookie, sizeof(k_cookie));
    bootp[BOOTP_MIN] = OPT_MSG_TYPE;
    bootp[BOOTP_MIN + 1] = 1;
    bootp[BOOTP_MIN + 2] = DHCP_DISCOVER;
    bootp[BOOTP_MIN + 3] = 255;      /* end; the rest stays zero */
}

uint32_t router_probe_reply(const uint8_t *f, size_t len, const uint8_t mac[6], uint32_t xid)
{
    if (len < ETH_LEN + IP_MIN || net_get16(f + 12) != 0x0800) {
        return 0;
    }
    const uint8_t *ip = f + ETH_LEN;
    const size_t ihl = (ip[0] & 0x0fu) * 4;
    if (ip[0] >> 4 != 4 || ihl < IP_MIN || len - ETH_LEN < ihl) {
        return 0;
    }
    const size_t ip_len = net_get16(ip + 2);
    if (ip[9] != 17 || (net_get16(ip + 6) & 0x3fff) /* fragment */
            || ip_len < ihl + UDP_LEN || ip_len > len - ETH_LEN) {
        return 0;
    }
    const uint8_t *udp = ip + ihl;
    const size_t udp_len = net_get16(udp + 4);
    if (net_get16(udp) != DHCP_SERVER || net_get16(udp + 2) != DHCP_CLIENT
            || udp_len < UDP_LEN + BOOTP_MIN || ihl + udp_len > ip_len) {
        return 0;
    }
    const uint8_t *bootp = udp + UDP_LEN;
    if (bootp[0] != DHCP_OFFER || get32(bootp + 4) != xid || memcmp(bootp + 28, mac, 6)
            || memcmp(bootp + BOOTP_FIXED, k_cookie, sizeof(k_cookie))) {
        return 0;
    }

    /* Walk the options, checking every length, before trusting any of them. */
    const uint8_t *opt = bootp + BOOTP_MIN;
    const size_t opt_len = udp_len - UDP_LEN - BOOTP_MIN;
    int msg_type = -1;
    uint32_t server = 0;
    bool have_server = false;
    for (size_t i = 0; i < opt_len;) {
        const uint8_t code = opt[i];
        if (code == 255) {
            break;
        }
        if (code == 0) {             /* pad */
            i++;
            continue;
        }
        if (i + 1 >= opt_len) {
            return 0;
        }
        const size_t olen = opt[i + 1];
        if (i + 2 + olen > opt_len) {
            return 0;
        }
        const uint8_t *v = opt + i + 2;
        if (code == OPT_MSG_TYPE && msg_type < 0 && olen == 1) {
            msg_type = v[0];
        } else if (code == OPT_SERVER) {
            if (olen != 4) {
                return 0;
            }
            if (!have_server) {
                server = get32(v);
                have_server = true;
            }
        }
        i += 2 + olen;
    }
    if (msg_type != DHCP_OFFER) {
        return 0;
    }
    if (!have_server) {
        server = get32(ip + 12);
    }
    return server;
}

router_side_t router_sort(uint8_t *frame, size_t *len, const router_config_t *c)
{
    if (vlan_tagged(frame, *len)) {
        size_t n = c->wifi ? 0 : vlan_strip(frame, *len, c->served);
        if (n) {
            *len = n;
            return ROUTER_SIDE_SERVED;
        }
        if (c->up_wifi) {
            return ROUTER_SIDE_NONE;
        }
        n = vlan_strip(frame, *len, c->upstream);
        if (n) {
            *len = n;
            return ROUTER_SIDE_UPSTREAM;
        }
        return ROUTER_SIDE_NONE;
    }
    /* Untagged frames belong to the side whose VLAN is 0; Wi-Fi is never a VLAN side. */
    if (!c->wifi && c->served == 0) {
        return ROUTER_SIDE_SERVED;
    }
    if (c->up_wifi) {
        return ROUTER_SIDE_NONE;
    }
    if (c->upstream == 0) {
        return ROUTER_SIDE_UPSTREAM;
    }
    return ROUTER_SIDE_NONE;
}
