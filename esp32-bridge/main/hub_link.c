/*
 * hub_link.c - UART2 link to the STM32 hub.
 *
 * A reader task (pinned to core 1) parses frames with the same lin_proto.h
 * parser the STM32 uses, then turns them into JSON for MQTT.
 * Writes are protected by a mutex because three different tasks send
 * commands to the hub (MQTT, ESP-NOW remote, status timer).
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "bridge.h"

#define HUB_UART UART_NUM_2
#define PUBLISH_PERIOD_US 100000   /* publish telemetry at most 10x per second */

static const char *TAG = "hub";
static SemaphoreHandle_t tx_mutex;

void hub_send(uint8_t type, const void *payload, uint8_t len)
{
    uint8_t buf[LIN_MAX_PAYLOAD + LIN_FRAME_OVERHEAD];
    size_t n = lin_frame_build(buf, type, payload, len);
    xSemaphoreTake(tx_mutex, portMAX_DELAY);
    uart_write_bytes(HUB_UART, buf, n);
    xSemaphoreGive(tx_mutex);
}

static void publish_telemetry(const lin_telemetry_t *t)
{
    char json[320];
    snprintf(json, sizeof json,
             "{\"seq\":%lu,\"uptime_ms\":%lu,"
             "\"gx\":%.1f,\"gy\":%.1f,\"gz\":%.1f,"
             "\"ax\":%.1f,\"ay\":%.1f,\"az\":%.1f,"
             "\"rate_hz\":%u,\"mode\":%u,\"led\":%u,\"cpu\":%u,\"tasks\":%u,"
             "\"heap\":%lu,\"rx_frames\":%u,\"rx_errors\":%u}",
             (unsigned long)t->seq, (unsigned long)t->uptime_ms,
             t->gx / 10.0, t->gy / 10.0, t->gz / 10.0,
             t->ax / 10.0, t->ay / 10.0, t->az / 10.0,
             t->rate_hz, t->mode, t->led, t->cpu_load, t->task_count,
             (unsigned long)t->free_heap, t->rx_frames, t->rx_errors);
    net_publish(TOPIC_TELEMETRY, json, false);
}

static void handle_frame(const lin_parser_t *p)
{
    int64_t now = esp_timer_get_time();
    g_bridge.hub_seen_us = now;

    if (p->type == LIN_T_TELEMETRY && p->len == sizeof(lin_telemetry_t)) {
        static int64_t last_pub;
        lin_telemetry_t t;
        memcpy(&t, p->buf, sizeof t);
        g_bridge.hub_mode = t.mode;
        g_bridge.hub_led = t.led;
        if (now - last_pub >= PUBLISH_PERIOD_US) {
            last_pub = now;
            publish_telemetry(&t);
        }
    } else if (p->type == LIN_T_EVENT && p->len == sizeof(lin_event_t)) {
        static const char *names[] = { "?", "button", "touch", "boot" };
        const char *kind = p->buf[0] < 4 ? names[p->buf[0]] : "?";
        char json[64];
        snprintf(json, sizeof json, "{\"kind\":\"%s\",\"value\":%u}", kind, p->buf[1]);
        ESP_LOGI(TAG, "hub event: %s", kind);
        net_publish(TOPIC_HUB_EVENT, json, false);
    } else {
        ESP_LOGW(TAG, "unexpected frame type 0x%02x len %u", p->type, p->len);
    }
}

static void hub_rx_task(void *arg)
{
    static lin_parser_t parser;
    uint8_t buf[128];
    for (;;) {
        int n = uart_read_bytes(HUB_UART, buf, sizeof buf, pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++)
            if (lin_parser_feed(&parser, buf[i])) handle_frame(&parser);

        static uint32_t last_bad;
        if (parser.bad != last_bad) {
            ESP_LOGW(TAG, "%lu bad frames so far (check wiring / GND)", (unsigned long)parser.bad);
            last_bad = parser.bad;
        }
    }
}

void hub_link_start(void)
{
    tx_mutex = xSemaphoreCreateMutex();

    const uart_config_t cfg = {
        .baud_rate = LIN_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(HUB_UART, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(HUB_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(HUB_UART, CONFIG_LIN_UART_TX_GPIO, CONFIG_LIN_UART_RX_GPIO,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    /* core 1: keep UART parsing away from the Wi-Fi stack, which lives on core 0 */
    xTaskCreatePinnedToCore(hub_rx_task, "hub_rx", 4096, NULL, 10, NULL, 1);
    ESP_LOGI(TAG, "UART2 up: TX=GPIO%d RX=GPIO%d @ %u baud",
             CONFIG_LIN_UART_TX_GPIO, CONFIG_LIN_UART_RX_GPIO, (unsigned)LIN_UART_BAUD);
}
