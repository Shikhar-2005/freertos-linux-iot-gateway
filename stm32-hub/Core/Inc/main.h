/*
 * main.h - shared declarations for the STM32F429 hub firmware.
 *
 * Task map (higher number = more urgent):
 *
 *   prio 5  sensor   - samples the gyro at rate_hz with vTaskDelayUntil()
 *   prio 4  comms_rx - parses frames arriving from the ESP32 bridge (UART5)
 *   prio 4  comms_tx - sends telemetry at 20 Hz + queued events (UART5)
 *   prio 3  button   - waits on a semaphore given by the button interrupt
 *   prio 2  ui       - draws the LCD, reads the touch screen
 *   prio 1  super    - CPU load, heartbeat LED, watchdog (only fed if every task is alive)
 */
#ifndef MAIN_H
#define MAIN_H

#include "stm32f4xx_hal.h"
#include "stm32f429i_discovery.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "stream_buffer.h"

#include "lin_proto.h"

/* ---------- task priorities ---------- */
#define PRIO_SENSOR   5
#define PRIO_COMMS    4
#define PRIO_BUTTON   3
#define PRIO_UI       2
#define PRIO_SUPER    1

/* ---------- liveness bits: each task sets its bit, the supervisor checks them ---------- */
#define ALIVE_SENSOR  (1u << 0)
#define ALIVE_TX      (1u << 1)
#define ALIVE_RX      (1u << 2)
#define ALIVE_UI      (1u << 3)
#define ALIVE_ALL     (ALIVE_SENSOR | ALIVE_TX | ALIVE_RX | ALIVE_UI)

/* ---------- task notification bits ---------- */
#define NOTIFY_SENSOR_ZERO  (1u << 0)   /* sensor: re-measure gyro bias      */
#define NOTIFY_UI_REDRAW    (1u << 0)   /* ui: mode changed, redraw screen   */

/* ---------- one gyro sample, sent from sensor task to ui task ---------- */
typedef struct {
    int16_t gx, gy, gz;  /* 0.1 deg/s */
} gyro_sample_t;

/* ---------- state shared between tasks; ALWAYS access with state_lock() held ---------- */
typedef struct {
    float     gx, gy, gz;      /* deg/s, bias removed      */
    float     ax, ay, az;      /* integrated angle, degrees */
    uint16_t  rate_hz;
    uint8_t   mode;
    uint8_t   led;             /* bit0 green, bit1 red     */
    uint8_t   green_manual;    /* 1 = a command took over the green LED */
    uint8_t   cpu_load;
    uint32_t  free_heap;
    uint32_t  min_free_heap;
    uint16_t  rx_frames, rx_errors;
    uint32_t  tx_frames;
    lin_bridge_stat_t bridge;
    TickType_t bridge_seen;    /* tick of the last bridge status frame */
    uint8_t   gyro_ok;
    uint8_t   gyro_id;
} app_state_t;

extern app_state_t g_state;
void state_lock(void);
void state_unlock(void);

/* ---------- RTOS objects (created in main.c) ---------- */
extern QueueHandle_t        q_samples;    /* sensor -> ui         */
extern QueueHandle_t        q_tx_frames;  /* anyone -> comms_tx   */
extern StreamBufferHandle_t sb_uart_rx;   /* UART5 ISR -> comms_rx */
extern SemaphoreHandle_t    sem_button;   /* EXTI0 ISR -> button  */
extern EventGroupHandle_t   eg_alive;     /* tasks -> supervisor  */
extern TaskHandle_t         h_sensor, h_ui, h_tx;

/* ---------- peripherals ---------- */
extern UART_HandleTypeDef huart5;   /* link to the ESP32 bridge (PC12 TX, PD2 RX) */
extern UART_HandleTypeDef huart1;   /* debug log on the ST-LINK virtual COM port  */

/* ---------- a queued outgoing frame ---------- */
typedef struct {
    uint8_t type;
    uint8_t len;
    uint8_t payload[LIN_MAX_PAYLOAD];
} tx_item_t;
BaseType_t comms_send(uint8_t type, const void *payload, uint8_t len);

/* ---------- actions that can come from the button, touch screen or bridge ---------- */
void app_set_mode(uint8_t mode);        /* LIN_MODE_NEXT = cycle */
void app_set_led(uint8_t led, uint8_t state);
void app_set_rate(uint16_t hz);
void app_zero_gyro(void);

/* ---------- tasks ---------- */
void task_sensor(void *arg);
void task_comms_tx(void *arg);
void task_comms_rx(void *arg);
void task_button(void *arg);
void task_ui(void *arg);
void ui_hw_init(void);   /* LCD + touch, call before the scheduler starts */
void task_supervisor(void *arg);

/* ---------- debug log over the ST-LINK virtual COM port (115200 8N1) ---------- */
void log_init(void);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) log_printf(__VA_ARGS__)

void Error_Handler(void);

#endif /* MAIN_H */
