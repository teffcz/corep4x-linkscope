/* Router mode: settings check, served subnet choice and boot mode. */
#ifndef ROUTER_CORE_H
#define ROUTER_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VLAN IDs of the two sides; 0 means untagged. wifi: the served side is the Wi-Fi network and served is ignored. */
typedef struct {
    uint16_t served;
    uint16_t upstream;
    bool wifi;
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

/* Sorts a frame to the side whose VLAN it is in, and strips the tag. With wifi, nothing is ever ROUTER_SIDE_SERVED. */
router_side_t router_sort(uint8_t *frame, size_t *len, const router_config_t *c);

/* Wi-Fi access point settings. The SSID is LinkScope-XXXX from MAC bytes 4 and 5. */
#define ROUTER_SSID_SIZE 15
#define ROUTER_PASSWORD_SIZE 9
#define ROUTER_QR_SIZE 64
void router_ssid(const uint8_t mac[6], char out[ROUTER_SSID_SIZE]);
/* Eight characters from the alphabet, one per random byte. */
void router_password_make(const uint8_t random[8], char out[ROUTER_PASSWORD_SIZE]);
/* True only for the form router_password_make() produces. */
bool router_password_ok(const char *password);
/* WIFI: payload for a QR code that joins the network. */
void router_wifi_qr(const char *ssid, const char *password, char out[ROUTER_QR_SIZE]);

/* True if 192.168.subnet.0/24 shares no address with the upstream network. */
bool router_subnet_free(uint8_t subnet, uint32_t up_ip, uint32_t up_mask);

typedef enum { ROUTER_NO_LINK, ROUTER_NO_UPSTREAM, ROUTER_NO_SUBNET, ROUTER_CHECKING,
               ROUTER_OTHER_SERVER, ROUTER_SERVING, ROUTER_NO_WIFI, ROUTER_STARTING } router_state_t;
typedef enum { ROUTER_DO_NOTHING, ROUTER_SEND_PROBE, ROUTER_START_SERVING, ROUTER_STOP_SERVING } router_action_t;
/* own_network: served side is the Wi-Fi network, so no probe is needed and the link does not stop it. */
typedef struct { bool link; uint32_t up_ip, up_mask; uint32_t offer_from; /* 0: none */ bool own_network; } router_inputs_t;
typedef struct { router_state_t state; uint8_t subnet; bool failed; uint32_t check_start_ms, last_probe_ms, other_server, failed_ms; } router_serve_t;
#define ROUTER_CHECK_MS 5000
#define ROUTER_PROBE_EVERY_MS 1500
#define ROUTER_RETRY_MS 5000
/* Called periodically; returns what to do now. A zeroed s is the start. */
router_action_t router_serve_step(router_serve_t *s, const router_inputs_t *in, uint32_t now_ms);
/* Serving could not start: the state becomes `failed` (ROUTER_NO_WIFI for the access point, ROUTER_NO_UPSTREAM for
 * the VLAN) and nothing is tried again until ROUTER_RETRY_MS later. A Wi-Fi module that failed to come up is not
 * this case: the router keeps its own flag for that, and does not call router_serve_step at all. */
void router_serve_failed(router_serve_t *s, router_state_t failed, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif
