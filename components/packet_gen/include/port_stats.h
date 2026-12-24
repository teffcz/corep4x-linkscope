#pragma once
/* What is heard on the port: hosts, VLANs, broadcast senders, ARP asks and DHCP. Listen only.
 * Not thread safe: the caller holds a lock. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "device_list.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_VLANS_MAX   16
#define PORT_SENDERS_MAX 16
#define PORT_ASKED_MAX   16
#define PORT_ASKED_TIMES 3
#define PORT_TOP         3

typedef struct {
    uint16_t vlan;
    uint32_t frames, seen_ms;
} port_vlan_t;

typedef struct {
    uint8_t mac[6];
    uint32_t frames, seen_ms;
} port_sender_t;

typedef struct {
    uint8_t ip[4];
    uint8_t times;
    uint32_t seen_ms;
} port_asked_t;

typedef struct {
    device_list_t hosts;                     /* from ARP */
    port_vlan_t vlans[PORT_VLANS_MAX];       /* sorted by number */
    port_sender_t senders[PORT_SENDERS_MAX]; /* of broadcasts */
    port_asked_t asked[PORT_ASKED_MAX];      /* ARP targets */
    uint8_t vlan_count, sender_count, asked_count;
    uint8_t dhcp_server[4];                  /* all zero until one is heard */
    uint32_t broadcast, multicast, arp, dhcp_requests;
    uint32_t broadcast_per_s, multicast_per_s, arp_per_s;
    uint32_t last_broadcast, last_multicast, last_arp, last_ms; /* for the rates */
} port_stats_t;

/* Forgets everything. Called when the link drops and when LinkScope's VLAN changes. */
void port_stats_clear(port_stats_t *p);

/* Counts one frame as received, tag and all. Reads nothing past len. */
void port_stats_frame(port_stats_t *p, const uint8_t *frame, size_t len, uint32_t now_ms);

/* Updates the rates when 1000 ms or more have passed since the last update. */
void port_stats_tick(port_stats_t *p, uint32_t now_ms);

/* Most frames first. Returns how many were written. */
size_t port_stats_top(const port_stats_t *p, port_sender_t out[PORT_TOP]);

/* Asked for at least PORT_ASKED_TIMES times and not heard. Returns how many were written. */
size_t port_stats_unheard(const port_stats_t *p, port_asked_t *out, size_t max);

#ifdef __cplusplus
}
#endif
