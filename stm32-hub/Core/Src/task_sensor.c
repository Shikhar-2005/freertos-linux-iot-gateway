/*
 * task_sensor.c - the highest-priority task: sample the gyroscope on a strict period.
 *
 * Key RTOS ideas shown here:
 *   - vTaskDelayUntil() gives a jitter-free fixed rate (vTaskDelay() would drift)
 *   - a queue hands samples to the UI without sharing memory
 *   - xQueueSend(..., 0) never blocks: if the UI falls behind we drop samples,
 *     we never delay the real-time task
 *   - task notifications as lightweight "events" (zero request)
 */
#include "main.h"
#include "stm32f429i_discovery_gyroscope.h"

#define BIAS_SAMPLES 200

static float bias[3];

static void measure_bias(void)
{
    float sum[3] = {0}, xyz[3];
    LOG("sensor: measuring gyro bias - keep the board still...\r\n");
    for (int i = 0; i < BIAS_SAMPLES; i++) {
        BSP_GYRO_GetXYZ(xyz);
        sum[0] += xyz[0]; sum[1] += xyz[1]; sum[2] += xyz[2];
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    for (int i = 0; i < 3; i++) bias[i] = sum[i] / BIAS_SAMPLES;
    LOG("sensor: bias = %d %d %d mdps\r\n", (int)bias[0], (int)bias[1], (int)bias[2]);
}

static int16_t clamp16(float v)
{
    if (v > 32767.f) return 32767;
    if (v < -32768.f) return -32768;
    return (int16_t)v;
}

void task_sensor(void *arg)
{
    (void)arg;

    uint8_t ok = (BSP_GYRO_Init() == GYRO_OK);
    uint8_t id = ok ? BSP_GYRO_ReadID() : 0;   /* the BSP has no driver selected if init failed */
    state_lock(); g_state.gyro_ok = ok; g_state.gyro_id = id; state_unlock();
    LOG("sensor: gyro init %s (WHO_AM_I = 0x%02X)\r\n", ok ? "OK" : "FAILED", id);

    if (ok) measure_bias();

    TickType_t last_wake = xTaskGetTickCount();
    float angle[3] = {0};

    for (;;) {
        state_lock();
        uint16_t hz = g_state.rate_hz;
        state_unlock();
        TickType_t period = pdMS_TO_TICKS(1000 / hz);
        if (period == 0) period = 1;

        /* sleep until exactly one period after the previous wake-up */
        vTaskDelayUntil(&last_wake, period);

        /* any requests for us? (non-blocking check) */
        uint32_t note = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &note, 0) == pdTRUE && (note & NOTIFY_SENSOR_ZERO)) {
            if (ok) measure_bias();
            angle[0] = angle[1] = angle[2] = 0;
            last_wake = xTaskGetTickCount();
        }

        float xyz[3] = {0};          /* milli-degrees per second */
        if (ok) BSP_GYRO_GetXYZ(xyz);

        float dps[3], dt = (float)period / (float)configTICK_RATE_HZ;
        for (int i = 0; i < 3; i++) {
            dps[i] = (xyz[i] - bias[i]) / 1000.0f;
            if (dps[i] > -0.5f && dps[i] < 0.5f) dps[i] = 0;  /* dead-band kills slow drift */
            angle[i] += dps[i] * dt;
            if (angle[i] > 180.f) angle[i] -= 360.f;
            if (angle[i] < -180.f) angle[i] += 360.f;
        }

        state_lock();
        g_state.gx = dps[0]; g_state.gy = dps[1]; g_state.gz = dps[2];
        g_state.ax = angle[0]; g_state.ay = angle[1]; g_state.az = angle[2];
        state_unlock();

        gyro_sample_t s = { clamp16(dps[0] * 10), clamp16(dps[1] * 10), clamp16(dps[2] * 10) };
        xQueueSend(q_samples, &s, 0);

        xEventGroupSetBits(eg_alive, ALIVE_SENSOR);
    }
}
