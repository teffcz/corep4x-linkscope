#include <stdio.h>
#include <string.h>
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
    if (c->wifi && c->up_wifi) {
        return "Wi-Fi can be on one side only";
    }
    if (c->up_wifi) {
        return c->served > ROUTER_MAX_VLAN ? "VLANs are 1 to 4094" : NULL;
    }
    if (c->wifi) {
        return c->upstream > ROUTER_MAX_VLAN ? "VLANs are 1 to 4094" : NULL;
    }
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

/* No 0, O, 1 or I, so the password can be read off a label. */
static const char k_password_chars[] = "abcdefghjkmnpqrstuvwxyz23456789";
#define PASSWORD_LEN 8
#define PASSWORD_CHARS (sizeof(k_password_chars) - 1)

void router_ssid(const uint8_t mac[6], char out[ROUTER_SSID_SIZE])
{
    snprintf(out, ROUTER_SSID_SIZE, "LinkScope-%02X%02X", (unsigned)mac[4], (unsigned)mac[5]);
}

void router_password_make(const uint8_t random[8], char out[ROUTER_PASSWORD_SIZE])
{
    for (unsigned i = 0; i < PASSWORD_LEN; i++) {
        out[i] = k_password_chars[random[i] % PASSWORD_CHARS];
    }
    out[PASSWORD_LEN] = '\0';
}

bool router_password_ok(const char *password)
{
    if (strlen(password) != PASSWORD_LEN) {
        return false;
    }
    for (unsigned i = 0; i < PASSWORD_LEN; i++) {
        if (!strchr(k_password_chars, password[i])) {
            return false;
        }
    }
    return true;
}

void router_wifi_qr(const char *ssid, const char *password, char out[ROUTER_QR_SIZE])
{
    /* WPA covers the WPA2/WPA3 mixed mode the access point runs. */
    snprintf(out, ROUTER_QR_SIZE, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
}
