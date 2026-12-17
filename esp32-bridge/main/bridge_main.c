/*
 * bridge_main.c - ESP32 #1 entry point.
 *
 * app_main() starts the three modules, then becomes the "status" loop:
 * once per second it
 *   - tells the STM32 the link status (shown as W/M/R dots on the LCD)
 *   - publishes a retained status message for the Linux gateway
 *   - broadcasts the ESP-NOW beacon the remote uses to find us
 *   - updates the on-board LED:  off = no Wi-Fi, blinking = Wi-Fi but no MQTT,
 *                                on = everything connected
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "bridge.h"

static const char *TAG = "bridge";
bridge_status_t g_bridge;

void app_main(void)
{
    esp_err_t err = nvs_flash_init();              /* Wi-Fi stores calibration data in NVS */
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    gpio_reset_pin(CONFIG_LIN_STATUS_LED_GPIO);
    gpio_set_direction(CONFIG_LIN_STATUS_LED_GPIO, GPIO_MODE_OUTPUT);

    ESP_LOGI(TAG, "LIN bridge starting");
    hub_link_start();
    net_start();
    remote_link_start();   /* needs Wi-Fi started first */

    bool blink = false;
    int tick = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        blink = !blink;
        gpio_set_level(CONFIG_LIN_STATUS_LED_GPIO,
                       g_bridge.mqtt ? 1 : (g_bridge.wifi ? blink : 0));

        if (++tick % 4) continue;                   /* the rest runs once per second */
        int64_t now = esp_timer_get_time();

        if (g_bridge.wifi) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) g_bridge.rssi = ap.rssi;
        }

        lin_bridge_stat_t st = {
            .wifi = g_bridge.wifi, .mqtt = g_bridge.mqtt,
            .remote = remote_online(now), .rssi = g_bridge.rssi,
        };
        hub_send(LIN_T_BRIDGE_STAT, &st, sizeof st);

        char json[160];
        snprintf(json, sizeof json,
                 "{\"online\":true,\"rssi\":%d,\"channel\":%u,\"hub\":%s,\"remote\":%s,\"uptime_s\":%lld}",
                 g_bridge.rssi, g_bridge.channel, hub_online(now) ? "true" : "false",
                 st.remote ? "true" : "false", now / 1000000);
        net_publish(TOPIC_STATUS, json, true);

        remote_send_beacon();
    }
}
