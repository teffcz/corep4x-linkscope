#pragma once
/* Finds out which switch port we are plugged into, from LLDP and CDP announcements.
 * Switches keep LLDP to the cable it was sent on, so it comes from the device at the other end. Many
 * pass CDP along like ordinary multicast, so CDP can come from further away. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    bool cdp;            /* false = LLDP */
    uint8_t src[6];
    char name[48];
    char port[48];
    char description[48]; /* LLDP port description or CDP platform */
    char mgmt_ip[16];
    uint16_t vlan;       /* 0 = not announced */
    uint16_t ttl_s;      /* 0 = the sender is going away */
    uint32_t seen_ms;
} neighbor_t;

typedef struct {
    neighbor_t lldp; /* directly connected */
    neighbor_t cdp;  /* Behind the LLDP device. Without LLDP, it may be connected directly or further away */
} neighbors_t;

/* Returns true and overwrites *out if frame (starting at the destination MAC) is LLDP or CDP. */
bool neighbor_parse(const uint8_t *frame, size_t len, uint32_t now_ms, neighbor_t *out);

/* Stores an announcement. CDP from the device that also sends LLDP is dropped. */
void neighbors_add(neighbors_t *ns, const neighbor_t *n);

/* Forgets announcements older than their own hold time. */
void neighbors_expire(neighbors_t *ns, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
