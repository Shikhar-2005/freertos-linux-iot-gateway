/*
 * remote_main.c - ESP32 #2, a wireless touch remote.
 *
 * Inputs (no extra parts needed - a bare jumper wire on a touch pin works as a button):
 *   GPIO4  (touch T0)  -> next screen on the STM32
 *   GPIO27 (touch T7)  -> toggle the STM32's red LED
 *   GPIO14 (touch T6)  -> zero the gyro angles
 *   GPIO0  (BOOT key)  -> next screen  (works with nothing connected at all)
 *
 * Tasks (all plain FreeRTOS):
 *   input_task  - polls the touch pads + BOOT button every 20 ms, debounces,
 *                 and puts actions in a queue
 *   link_task   - finds the bridge (channel hopping), then sends queued actions
 *                 and a heartbeat over ESP-NOW
 *   app_main    - drives the status LED
 *
 * Status LED: fast blink = searching for the bridge, solid = linked,
 *             short off-flash = packet sent.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "driver/touch_pad.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "lin_proto.h"

static const char *TAG = "remote";

#define BOOT_GPIO        0
#define BEACON_TIMEOUT_US 4000000
#define LISTEN_MS        350       /* time spent on each channel while searching */

typedef struct { touch_pad_t pad; int gpio; uint8_t action; } pad_map_t;
static const pad_map_t PADS[] = {
    { TOUCH_PAD_NUM0, 4,  LIN_REMOTE_NEXT_MODE },
    { TOUCH_PAD_NUM7, 27, LIN_REMOTE_TOGGLE_LED },
    { TOUCH_PAD_NUM6, 14, LIN_REMOTE_ZERO },
};
#define NPADS (sizeof PADS / sizeof PADS[0])

typedef struct { uint8_t action, pad; } action_t;

static QueueHandle_t      q_actions;
static EventGroupHandle_t eg;
#define EV_BEACON BIT0

static uint8_t          bridge_mac[6];
static uint8_t          bridge_channel;
static volatile int64_t beacon_seen_us;
static volatile bool    linked;
static volatile int64_t flash_until_us;

/* ---------------- ESP-NOW receive: runs in the Wi-Fi task, keep it short ---------------- */
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len != sizeof(lin_espnow_beacon_t)) return;
    lin_espnow_beacon_t b;
    memcpy(&b, data, sizeof b);
    if (b.magic != LIN_ESPNOW_BEACON_MAGIC) return;
    memcpy(bridge_mac, info->src_addr, 6);
    bridge_channel = b.channel;
    beacon_seen_us = esp_timer_get_time();
    xEventGroupSetBits(eg, EV_BEACON);
}

static void send_action(uint8_t action, uint8_t pad)
{
    static uint16_t seq;
    lin_espnow_remote_t pkt = { .magic = LIN_ESPNOW_REMOTE_MAGIC, .seq = ++seq, .action = action, .pad = pad };
    /* send twice: ESP-NOW is "fire and forget"; the bridge ignores the duplicate seq */
    int repeats = action == LIN_REMOTE_HEARTBEAT ? 1 : 2;
    for (int i = 0; i < repeats; i++) {
        esp_now_send(bridge_mac, (const uint8_t *)&pkt, sizeof pkt);
        if (i + 1 < repeats) vTaskDelay(pdMS_TO_TICKS(15));
    }
    if (action != LIN_REMOTE_HEARTBEAT) flash_until_us = esp_timer_get_time() + 120000;
}

