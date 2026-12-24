#include "ping_frame.h"
#include <string.h>

#define ETH_LEN  14
#define IP_LEN   20
#define ICMP_LEN 8

static void put16(uint8_t *p, unsigned v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static uint16_t checksum(const uint8_t *p, size_t len)
{
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += get16(p + i);
    }
    if (len & 1) {
        sum += (uint32_t)p[len - 1] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

size_t ping_frame_build(uint8_t *buf, size_t wire_size, const ping_route_t *r, uint16_t id, uint16_t seq)
{
    const size_t len = wire_size - 4;
    uint8_t *ip = buf + ETH_LEN, *icmp = ip + IP_LEN;
    memcpy(buf, r->dst_mac, 6);
    memcpy(buf + 6, r->src_mac, 6);
    put16(buf + 12, 0x0800);

    memset(ip, 0, IP_LEN + ICMP_LEN);
    ip[0] = 0x45;
    put16(ip + 2, len - ETH_LEN);
    put16(ip + 6, 0x4000); /* don't fragment */
    ip[8] = 64;
    ip[9] = 1;
    memcpy(ip + 12, r->src_ip, 4);
    memcpy(ip + 16, r->dst_ip, 4);
    put16(ip + 10, checksum(ip, IP_LEN));

    icmp[0] = 8;
    put16(icmp + 4, id);
    put16(icmp + 6, seq);
    const size_t icmp_len = len - ETH_LEN - IP_LEN;
    for (size_t i = ICMP_LEN; i < icmp_len; i++) {
        icmp[i] = (uint8_t)(i * 31 + seq * 7);
    }
    put16(icmp + 2, checksum(icmp, icmp_len));
    return len;
}

bool ping_reply_parse(const uint8_t *f, size_t len, const ping_route_t *r, uint16_t id, uint16_t *seq)
{
    if (len < ETH_LEN + IP_LEN + ICMP_LEN || get16(f + 12) != 0x0800) {
        return false;
    }
    const uint8_t *ip = f + ETH_LEN;
    const size_t ihl = (ip[0] & 0xfu) * 4;
    if (ip[0] >> 4 != 4 || ihl < IP_LEN || len < ETH_LEN + ihl + ICMP_LEN || ip[9] != 1
            || (get16(ip + 6) & 0x3fff) /* fragment */
            || memcmp(ip + 12, r->dst_ip, 4) || memcmp(ip + 16, r->src_ip, 4)) {
        return false;
    }
    const uint8_t *icmp = ip + ihl;
    if (icmp[0] != 0 || icmp[1] != 0 || get16(icmp + 4) != id) {
        return false;
    }
    *seq = get16(icmp + 6);
    return true;
}
