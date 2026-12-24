#include <stddef.h>
#include "router_core.h"

#define ROUTER_MAX_VLAN 4094
#define SUBNET_MASK 0xffffff00u   /* served networks are /24 */

static bool overlaps(uint32_t net, uint32_t up_ip, uint32_t up_mask)
{
    /* The shorter of the two masks decides whether they share an address. */
    uint32_t mask = up_mask < SUBNET_MASK ? up_mask : SUBNET_MASK;
    return (net & mask) == (up_ip & mask);
}

const char *router_config_error(const router_config_t *c)
{
    if (c->served > ROUTER_MAX_VLAN || c->upstream > ROUTER_MAX_VLAN) {
        return "VLANs are 1 to 4094";
    }
    if (c->served == c->upstream) {
        return "Served and upstream must differ";
    }
    return NULL;
}

bool router_subnet_free(uint8_t subnet, uint32_t up_ip, uint32_t up_mask)
{
    return !overlaps(ROUTER_IP(192, 168, subnet, 0), up_ip, up_mask);
}

uint8_t router_pick_subnet(uint32_t up_ip, uint32_t up_mask)
{
    static const uint8_t candidates[] = { 50, 60 };
    for (unsigned i = 0; i < sizeof(candidates); i++) {
        if (router_subnet_free(candidates[i], up_ip, up_mask)) {
            return candidates[i];
        }
    }
    return 0;
}

bool router_boot_wanted(bool software_reset, uint32_t marker)
{
    return software_reset && marker == ROUTER_BOOT_MARKER;
}
