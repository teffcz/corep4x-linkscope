#pragma once
/* 802.1Q tags: 0x8100, then the VLAN number, between the addresses and the type. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define VLAN_TAG_AT  12
#define VLAN_TAG_LEN 4
#define VLAN_MAX     4094

static inline bool vlan_tagged(const uint8_t *frame, size_t len)
{
    return len >= VLAN_TAG_AT + VLAN_TAG_LEN + 2 && frame[VLAN_TAG_AT] == 0x81 && frame[VLAN_TAG_AT + 1] == 0;
}

static inline void vlan_tag_write(uint8_t tag[VLAN_TAG_LEN], uint16_t vlan)
{
    tag[0] = 0x81;
    tag[1] = 0;
    tag[2] = (uint8_t)(vlan >> 8);
    tag[3] = (uint8_t)vlan;
}

/* Removes the tag and returns the new length, or 0, changing nothing, if the frame isn't in this VLAN. */
static inline size_t vlan_strip(uint8_t *frame, size_t len, uint16_t vlan)
{
    if (!vlan_tagged(frame, len) || ((frame[VLAN_TAG_AT + 2] & 0x0f) << 8 | frame[VLAN_TAG_AT + 3]) != vlan) {
        return 0;
    }
    memmove(frame + VLAN_TAG_AT, frame + VLAN_TAG_AT + VLAN_TAG_LEN, len - VLAN_TAG_AT - VLAN_TAG_LEN);
    return len - VLAN_TAG_LEN;
}
