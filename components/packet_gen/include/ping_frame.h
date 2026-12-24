#pragma once
/* Builds ping frames and recognises the replies. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sizes on the wire, including the 4-byte checksum the hardware adds. */
#define FRAME_SMALL 64
#define FRAME_LARGE 1518

typedef struct {
    uint8_t src_mac[6], dst_mac[6];
    uint8_t src_ip[4], dst_ip[4];
} ping_route_t;

/* Writes the frame without its Ethernet checksum and returns its length, wire_size - 4. */
size_t ping_frame_build(uint8_t *buf, size_t wire_size, const ping_route_t *r, uint16_t id, uint16_t seq);

/* True if the frame is a reply from r's destination with this id. */
bool ping_reply_parse(const uint8_t *frame, size_t len, const ping_route_t *r, uint16_t id, uint16_t *seq);

#ifdef __cplusplus
}
#endif
