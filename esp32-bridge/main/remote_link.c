/*
 * remote_link.c - ESP-NOW link to ESP32 #2 (the touch remote).
 *
 * ESP-NOW sends small packets straight between ESP32s, no router involved.
 * Catch: both radios must be on the same Wi-Fi channel, and the bridge's
 * channel is chosen by your router. So once a second the bridge broadcasts
 * a "beacon" saying which channel it is on; the remote hops through the
 * channels until it hears one, then stays there.
 *
 * The receive callback runs inside the Wi-Fi task, so it only copies the
 * packet into a queue; a normal task does the work (same pattern as an ISR).
 */
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "bridge.h"

static const char *TAG = "remote";
static const uint8_t BROADCAST[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static QueueHandle_t q_remote;

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len != sizeof(lin_espnow_remote_t)) return;
    lin_espnow_remote_t pkt;
    memcpy(&pkt, data, sizeof pkt);
    if (pkt.magic != LIN_ESPNOW_REMOTE_MAGIC) return;
    xQueueSend(q_remote, &pkt, 0);
}

void remote_send_beacon(void)
{
    lin_espnow_beacon_t b = {
        .magic = LIN_ESPNOW_BEACON_MAGIC,
        .channel = g_bridge.channel,
        .mqtt = g_bridge.mqtt,
        .hub_mode = g_bridge.hub_mode,
        .hub_led = g_bridge.hub_led,
    };
    esp_now_send(BROADCAST, (const uint8_t *)&b, sizeof b);
}

static void remote_task(void *arg)
{
    static const char *names[] = { "heartbeat", "next_mode", "toggle_led", "zero" };
    lin_espnow_remote_t pkt;
    uint16_t last_seq = 0xFFFF;

    for (;;) {
        if (xQueueReceive(q_remote, &pkt, portMAX_DELAY) != pdTRUE) continue;
        bool was_online = remote_online(esp_timer_get_time());
        g_bridge.remote_seen_us = esp_timer_get_time();
        if (!was_online) ESP_LOGI(TAG, "remote connected");

        if (pkt.action == LIN_REMOTE_HEARTBEAT || pkt.seq == last_seq) continue;  /* ignore repeats */
        last_seq = pkt.seq;

        switch (pkt.action) {
        case LIN_REMOTE_NEXT_MODE: { lin_cmd_mode_t c = { LIN_MODE_NEXT }; hub_send(LIN_T_CMD_MODE, &c, sizeof c); break; }
        case LIN_REMOTE_TOGGLE_LED: { lin_cmd_led_t c = { 1, LIN_LED_TOGGLE }; hub_send(LIN_T_CMD_LED, &c, sizeof c); break; }
        case LIN_REMOTE_ZERO: hub_send(LIN_T_CMD_ZERO, NULL, 0); break;
        default: continue;
        }

        const char *name = pkt.action < 4 ? names[pkt.action] : "?";
        ESP_LOGI(TAG, "remote: %s (pad %u)", name, pkt.pad);
        char json[80];
        snprintf(json, sizeof json, "{\"action\":\"%s\",\"pad\":%u,\"seq\":%u}", name, pkt.pad, pkt.seq);
        net_publish(TOPIC_REMOTE, json, false);
    }
}

void remote_link_start(void)
{
    q_remote = xQueueCreate(16, sizeof(lin_espnow_remote_t));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_recv));

    esp_now_peer_info_t peer = { .channel = 0, .ifidx = WIFI_IF_STA, .encrypt = false };
    memcpy(peer.peer_addr, BROADCAST, 6);
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    xTaskCreatePinnedToCore(remote_task, "remote", 4096, NULL, 9, NULL, 1);

    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    ESP_LOGI(TAG, "ESP-NOW ready, bridge MAC " MACSTR, MAC2STR(mac));
}
