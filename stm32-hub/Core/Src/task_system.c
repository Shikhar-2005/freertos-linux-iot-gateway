/*
 * task_system.c - button task and supervisor task.
 *
 * button:     the EXTI0 interrupt gives a binary semaphore; this task takes it,
 *             debounces, changes the screen and reports the event upstream.
 *
 * supervisor: lowest priority. Once a second it
 *               - computes CPU load from the idle task's run time
 *               - checks every important task set its "alive" bit
 *               - feeds the independent watchdog ONLY if they all did
 *             so a hung task resets the board instead of freezing it.
 *             It also blinks the green heartbeat LED.
 */
#include "main.h"

static IWDG_HandleTypeDef hiwdg;

void task_button(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(sem_button, portMAX_DELAY);       /* sleep until pressed */

        vTaskDelay(pdMS_TO_TICKS(30));                  /* debounce */
        if (BSP_PB_GetState(BUTTON_KEY) != GPIO_PIN_SET) continue;

        app_set_mode(LIN_MODE_NEXT);
        lin_event_t ev = { LIN_EV_BUTTON, 1 };
        comms_send(LIN_T_EVENT, &ev, sizeof ev);

        while (BSP_PB_GetState(BUTTON_KEY) == GPIO_PIN_SET) vTaskDelay(pdMS_TO_TICKS(10));
        xSemaphoreTake(sem_button, 0);                  /* discard bounces from the release */
    }
}

static void watchdog_start(void)
{
    __HAL_DBGMCU_FREEZE_IWDG();                         /* don't reset while halted in the debugger */
    hiwdg.Instance = IWDG;
    hiwdg.Init.Prescaler = IWDG_PRESCALER_64;           /* 32 kHz LSI / 64 = 500 Hz */
    hiwdg.Init.Reload = 1500;                           /* 1500 / 500 Hz = 3 s timeout */
    HAL_IWDG_Init(&hiwdg);
}

void task_supervisor(void *arg)
{
    (void)arg;
    uint32_t last_idle = ulTaskGetIdleRunTimeCounter();
    uint32_t last_total = portGET_RUN_TIME_COUNTER_VALUE();
    uint8_t  missed = 0;

    if (__HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST)) {
        LOG("super: *** last reset was caused by the WATCHDOG ***\r\n");
        __HAL_RCC_CLEAR_RESET_FLAGS();
    }

    vTaskDelay(pdMS_TO_TICKS(1500));                    /* let the gyro calibrate first */
    watchdog_start();
    xEventGroupClearBits(eg_alive, ALIVE_ALL);

    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(500));

        /* heartbeat */
        state_lock();
        uint8_t manual = g_state.green_manual;
        if (!manual) g_state.led ^= 1;
        uint8_t led = g_state.led;
        state_unlock();
        if (!manual) { if (led & 1) BSP_LED_On(LED3); else BSP_LED_Off(LED3); }

        /* every 2nd pass (1 s): CPU load + watchdog */
        static uint8_t half;
        if (++half & 1) continue;

        uint32_t idle = ulTaskGetIdleRunTimeCounter();
        uint32_t total = portGET_RUN_TIME_COUNTER_VALUE();
        uint32_t d_idle = idle - last_idle, d_total = total - last_total;
        last_idle = idle; last_total = total;
        uint8_t load = d_total ? (uint8_t)(100u - (d_idle * 100u) / d_total) : 0;

        state_lock();
        g_state.cpu_load = load;
        g_state.free_heap = xPortGetFreeHeapSize();
        g_state.min_free_heap = xPortGetMinimumEverFreeHeapSize();
        state_unlock();

        EventBits_t alive = xEventGroupClearBits(eg_alive, ALIVE_ALL);  /* returns bits before clearing */
        if ((alive & ALIVE_ALL) == ALIVE_ALL) {
            HAL_IWDG_Refresh(&hiwdg);
            missed = 0;
        } else {
            missed++;
            LOG("super: tasks not alive: %s%s%s%s (miss %u)\r\n",
                (alive & ALIVE_SENSOR) ? "" : "sensor ",
                (alive & ALIVE_TX) ? "" : "comms_tx ",
                (alive & ALIVE_RX) ? "" : "comms_rx ",
                (alive & ALIVE_UI) ? "" : "ui ", missed);
            /* not refreshing: the IWDG will reset the board after ~3 s */
        }
    }
}
