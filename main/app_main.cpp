#include <M5GFX.h>
#include "console.h"
#include "esp_log.h"
#include "eth_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "packet_sender.h"
#include "ui_view.hpp"

static const char *TAG = "app";

static QueueHandle_t s_actions;

// Mode changes and the loopback test block, so they run here instead of in the UI loop.
static void action_task(void *)
{
    ui::Action a;
    while (xQueueReceive(s_actions, &a, portMAX_DELAY)) {
        const int n = static_cast<int>(a);
        esp_err_t err = ESP_OK;
        switch (a) {
        case ui::Action::ResetCounters:
            eth_port_reset_counters();
            break;
        case ui::Action::SpeedAuto:
        case ui::Action::Speed100:
        case ui::Action::Speed10:
            err = eth_port_set_speed(static_cast<ui_speed_t>(n - static_cast<int>(ui::Action::SpeedAuto)));
            break;
        case ui::Action::PairsAuto:
        case ui::Action::PairsMdi:
        case ui::Action::PairsMdix:
            err = eth_port_set_pairs(static_cast<ip101_pairs_t>(n - static_cast<int>(ui::Action::PairsAuto)));
            break;
        case ui::Action::Loopback:
            err = eth_port_loopback_test();
            break;
        case ui::Action::PingQuick:
        case ui::Action::PingContinuous:
            packet_sender_set_mode(static_cast<ping_mode_t>(n - static_cast<int>(ui::Action::PingQuick)));
            break;
        case ui::Action::PingStart:
            err = packet_sender_start();
            break;
        case ui::Action::PingStop:
            packet_sender_stop();
            break;
        default:
            break;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "action %d failed: %s", n, esp_err_to_name(err));
        }
    }
}

extern "C" void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    // Must come before Ethernet. M5GFX's CoreP4X start-up switches on the L3B rail
    // (M5IOE1 pin 12), which powers the Ethernet PHY as well as other peripherals.
    static M5GFX display;
    display.begin();
    if (display.getBoard() != lgfx::board_t::board_M5CoreP4X) {
        ESP_LOGE(TAG, "CoreP4X not detected (board id %d): the PHY may have no power", (int)display.getBoard());
    }
    display.setBrightness(160);

    err = eth_port_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ethernet failed to start: %s", esp_err_to_name(err));
    }
    console_start();

    s_actions = xQueueCreate(4, sizeof(ui::Action));
    ESP_ERROR_CHECK(s_actions ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(action_task, "actions", 4096, nullptr, 5, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);

    static M5Canvas canvas(&display);
    canvas.setColorDepth(16);
    canvas.setPsram(true);
    if (!canvas.createSprite(ui::kSize, ui::kSize)) {
        ESP_LOGE(TAG, "no memory for the screen buffer; console only");
        return;
    }

    static ui_model_t model;
    ui::Tab tab = ui::Tab::Link;
    bool was_touched = false;
    TickType_t next_draw = xTaskGetTickCount();
    while (true) {
        lgfx::touch_point_t p;
        const bool touched = display.getTouch(&p) > 0;
        bool redraw = false;
        if (touched && !was_touched) {
            const ui::Action a = ui::hit(model, tab, p.x, p.y);
            if (a >= ui::Action::ShowLink && a <= ui::Action::ShowLog) {
                tab = static_cast<ui::Tab>(static_cast<int>(a) - static_cast<int>(ui::Action::ShowLink));
                redraw = true;
            } else if (a == ui::Action::OpenSend) {
                tab = ui::Tab::Send;
                redraw = true;
            } else if (a != ui::Action::None) {
                xQueueSend(s_actions, &a, 0); // a full queue means we're busy: drop the tap
            }
        }
        was_touched = touched;

        const TickType_t now = xTaskGetTickCount();
        if (redraw || static_cast<int32_t>(now - next_draw) >= 0) {
            eth_port_snapshot(&model);
            ui::draw(canvas, model, tab);
            canvas.pushSprite(0, 0);
            next_draw = now + pdMS_TO_TICKS(100);
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
