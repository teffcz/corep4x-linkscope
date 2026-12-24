#pragma once
/* Finds out which switch port we are plugged into, from LLDP and CDP announcements. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    bool cdp;            /* false = LLDP */
    char name[48];
    char port[48];
    char description[48]; /* LLDP port description or CDP platform */
    char mgmt_ip[16];
    uint16_t vlan;       /* 0 = not announced */
    uint16_t ttl_s;
    uint32_t seen_ms;
} neighbor_t;

/* Returns true and overwrites *out if frame (starting at the destination MAC) is LLDP or CDP. */
bool neighbor_parse(const uint8_t *frame, size_t len, uint32_t now_ms, neighbor_t *out);

#ifdef __cplusplus
}
#endif
