/*
 * task_comms.c - the UART link to the ESP32 bridge.
 *
 *   comms_tx: every 50 ms builds a telemetry frame; in between it sends any
 *             frames other tasks queued with comms_send(). It starts each
 *             transmission with HAL_UART_Transmit_IT() and then SLEEPS until
 *             the TX-complete interrupt wakes it (no busy-waiting).
 *
 *   comms_rx: blocks on the stream buffer the UART5 ISR fills, feeds bytes to
 *             the frame parser in lin_proto.h and executes each command.
 */
#include "main.h"
#include <string.h>

#define TELEMETRY_PERIOD_MS 50   /* 20 Hz */
#define BRIDGE_TIMEOUT_MS   3000

BaseType_t comms_send(uint8_t type, const void *payload, uint8_t len)
{
    if (len > LIN_MAX_PAYLOAD) return pdFAIL;
    tx_item_t it = { .type = type, .len = len };
    if (len) memcpy(it.payload, payload, len);
    return xQueueSend(q_tx_frames, &it, 0);
}

static void uart_send_frame(uint8_t type, const void *payload, uint8_t len)
{
    static uint8_t buf[LIN_MAX_PAYLOAD + LIN_FRAME_OVERHEAD];  /* must stay valid during IT transfer */
    size_t n = lin_frame_build(buf, type, payload, len);

    ulTaskNotifyTake(pdTRUE, 0);                                /* clear any stale completion */
    if (HAL_UART_Transmit_IT(&huart5, buf, (uint16_t)n) == HAL_OK)
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));            /* sleep until TX complete */

    state_lock(); g_state.tx_frames++; state_unlock();
}

static int16_t to_tenths(float v)
{
    float t = v * 10.f;
    if (t > 32767.f) t = 32767.f;
    if (t < -32768.f) t = -32768.f;
    return (int16_t)t;
}

void task_comms_tx(void *arg)
{
    (void)arg;
    uint32_t seq = 0;
    TickType_t next = xTaskGetTickCount() + pdMS_TO_TICKS(TELEMETRY_PERIOD_MS);

    for (;;) {
        /* wait for a queued frame, but never past the next telemetry deadline */
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = (int32_t)(next - now) > 0 ? next - now : 0;
        tx_item_t it;
        if (xQueueReceive(q_tx_frames, &it, wait) == pdTRUE) {
            uart_send_frame(it.type, it.payload, it.len);
            continue;
        }

        next += pdMS_TO_TICKS(TELEMETRY_PERIOD_MS);

        lin_telemetry_t t;
        state_lock();
        t.seq = seq++;
        t.uptime_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        t.gx = to_tenths(g_state.gx); t.gy = to_tenths(g_state.gy); t.gz = to_tenths(g_state.gz);
        t.ax = to_tenths(g_state.ax); t.ay = to_tenths(g_state.ay); t.az = to_tenths(g_state.az);
        t.rate_hz = g_state.rate_hz;
        t.mode = g_state.mode;
        t.led = g_state.led;
        t.cpu_load = g_state.cpu_load;
        t.task_count = (uint8_t)uxTaskGetNumberOfTasks();
        t.free_heap = g_state.free_heap;
        t.rx_frames = g_state.rx_frames;
        t.rx_errors = g_state.rx_errors;
        state_unlock();

        uart_send_frame(LIN_T_TELEMETRY, &t, sizeof t);
        xEventGroupSetBits(eg_alive, ALIVE_TX);
    }
}

static void handle_frame(const lin_parser_t *p)
{
    switch (p->type) {
    case LIN_T_CMD_RATE:
        if (p->len == sizeof(lin_cmd_rate_t)) {
            lin_cmd_rate_t c; memcpy(&c, p->buf, sizeof c);
            app_set_rate(c.hz);
        }
        break;
    case LIN_T_CMD_LED:
        if (p->len == sizeof(lin_cmd_led_t)) {
            lin_cmd_led_t c; memcpy(&c, p->buf, sizeof c);
            app_set_led(c.led, c.state);
        }
        break;
    case LIN_T_CMD_MODE:
        if (p->len == sizeof(lin_cmd_mode_t)) app_set_mode(p->buf[0]);
        break;
    case LIN_T_CMD_ZERO:
        app_zero_gyro();
        break;
    case LIN_T_BRIDGE_STAT:
        if (p->len == sizeof(lin_bridge_stat_t)) {
            state_lock();
            memcpy(&g_state.bridge, p->buf, sizeof g_state.bridge);
            g_state.bridge_seen = xTaskGetTickCount();
            state_unlock();
        }
        break;
    default:
        LOG("comms: unknown frame type 0x%02X\r\n", p->type);
    }
}

void task_comms_rx(void *arg)
{
    (void)arg;
    static lin_parser_t parser;
    uint8_t chunk[32];

    for (;;) {
        /* wake on data, or every 500 ms so the supervisor still sees us alive */
        size_t n = xStreamBufferReceive(sb_uart_rx, chunk, sizeof chunk, pdMS_TO_TICKS(500));
        for (size_t i = 0; i < n; i++) {
            if (lin_parser_feed(&parser, chunk[i])) handle_frame(&parser);
        }

        state_lock();
        g_state.rx_frames = (uint16_t)parser.good;
        g_state.rx_errors = (uint16_t)parser.bad;
        if (g_state.bridge_seen && (xTaskGetTickCount() - g_state.bridge_seen) > pdMS_TO_TICKS(BRIDGE_TIMEOUT_MS))
            memset(&g_state.bridge, 0, sizeof g_state.bridge);   /* bridge went quiet */
        state_unlock();

        xEventGroupSetBits(eg_alive, ALIVE_RX);
    }
}
