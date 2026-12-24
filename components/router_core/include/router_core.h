/* Router mode: settings check, served subnet choice and boot mode. */
#ifndef ROUTER_CORE_H
#define ROUTER_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VLAN IDs of the two sides; 0 means untagged. */
typedef struct {
    uint16_t served;
    uint16_t upstream;
} router_config_t;

/* Returns NULL if the settings are allowed, else the reason. */
const char *router_config_error(const router_config_t *c);

/* Picks the third octet of a served 192.168.X.0/24: 50, 60 or 0 if none is free.
 * Addresses are in host byte order. */
uint8_t router_pick_subnet(uint32_t up_ip, uint32_t up_mask);

/* Written to a retained register before a restart into router mode. */
#define ROUTER_BOOT_MARKER 0x524f5554u

/* True only after a software reset with the marker set, so a power cut or crash boots the tester. */
bool router_boot_wanted(bool software_reset, uint32_t marker);

#define ROUTER_IP(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

#ifdef __cplusplus
}
#endif

#endif
