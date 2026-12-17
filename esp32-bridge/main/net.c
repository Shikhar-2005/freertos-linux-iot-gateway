/*
 * net.c - Wi-Fi station + MQTT client.
 *
 * Commands arrive on topic "lin/cmd" as JSON, e.g.
 *   {"cmd":"rate","value":100}
 *   {"cmd":"led","led":1,"state":"toggle"}      state: "on" | "off" | "toggle"
 *   {"cmd":"mode","value":"next"}               value: 0..2 or "next"
 *   {"cmd":"zero"}
 * and are turned into binary frames for the STM32.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "sdkconfig.h"
#include "bridge.h"

static const char *TAG = "net";
static esp_mqtt_client_handle_t mqtt;

void net_publish(const char *topic, const char *json, bool retain)
{
    if (mqtt && g_bridge.mqtt)
        esp_mqtt_client_publish(mqtt, topic, json, 0, 0, retain);
}

/* ---------------- commands from Linux ---------------- */
static void handle_command(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (!root) { ESP_LOGW(TAG, "bad JSON on %s", TOPIC_CMD); return; }

    const cJSON *cmd = cJSON_GetObjectItem(root, "cmd");
    const cJSON *val = cJSON_GetObjectItem(root, "value");
    if (!cJSON_IsString(cmd)) goto out;
    ESP_LOGI(TAG, "command: %.*s", len, data);

    if (!strcmp(cmd->valuestring, "rate") && cJSON_IsNumber(val)) {
        lin_cmd_rate_t c = { .hz = (uint16_t)val->valueint };
        hub_send(LIN_T_CMD_RATE, &c, sizeof c);
    } else if (!strcmp(cmd->valuestring, "led")) {
        const cJSON *led = cJSON_GetObjectItem(root, "led");
        const cJSON *st = cJSON_GetObjectItem(root, "state");
        lin_cmd_led_t c = { .led = cJSON_IsNumber(led) ? (uint8_t)led->valueint : 1, .state = LIN_LED_TOGGLE };
        if (cJSON_IsString(st)) {
            if (!strcmp(st->valuestring, "on")) c.state = LIN_LED_ON;
            else if (!strcmp(st->valuestring, "off")) c.state = LIN_LED_OFF;
        } else if (cJSON_IsNumber(st)) c.state = (uint8_t)st->valueint;
        hub_send(LIN_T_CMD_LED, &c, sizeof c);
    } else if (!strcmp(cmd->valuestring, "mode")) {
        lin_cmd_mode_t c = { .mode = cJSON_IsNumber(val) ? (uint8_t)val->valueint : LIN_MODE_NEXT };
        hub_send(LIN_T_CMD_MODE, &c, sizeof c);
    } else if (!strcmp(cmd->valuestring, "zero")) {
        hub_send(LIN_T_CMD_ZERO, NULL, 0);
    } else {
        ESP_LOGW(TAG, "unknown command '%s'", cmd->valuestring);
    }
out:
    cJSON_Delete(root);
}

static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected to %s", CONFIG_LIN_MQTT_URI);
        g_bridge.mqtt = true;
        esp_mqtt_client_subscribe(mqtt, TOPIC_CMD, 1);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected (is the Linux gateway running?)");
        g_bridge.mqtt = false;
        break;
    case MQTT_EVENT_DATA:
        if (e->topic_len == (int)strlen(TOPIC_CMD) && !strncmp(e->topic, TOPIC_CMD, e->topic_len))
            handle_command(e->data, e->data_len);
        break;
    default:
        break;
    }
}

static void start_mqtt(void)
{
    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = CONFIG_LIN_MQTT_URI,
        .session.keepalive = 10,
        /* "last will": the broker publishes this for us if we vanish */
        .session.last_will = { .topic = TOPIC_STATUS, .msg = "{\"online\":false}", .qos = 1, .retain = 1 },
        .network.reconnect_timeout_ms = 3000,
    };
    mqtt = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, mqtt_event, NULL);
    esp_mqtt_client_start(mqtt);
}

/* ---------------- Wi-Fi ---------------- */
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason %d), retrying...", d->reason);
        g_bridge.wifi = false;
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&e->ip_info.ip));
        g_bridge.wifi = true;
        uint8_t ch; wifi_second_chan_t sc;
        esp_wifi_get_channel(&ch, &sc);
        g_bridge.channel = ch;
        if (!mqtt) start_mqtt();
    }
}

void net_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));

    wifi_config_t wc = { 0 };
    strlcpy((char *)wc.sta.ssid, CONFIG_LIN_WIFI_SSID, sizeof wc.sta.ssid);
    strlcpy((char *)wc.sta.password, CONFIG_LIN_WIFI_PASSWORD, sizeof wc.sta.password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* ESP-NOW only hears packets while the radio is awake: turn off modem sleep */
    esp_wifi_set_ps(WIFI_PS_NONE);

    g_bridge.channel = 1;
    ESP_LOGI(TAG, "connecting to Wi-Fi '%s'...", CONFIG_LIN_WIFI_SSID);
}
