#include "wifi_sta.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_defaults.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_host.h"

#define SCAN_RECORDS   32   /* access points kept from one scan; more are dropped, weakest first */
#define SETTLE_MS      300  /* after our own disconnect, so its events are handled before a new join starts */
#define SSID_BYTES     32   /* esp_wifi keeps the name in 32 bytes, not NUL-terminated */
#define PASSWORD_BYTES 63

static const char *TAG = "wifi_sta";

/* Set only in wifi_sta_init(). s_started: esp_wifi_start() succeeded and nothing has stopped it. */
static bool s_ready;
static bool s_started;
static wifi_ap_record_t s_records[SCAN_RECORDS]; /* about 3 KB: static, off the router task's stack */

/* Set by the event task, read and cleared by the router task. s_joining: a connect was started and has no address
 * yet, so a disconnect now is a failed join. */
static atomic_bool s_joined;
static atomic_bool s_joining;
static atomic_int s_failure; /* router_join_fail_t */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id != WIFI_EVENT_STA_DISCONNECTED) {
        return;
    }
    const wifi_event_sta_disconnected_t *e = data;
    atomic_store(&s_joined, false);
    switch (e->reason) {
    case WIFI_REASON_ASSOC_LEAVE:
        /* Our own disconnect (a new connect, or Change network): not a failed join. */
        break;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        atomic_store(&s_failure, ROUTER_FAIL_PASSWORD);
        break;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        atomic_store(&s_failure, ROUTER_FAIL_NOT_FOUND);
        break;
    default:
        /* Any other reason during a join is a failed join; AUTH_EXPIRE is not taken for a wrong password. A link
         * that was up and dropped is not a failed join. */
        if (atomic_load(&s_joining)) {
            atomic_store(&s_failure, ROUTER_FAIL_NOT_FOUND);
        }
        break;
    }
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    atomic_store(&s_joining, false);
    atomic_store(&s_joined, true);
}

static void on_lost_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    atomic_store(&s_joined, false);
}

/* Security of a scanned network. Company logins, OWE and WEP are listed but cannot be joined. */
static router_security_t classify(wifi_auth_mode_t auth)
{
    switch (auth) {
    case WIFI_AUTH_OPEN:
        return ROUTER_NET_OPEN;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return ROUTER_NET_PASSWORD_NEEDED;
    default:
        return ROUTER_NET_UNSUPPORTED;
    }
}

/* Strongest first. */
static int by_signal(const void *a, const void *b)
{
    const wifi_ap_record_t *x = a, *y = b;
    return (int)y->rssi - (int)x->rssi;
}

static void copy_name(char *dst, const uint8_t *src)
{
    size_t len = strnlen((const char *)src, SSID_BYTES);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

esp_err_t wifi_sta_init(esp_netif_t **netif)
{
    if (!netif) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = wifi_host_start();
    if (err != ESP_OK) {
        return err;
    }

    /* The same calls as esp_netif_create_default_wifi_sta(), with errors returned. */
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_WIFI_STA();
    esp_netif_t *sta = esp_netif_new(&netif_cfg);
    if (!sta) {
        return ESP_ERR_NO_MEM;
    }
    err = esp_netif_attach_wifi_station(sta);
    if (err != ESP_OK) {
        esp_netif_destroy(sta);
        return err;
    }
    err = esp_wifi_set_default_wifi_sta_handlers();
    if (err != ESP_OK) {
        return err;
    }
    /* As for the access point: a restart while the module is in reset must not wait for esp_wifi_stop(). */
    err = esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "shutdown handler not removed: %s", esp_err_to_name(err));
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    /* The module would otherwise keep the network names and passwords in its own flash. */
    init_cfg.nvs_enable = 0;
    err = esp_wifi_init(&init_cfg);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_wifi, NULL);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_lost_ip, NULL);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "station start: %s", esp_err_to_name(err));
        return err;
    }
    s_started = true;
    s_ready = true;
    *netif = sta;
    ESP_LOGI(TAG, "station started");
    return ESP_OK;
}

