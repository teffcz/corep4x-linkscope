#include "device_list.h"
#include <string.h>

void device_list_learn(device_list_t *l, const uint8_t *f, size_t len, uint32_t now_ms)
{
    static const uint8_t arp[] = { 0x08, 0x06, 0, 1, 0x08, 0, 6, 4 };
    static const uint8_t none[4] = { 0 };
    if (len < 42 || memcmp(f + 12, arp, sizeof(arp))) {
        return;
    }
    const uint8_t *mac = f + 22, *ip = f + 28;
    if ((mac[0] & 1) || !memcmp(ip, none, 4)) { /* an all-zero address is a probe */
        return;
    }
    int at = 0;
    while (at < l->count && memcmp(l->items[at].ip, ip, 4) < 0) {
        at++;
    }
    if (at == l->count || memcmp(l->items[at].ip, ip, 4)) {
        if (l->count == DEVICES_MAX) {
            int oldest = 0;
            for (int i = 1; i < l->count; i++) {
                if (now_ms - l->items[i].seen_ms > now_ms - l->items[oldest].seen_ms) {
                    oldest = i;
                }
            }
            memmove(&l->items[oldest], &l->items[oldest + 1], (l->count - oldest - 1) * sizeof(device_t));
            l->count--;
            at -= oldest < at;
        }
        memmove(&l->items[at + 1], &l->items[at], (l->count - at) * sizeof(device_t));
        l->count++;
        memcpy(l->items[at].ip, ip, 4);
    }
    memcpy(l->items[at].mac, mac, 6);
    l->items[at].seen_ms = now_ms;
}
