/* Router mode: settings check, served subnet choice and boot mode. */
#ifndef ROUTER_CORE_H
#define ROUTER_CORE_H

#include <stdbool.h>
#include <stddef.h>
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

/* DHCPDISCOVER probe: a 342-byte frame, the minimum DHCP size with padding. */
#define ROUTER_PROBE_LEN 342

/* untagged DHCPDISCOVER, broadcast flag set */
void router_probe_write(uint8_t frame[ROUTER_PROBE_LEN], const uint8_t mac[6], uint32_t xid);

/* The server's address (host order) if the untagged frame is a DHCP offer to our question, else 0. */
uint32_t router_probe_reply(const uint8_t *frame, size_t len, const uint8_t mac[6], uint32_t xid);

typedef enum { ROUTER_SIDE_NONE, ROUTER_SIDE_SERVED, ROUTER_SIDE_UPSTREAM } router_side_t;

/* Sorts a frame to the side whose VLAN it is in, and strips the tag. */
router_side_t router_sort(uint8_t *frame, size_t *len, const router_config_t *c);

/* True if 192.168.subnet.0/24 shares no address with the upstream network. */
bool router_subnet_free(uint8_t subnet, uint32_t up_ip, uint32_t up_mask);

typedef enum { ROUTER_NO_LINK, ROUTER_NO_UPSTREAM, ROUTER_NO_SUBNET, ROUTER_CHECKING,
               ROUTER_OTHER_SERVER, ROUTER_SERVING } router_state_t;
typedef enum { ROUTER_DO_NOTHING, ROUTER_SEND_PROBE, ROUTER_START_SERVING, ROUTER_STOP_SERVING } router_action_t;
typedef struct { bool link; uint32_t up_ip, up_mask; uint32_t offer_from; /* 0: none */ } router_inputs_t;
typedef struct { router_state_t state; uint8_t subnet; uint32_t check_start_ms, last_probe_ms, other_server; } router_serve_t;
#define ROUTER_CHECK_MS 5000
#define ROUTER_PROBE_EVERY_MS 1500
/* Called periodically; returns what to do now. A zeroed s is the start. */
router_action_t router_serve_step(router_serve_t *s, const router_inputs_t *in, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif
