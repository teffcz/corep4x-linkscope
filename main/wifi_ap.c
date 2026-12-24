#include "wifi_ap.h"

#include <errno.h>
#include <string.h>
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_netif_defaults.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define AP_CHANNEL       6
#define AP_MAX_STATIONS  8
#define SSID_MAX         32
#define PASSWORD_MIN     8
#define PASSWORD_MAX     63
#define POLL_MS          50
#define START_WAIT_MS    5000
#define STOP_WAIT_MS     1000

static const char *TAG = "wifi_ap";

/* ready: the module is up and the access point is configured. started: esp_wifi_start() has succeeded and
 * wifi_ap_stop() has not. Both are only written by the router task. */
static bool s_ready;
static bool s_started;
static esp_netif_t *s_netif;

esp_err_t wifi_ap_init(const char *ssid, const char *password, esp_netif_t **netif)
{
    if (!ssid || !password || !netif) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t ssid_len = strlen(ssid), password_len = strlen(password);
    /* An open network is never configured: a short or missing password is refused. */
    if (ssid_len == 0 || ssid_len > SSID_MAX || password_len < PASSWORD_MIN || password_len > PASSWORD_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Starts the host side of the module: the reset pulse, the SDIO link and the bring-up handshake. Fails
     * if the module does not answer; it does not restart the board (see sdkconfig.defaults). */
    int rc = esp_hosted_init();
    if (rc != 0) {
        ESP_LOGE(TAG, "host side of the Wi-Fi module: %d", rc);
        return ESP_FAIL;
    }
    rc = esp_hosted_connect_to_slave();
    if (rc != 0) {
        ESP_LOGE(TAG, "Wi-Fi module did not answer: %d", rc);
        return rc == -ETIMEDOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    /* esp_netif_create_default_wifi_ap() asserts on failure; these are the same three calls, with errors
     * returned. Nothing has been registered for the access point before this point. */
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_WIFI_AP();
    esp_netif_t *ap = esp_netif_new(&netif_cfg);
    if (!ap) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_netif_attach_wifi_ap(ap);
    if (err != ESP_OK) {
        esp_netif_destroy(ap);
        return err;
    }
    err = esp_wifi_set_default_wifi_ap_handlers();
    if (err != ESP_OK) {
        return err;
    }
    /* The default handlers also register esp_wifi_stop as a shutdown handler. A restart while the module is in
     * reset would then wait several seconds for it, so it is taken back out here. */
    err = esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "shutdown handler not removed: %s", esp_err_to_name(err));
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    /* The module would otherwise keep the network name and password in its own flash. */
    init_cfg.nvs_enable = 0;
    err = esp_wifi_init(&init_cfg);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_AP);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init: %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t conf = { 0 };
    memcpy(conf.ap.ssid, ssid, ssid_len);
    conf.ap.ssid_len = (uint8_t)ssid_len;
    memcpy(conf.ap.password, password, password_len);
    conf.ap.channel = AP_CHANNEL;
    /* WPA2 and WPA3 in one network: WPA3 devices use SAE, older ones the WPA2 key. PMF is allowed but not
     * required, so WPA2-only devices still join. */
    conf.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
    conf.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    conf.ap.pmf_cfg.capable = true;
    conf.ap.pmf_cfg.required = false;
    conf.ap.max_connection = AP_MAX_STATIONS;
    conf.ap.ssid_hidden = 0;
    err = esp_wifi_set_config(WIFI_IF_AP, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "access point config: %s", esp_err_to_name(err));
        return err;
    }

    s_netif = ap;
    s_ready = true;
    *netif = ap;
    ESP_LOGI(TAG, "access point configured on channel %d", AP_CHANNEL);
    return ESP_OK;
}

esp_err_t wifi_ap_start(void)
{
    if (!s_ready || s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "access point start: %s", esp_err_to_name(err));
        return err;
    }
    s_started = true;
    /* The netif is brought up by the WIFI_EVENT_AP_START handler, which runs on the event task. */
    for (unsigned waited = 0; waited < START_WAIT_MS; waited += POLL_MS) {
        if (esp_netif_is_netif_up(s_netif)) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    ESP_LOGE(TAG, "access point netif not up after %d ms", START_WAIT_MS);
    wifi_ap_stop();
    return ESP_ERR_TIMEOUT;
}

void wifi_ap_stop(void)
{
    if (!s_started) {
        return;
    }
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "access point stop: %s", esp_err_to_name(err));
        return;
    }
    s_started = false;
    /* The WIFI_EVENT_AP_STOP handler takes the netif down on the event task. Wait for it, so that a start
     * right after this does not see the old netif as up. */
    for (unsigned waited = 0; waited < STOP_WAIT_MS; waited += POLL_MS) {
        if (!esp_netif_is_netif_up(s_netif)) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    ESP_LOGW(TAG, "access point netif still up %d ms after stop", STOP_WAIT_MS);
}

esp_err_t wifi_ap_clients(unsigned *count)
{
    if (!count) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!s_started) {
        return ESP_OK;
    }
    static wifi_sta_list_t list; /* about 400 bytes: kept off the router task's stack */
    esp_err_t err = esp_wifi_ap_get_sta_list(&list);
    if (err != ESP_OK) {
        return err;
    }
    if (list.num < 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *count = (unsigned)list.num;
    return ESP_OK;
}