/* ---------------- find the bridge, then serve ---------------- */
static void link_task(void *arg)
{
    for (;;) {
        /* 1. search: hop channels 1..13 listening for a beacon */
        linked = false;
        ESP_LOGI(TAG, "searching for the bridge...");
        uint8_t ch = 1;
        for (;;) {
            esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
            xEventGroupClearBits(eg, EV_BEACON);
            if (xEventGroupWaitBits(eg, EV_BEACON, pdTRUE, pdFALSE, pdMS_TO_TICKS(LISTEN_MS)) & EV_BEACON) break;
            ch = ch % 13 + 1;
        }

        /* 2. lock on: stay on the bridge's channel and register it as a peer */
        esp_wifi_set_channel(bridge_channel, WIFI_SECOND_CHAN_NONE);
        esp_now_peer_info_t peer = { .channel = 0, .ifidx = WIFI_IF_STA, .encrypt = false };
        memcpy(peer.peer_addr, bridge_mac, 6);
        if (!esp_now_is_peer_exist(bridge_mac)) esp_now_add_peer(&peer);
        linked = true;
        ESP_LOGI(TAG, "linked to bridge " MACSTR " on channel %u", MAC2STR(bridge_mac), bridge_channel);

        /* 3. serve: forward actions, heartbeat every second, drop back to search if beacons stop */
        int64_t last_hb = 0;
        while (esp_timer_get_time() - beacon_seen_us < BEACON_TIMEOUT_US) {
            action_t a;
            if (xQueueReceive(q_actions, &a, pdMS_TO_TICKS(100)) == pdTRUE) {
                ESP_LOGI(TAG, "send action %u (pad GPIO%u)", a.action, a.pad);
                send_action(a.action, a.pad);
            }
            if (esp_timer_get_time() - last_hb > 1000000) {
                last_hb = esp_timer_get_time();
                send_action(LIN_REMOTE_HEARTBEAT, 0);
            }
        }
        ESP_LOGW(TAG, "lost the bridge");
        esp_now_del_peer(bridge_mac);
        xQueueReset(q_actions);
    }
}

/* ---------------- touch pads + BOOT button ---------------- */
static void input_task(void *arg)
{
    uint16_t base[NPADS], thresh[NPADS];
    bool was[NPADS + 1] = { 0 };

    /* calibrate: whatever the pads read now is "untouched" */
    vTaskDelay(pdMS_TO_TICKS(300));
    for (int i = 0; i < NPADS; i++) {
        touch_pad_read_filtered(PADS[i].pad, &base[i]);
        thresh[i] = (uint16_t)(base[i] * CONFIG_LIN_TOUCH_THRESHOLD_PERCENT / 100);
        ESP_LOGI(TAG, "pad GPIO%d baseline %u, threshold %u", PADS[i].gpio, base[i], thresh[i]);
    }

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        for (int i = 0; i <= NPADS; i++) {
            bool now;
            uint8_t action, gpio;
            if (i < NPADS) {
                uint16_t v = 0;
                touch_pad_read_filtered(PADS[i].pad, &v);
                now = v && v < thresh[i];
                action = PADS[i].action; gpio = (uint8_t)PADS[i].gpio;
            } else {
                now = gpio_get_level(BOOT_GPIO) == 0;     /* BOOT button is active-low */
                action = LIN_REMOTE_NEXT_MODE; gpio = BOOT_GPIO;
            }
            if (now && !was[i]) {                         /* press edge */
                action_t a = { action, gpio };
                if (linked) xQueueSend(q_actions, &a, 0);
                else ESP_LOGW(TAG, "not linked yet - press ignored");
            }
            was[i] = now;
        }
    }
}

static void touch_init(void)
{
    ESP_ERROR_CHECK(touch_pad_init());
    touch_pad_set_fsm_mode(TOUCH_FSM_MODE_TIMER);
    touch_pad_set_voltage(TOUCH_HVOLT_2V7, TOUCH_LVOLT_0V5, TOUCH_HVOLT_ATTEN_1V);
    for (int i = 0; i < NPADS; i++) touch_pad_config(PADS[i].pad, 0);
    touch_pad_filter_start(10);                           /* 10 ms IIR filter */

    gpio_config_t io = { .pin_bit_mask = 1ULL << BOOT_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = 1 };
    gpio_config(&io);
}

static void radio_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));    /* radio on, but never joins a network */
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_recv));
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    gpio_reset_pin(CONFIG_LIN_STATUS_LED_GPIO);
    gpio_set_direction(CONFIG_LIN_STATUS_LED_GPIO, GPIO_MODE_OUTPUT);

    q_actions = xQueueCreate(8, sizeof(action_t));
    eg = xEventGroupCreate();

    radio_init();
    touch_init();

    xTaskCreatePinnedToCore(link_task, "link", 4096, NULL, 6, NULL, 0);
    xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, 5, NULL, 1);

    bool blink = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        blink = !blink;
        int level = linked ? 1 : blink;
        if (esp_timer_get_time() < flash_until_us) level = 0;
        gpio_set_level(CONFIG_LIN_STATUS_LED_GPIO, level);
    }
}
