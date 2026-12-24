#include "ping_frame.h"
#include <string.h>
#include "net_bytes.h"

#define ETH_LEN  14
#define IP_LEN   20
#define ICMP_LEN 8

void net_put_ipv4(uint8_t *ip, size_t len, uint8_t protocol, uint8_t ttl, const uint8_t src[4], const uint8_t dst[4])
{
    memset(ip, 0, IP_LEN);
    ip[0] = 0x45;
    net_put16(ip + 2, len);
    net_put16(ip + 6, 0x4000); /* don't fragment */
    ip[8] = ttl;
    ip[9] = protocol;
    memcpy(ip + 12, src, 4);
    memcpy(ip + 16, dst, 4);
    net_put16(ip + 10, net_checksum(net_sum(ip, IP_LEN, 0)));
}

size_t ping_frame_build(uint8_t *buf, size_t wire_size, const ping_route_t *r, uint16_t id, uint16_t seq)
{
    const size_t len = wire_size - 4;
    uint8_t *ip = buf + ETH_LEN, *icmp = ip + IP_LEN;
    memcpy(buf, r->dst_mac, 6);
    memcpy(buf + 6, r->src_mac, 6);
    net_put16(buf + 12, 0x0800);

    net_put_ipv4(ip, len - ETH_LEN, 1, 64, r->src_ip, r->dst_ip);
    memset(icmp, 0, ICMP_LEN);
    icmp[0] = 8;
    net_put16(icmp + 4, id);
    net_put16(icmp + 6, seq);
    const size_t icmp_len = len - ETH_LEN - IP_LEN;
    for (size_t i = ICMP_LEN; i < icmp_len; i++) {
        icmp[i] = (uint8_t)(i * 31 + seq * 7);
    }
    net_put16(icmp + 2, net_checksum(net_sum(icmp, icmp_len, 0)));
    return len;
}

bool ping_reply_parse(const uint8_t *f, size_t len, const ping_route_t *r, uint16_t id, uint16_t *seq)
{
    if (len < ETH_LEN + IP_LEN + ICMP_LEN || net_get16(f + 12) != 0x0800) {
        return false;
    }
    const uint8_t *ip = f + ETH_LEN;
    const size_t ihl = (ip[0] & 0xfu) * 4;
    if (ip[0] >> 4 != 4 || ihl < IP_LEN || len < ETH_LEN + ihl + ICMP_LEN || ip[9] != 1
            || (net_get16(ip + 6) & 0x3fff) /* fragment */
            || memcmp(ip + 12, r->dst_ip, 4) || memcmp(ip + 16, r->src_ip, 4)) {
        return false;
    }
    const uint8_t *icmp = ip + ihl;
    if (icmp[0] != 0 || icmp[1] != 0 || net_get16(icmp + 4) != id) {
        return false;
    }
    *seq = net_get16(icmp + 6);
    return true;
}
