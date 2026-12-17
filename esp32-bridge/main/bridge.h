/*
 * bridge.h - ESP32 #1, the bridge between the STM32 hub and the Linux gateway.
 *
 *   STM32 --UART2--> hub_link.c --> net.c --MQTT/Wi-Fi--> Linux gateway
 *   STM32 <--UART2-- hub_link.c <-- net.c <--MQTT/Wi-Fi-- Linux gateway
 *   ESP32 remote --ESP-NOW--> remote_link.c --> hub_link.c (as a command)
 *
 * ESP-IDF is built on FreeRTOS, so everything here is ordinary FreeRTOS
 * tasks, queues and mutexes - the same ideas as on the STM32, but the
 * ESP32 has TWO cores, so we pin tasks to a core with xTaskCreatePinnedToCore().
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lin_proto.h"

/* ---- MQTT topics (see protocol/PROTOCOL.md) ---- */
#define TOPIC_TELEMETRY  "lin/hub/telemetry"
#define TOPIC_HUB_EVENT  "lin/hub/event"
#define TOPIC_REMOTE     "lin/remote/event"
#define TOPIC_STATUS     "lin/bridge/status"
#define TOPIC_CMD        "lin/cmd"

/* shared status, written by one module and read by others (single writer each) */
typedef struct {
    volatile bool    wifi;
    volatile bool    mqtt;
    volatile int8_t  rssi;
    volatile uint8_t channel;
    volatile int64_t remote_seen_us;   /* last packet from the remote */
    volatile int64_t hub_seen_us;      /* last frame from the STM32   */
    volatile uint8_t hub_mode, hub_led;
} bridge_status_t;

extern bridge_status_t g_bridge;

static inline bool remote_online(int64_t now_us) { return g_bridge.remote_seen_us && now_us - g_bridge.remote_seen_us < 4000000; }
static inline bool hub_online(int64_t now_us)    { return g_bridge.hub_seen_us && now_us - g_bridge.hub_seen_us < 2000000; }

/* hub_link.c - UART to the STM32 */
void hub_link_start(void);
void hub_send(uint8_t type, const void *payload, uint8_t len);

/* net.c - Wi-Fi + MQTT */
void net_start(void);
void net_publish(const char *topic, const char *json, bool retain);

/* remote_link.c - ESP-NOW */
void remote_link_start(void);
void remote_send_beacon(void);
