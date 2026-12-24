#pragma once
/* Big-endian fields and Internet checksums. */
#include <stddef.h>
#include <stdint.h>

static inline void net_put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline uint16_t net_get16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

/* Adds to a running sum; every part but the last must have an even length. */
static inline uint32_t net_sum(const uint8_t *p, size_t len, uint32_t sum)
{
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += net_get16(p + i);
    }
    return len & 1 ? sum + ((uint32_t)p[len - 1] << 8) : sum;
}

static inline uint16_t net_checksum(uint32_t sum)
{
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

/* Writes a 20-byte IPv4 header. len includes it. */
void net_put_ipv4(uint8_t *ip, size_t len, uint8_t protocol, uint8_t ttl, const uint8_t src[4], const uint8_t dst[4]);
