#include "wifi_host.h"

#include <errno.h>
#include "esp_hosted.h"
#include "esp_log.h"

static const char *TAG = "wifi_host";

esp_err_t wifi_host_start(void)
{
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
    return ESP_OK;
}
