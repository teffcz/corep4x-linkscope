#pragma once
/* Devices heard on the network, learned from ARP. Not thread safe: the caller holds a lock. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVICES_MAX 32

typedef struct {
    uint8_t ip[4], mac[6];
    uint32_t seen_ms;
} device_t;

typedef struct {
    device_t items[DEVICES_MAX]; /* sorted by IP address */
    uint8_t count;
} device_list_t;

/* Adds the sender if the frame is ARP. When the list is full, drops the device heard longest ago. */
void device_list_learn(device_list_t *l, const uint8_t *frame, size_t len, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