esp_err_t wifi_sta_scan(router_net_t *out, unsigned max, unsigned *count)
{
    if (!out || !count) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!atomic_load(&s_joined)) {
        /* A connect still in progress makes esp_wifi_scan_start() fail with ESP_ERR_WIFI_STATE. Drop it first. Our own
         * disconnect reports ASSOC_LEAVE, which is not in the failure table; anything left in the flag is cleared. */
        atomic_store(&s_joining, false);
        const esp_err_t d = esp_wifi_disconnect();
        if (d != ESP_OK && d != ESP_ERR_WIFI_NOT_CONNECT) {
            ESP_LOGW(TAG, "scan: disconnect: %s", esp_err_to_name(d));
        }
        vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));
        atomic_store(&s_failure, ROUTER_FAIL_NONE);
    }
    wifi_scan_config_t cfg = { 0 }; /* all channels, visible networks only */
    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan: %s", esp_err_to_name(err));
        return err;
    }
    uint16_t n = SCAN_RECORDS;
    err = esp_wifi_scan_get_ap_records(&n, s_records);
    if (err != ESP_OK) {
        return err;
    }
    qsort(s_records, n, sizeof(s_records[0]), by_signal);

    unsigned found = 0;
    for (unsigned i = 0; i < n && found < max; i++) {
        const wifi_ap_record_t *r = &s_records[i];
        if (r->ssid[0] == '\0') {
            continue;
        }
        router_net_t *dst = NULL;
        router_net_t name = { 0 };
        copy_name(name.ssid, r->ssid);
        for (unsigned k = 0; k < found; k++) {
            if (!strcmp(out[k].ssid, name.ssid)) {
                dst = &out[k];   /* sorted: the first one seen is the strongest */
                break;
            }
        }
        if (dst) {
            continue;
        }
        out[found] = name;
        out[found].rssi = r->rssi;
        out[found].security = classify(r->authmode);
        found++;
    }
    *count = found;
    return ESP_OK;
}

esp_err_t wifi_sta_connect(const char *ssid, const char *password)
{
    if (!ssid || !password) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t ssid_len = strlen(ssid), password_len = strlen(password);
    if (ssid_len == 0 || ssid_len > SSID_BYTES || password_len > PASSWORD_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Drop the old link first. Its disconnect event may still be queued: wait for it, then clear what it left. */
    atomic_store(&s_joined, false);
    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));
    atomic_store(&s_joined, false);
    atomic_store(&s_failure, ROUTER_FAIL_NONE);

    wifi_config_t conf = { 0 };
    memcpy(conf.sta.ssid, ssid, ssid_len);
    memcpy(conf.sta.password, password, password_len);
    /* All channels, strongest first: the one that answers best is the one joined. */
    conf.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    conf.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    /* WPA3 and WPA2 in one network: PMF is allowed, and SAE uses both hash-to-element and the older method. */
    conf.sta.pmf_cfg.capable = true;
    conf.sta.pmf_cfg.required = false;
    conf.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    err = esp_wifi_set_config(WIFI_IF_STA, &conf);
    if (err == ESP_OK) {
        atomic_store(&s_joining, true);
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        atomic_store(&s_joining, false);
        ESP_LOGW(TAG, "join not started: %s", esp_err_to_name(err));
    }
    return err;
}

void wifi_sta_disconnect(void)
{
    atomic_store(&s_joined, false);
    atomic_store(&s_joining, false);
    if (s_started) {
        esp_wifi_disconnect();
    }
}

bool wifi_sta_joined(void)
{
    return atomic_load(&s_joined);
}

bool wifi_sta_associated(void)
{
    wifi_ap_record_t info;
    return s_started && esp_wifi_sta_get_ap_info(&info) == ESP_OK;
}

router_join_fail_t wifi_sta_take_failure(void)
{
    return (router_join_fail_t)atomic_exchange(&s_failure, ROUTER_FAIL_NONE);
}

esp_err_t wifi_sta_signal(int8_t *rssi)
{
    if (!rssi) {
        return ESP_ERR_INVALID_ARG;
    }
    wifi_ap_record_t info;
    esp_err_t err = esp_wifi_sta_get_ap_info(&info);
    if (err == ESP_OK) {
        *rssi = info.rssi;
    }
    return err;
}
