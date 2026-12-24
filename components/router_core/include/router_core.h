/* Router mode: settings check, served subnet choice and boot mode. */
#ifndef ROUTER_CORE_H
#define ROUTER_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VLAN IDs of the two sides; 0 means untagged. wifi: the served side is the Wi-Fi network and served is ignored.
 * up_wifi: the upstream is a Wi-Fi network and upstream is ignored; the served side is untagged unless a VLAN is set. */
typedef struct {
    uint16_t served;
    uint16_t upstream;
    bool wifi;
    bool up_wifi;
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

/* Sorts a frame to the side whose VLAN it is in, and strips the tag. With wifi, nothing is ever ROUTER_SIDE_SERVED.
 * With up_wifi, nothing is ever ROUTER_SIDE_UPSTREAM. */
router_side_t router_sort(uint8_t *frame, size_t *len, const router_config_t *c);

/* Wi-Fi upstream: saved networks, scan results and the join state machine. Stored unencrypted in NVS. */
#define ROUTER_NET_SSID 33
#define ROUTER_NET_PASSWORD 64
#define ROUTER_SAVED_MAX 5
#define ROUTER_SEEN_MAX 20
typedef struct { char ssid[ROUTER_NET_SSID]; char password[ROUTER_NET_PASSWORD]; } router_saved_net_t;
typedef struct { uint8_t count; router_saved_net_t net[ROUTER_SAVED_MAX]; } router_saved_t;
typedef enum { ROUTER_NET_OPEN, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_UNSUPPORTED } router_security_t;
typedef struct { char ssid[ROUTER_NET_SSID]; int8_t rssi; uint8_t security; } router_net_t;

/* Connects tried again after a failed attempt in one join, before it is reported. */
#define ROUTER_JOIN_RETRIES 2
/* Index in s, or -1. */
int router_saved_find(const router_saved_t *s, const char *ssid);
/* Puts the network first, with this password; an existing name moves to the top. The last one is dropped when full. */
void router_saved_add(router_saved_t *s, const char *ssid, const char *password);
/* Moves entry i one place towards the top. Nothing for 0 or an index past count. */
void router_saved_up(router_saved_t *s, unsigned i);
void router_saved_forget(router_saved_t *s, unsigned i);
/* After loading: invalid content (count too big, a name or password without a terminator) gives an empty list. */
void router_saved_clean(router_saved_t *s);
/* "strong" >= -60 dBm, "fair" >= -72, else "weak"; 0 is unknown and gives "-". */
const char *router_signal(int8_t rssi);

typedef enum { ROUTER_WIFI_SEARCHING, ROUTER_WIFI_PICK, ROUTER_WIFI_JOINING, ROUTER_WIFI_JOINED,
               ROUTER_WIFI_REJOINING, ROUTER_WIFI_WRONG_PASSWORD, ROUTER_WIFI_NOT_FOUND } router_wifi_state_t;
typedef enum { ROUTER_JOIN_NOTHING, ROUTER_JOIN_SCAN, ROUTER_JOIN_CONNECT, ROUTER_JOIN_SAVE } router_join_action_t;
typedef enum { ROUTER_FAIL_NONE, ROUTER_FAIL_PASSWORD, ROUTER_FAIL_NOT_FOUND } router_join_fail_t;
typedef struct {
    const router_saved_t *saved;
    const router_net_t *seen; unsigned seen_count; bool scan_done; /* a scan finished since the last call */
    bool joined;                    /* associated and with an address */
    router_join_fail_t fail;        /* a connect attempt failed since the last call */
} router_join_in_t;
/* Bit per saved index. tried: failed by timeout or not found, retried at the next rescan. bad: wrong password, never
 * joined by itself again until a successful join, the 30 s give-up or Change network. Zeroed is the start.
 * JOINING/PICK with next_ms 0 means "act now". retries and fails count the connects of the current join; fail_hist
 * holds the kind of the last two failures, newest in bit 0 (1: password). */
typedef struct { router_wifi_state_t state; router_saved_net_t target; bool by_user; uint8_t tried; uint8_t bad;
                 uint32_t since_ms, next_ms; uint8_t retries, fails, fail_hist; } router_join_t;
/* Called every loop; returns what to do now. */
router_join_action_t router_join_step(router_join_t *j, const router_join_in_t *in, uint32_t now_ms);
/* The user chose a network. password NULL or "": open network. */
void router_join_user(router_join_t *j, const char *ssid, const char *password, uint32_t now_ms);
/* Change network: drop the target and scan; the list is shown after the scan and nothing joins by itself. */
void router_join_rescan(router_join_t *j);
/* Rescan on the list: only a scan. The marks stay, so a saved network that appears joins unless it is marked.
 * Does nothing unless the list is waiting. */
void router_join_rescan_keep(router_join_t *j);
/* The saved list changed: the marks of the entry at i follow it. Forget removes entry i, Up moves it to i-1. */
void router_join_forgot(router_join_t *j, unsigned i);
void router_join_moved_up(router_join_t *j, unsigned i);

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
