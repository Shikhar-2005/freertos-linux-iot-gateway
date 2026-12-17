/*
 * main.c - hardware bring-up, RTOS object creation, and shared helpers.
 *
 * Boot sequence:
 *   1. HAL_Init + 180 MHz clock
 *   2. LEDs, button (interrupt), debug UART, link UART
 *   3. create queues / semaphores / event group / stream buffer
 *   4. create tasks
 *   5. vTaskStartScheduler()  -- never returns
 */
#include "main.h"
#include <string.h>

/* ---------------- globals ---------------- */
app_state_t          g_state;
QueueHandle_t        q_samples;
QueueHandle_t        q_tx_frames;
StreamBufferHandle_t sb_uart_rx;
SemaphoreHandle_t    sem_button;
EventGroupHandle_t   eg_alive;
TaskHandle_t         h_sensor, h_ui, h_tx;

UART_HandleTypeDef huart5;
UART_HandleTypeDef huart1;

static SemaphoreHandle_t mtx_state;
static TIM_HandleTypeDef htim2;

static void SystemClock_Config(void);
static void uart_link_init(void);
static void create_task(TaskFunction_t fn, const char *name, uint16_t stack_words, UBaseType_t prio, TaskHandle_t *out);

int main(void)
{
    HAL_Init();
    SystemClock_Config();

    BSP_LED_Init(LED3);                       /* green, PG13 */
    BSP_LED_Init(LED4);                       /* red,   PG14 */
    BSP_PB_Init(BUTTON_KEY, BUTTON_MODE_EXTI);/* blue user button, PA0 -> EXTI0 */

    /* LCD + touch first. Two reasons:
     *  1. the LCD shares SPI5 with the gyro, so init it before any task can use the bus;
     *  2. it calls HAL_Delay(). Once ANY FreeRTOS object exists (even the log mutex),
     *     FreeRTOS masks interrupts until the scheduler starts, which would stop the
     *     SysTick and make HAL_Delay() hang forever. So: all HAL_Delay() users first. */
    ui_hw_init();

    log_init();            /* creates the first RTOS object - no HAL_Delay() after this */
    LOG("\r\n=== LIN hub booting (SystemCoreClock = %lu Hz) ===\r\n", SystemCoreClock);

    uart_link_init();

    /* default state */
    memset(&g_state, 0, sizeof g_state);
    g_state.rate_hz = 50;
    g_state.mode = LIN_MODE_GRAPH;

    /* RTOS objects. Creating them before any task means no task can see a NULL handle. */
    mtx_state   = xSemaphoreCreateMutex();
    q_samples   = xQueueCreate(64, sizeof(gyro_sample_t));
    q_tx_frames = xQueueCreate(8, sizeof(tx_item_t));
    sb_uart_rx  = xStreamBufferCreate(256, 1);
    sem_button  = xSemaphoreCreateBinary();
    eg_alive    = xEventGroupCreate();
    configASSERT(mtx_state && q_samples && q_tx_frames && sb_uart_rx && sem_button && eg_alive);

    /* name them so a debugger's RTOS view can show them */
    vQueueAddToRegistry(q_samples, "samples");
    vQueueAddToRegistry(q_tx_frames, "tx_frames");
    vQueueAddToRegistry(mtx_state, "state_mtx");

    create_task(task_sensor,     "sensor",   512,  PRIO_SENSOR, &h_sensor);
    create_task(task_comms_rx,   "comms_rx", 384,  PRIO_COMMS,  NULL);
    create_task(task_comms_tx,   "comms_tx", 384,  PRIO_COMMS,  &h_tx);
    create_task(task_button,     "button",   256,  PRIO_BUTTON, NULL);
    create_task(task_ui,         "ui",       1024, PRIO_UI,     &h_ui);
    create_task(task_supervisor, "super",    384,  PRIO_SUPER,  NULL);

    /* tell the gateway we (re)booted */
    lin_event_t ev = { LIN_EV_BOOT, 0 };
    comms_send(LIN_T_EVENT, &ev, sizeof ev);

    LOG("starting scheduler, heap free = %u bytes\r\n", (unsigned)xPortGetFreeHeapSize());
    vTaskStartScheduler();

    /* only reached if there was not enough heap for the idle/timer task */
    Error_Handler();
}

static void create_task(TaskFunction_t fn, const char *name, uint16_t stack_words, UBaseType_t prio, TaskHandle_t *out)
{
    BaseType_t ok = xTaskCreate(fn, name, stack_words, NULL, prio, out);
    configASSERT(ok == pdPASS);
}

/* ---------------- shared state ---------------- */
void state_lock(void)   { xSemaphoreTake(mtx_state, portMAX_DELAY); }
void state_unlock(void) { xSemaphoreGive(mtx_state); }

/* ---------------- actions ---------------- */
void app_set_mode(uint8_t mode)
{
    state_lock();
    if (mode == LIN_MODE_NEXT) mode = (uint8_t)((g_state.mode + 1) % LIN_MODE_COUNT);
    if (mode < LIN_MODE_COUNT) g_state.mode = mode;
    state_unlock();
    if (h_ui) xTaskNotify(h_ui, NOTIFY_UI_REDRAW, eSetBits);
    LOG("mode -> %u\r\n", mode);
}

void app_set_led(uint8_t led, uint8_t st)
{
    if (led > 1) return;
    uint8_t bit = (uint8_t)(1u << led);
    state_lock();
    if (led == 0) g_state.green_manual = 1;     /* stop the heartbeat taking it back */
    if (st == LIN_LED_TOGGLE) g_state.led ^= bit;
    else if (st == LIN_LED_ON) g_state.led |= bit;
    else g_state.led &= (uint8_t)~bit;
    uint8_t now = g_state.led;
    state_unlock();
    if (led == 0) { if (now & 1) BSP_LED_On(LED3); else BSP_LED_Off(LED3); }
    else          { if (now & 2) BSP_LED_On(LED4); else BSP_LED_Off(LED4); }
    LOG("led%u -> %u\r\n", led, (now >> led) & 1);
}

void app_set_rate(uint16_t hz)
{
    if (hz < LIN_RATE_MIN) hz = LIN_RATE_MIN;
    if (hz > LIN_RATE_MAX) hz = LIN_RATE_MAX;
    state_lock();
    g_state.rate_hz = hz;
    state_unlock();
    LOG("rate -> %u Hz\r\n", hz);
}

void app_zero_gyro(void)
{
    if (h_sensor) xTaskNotify(h_sensor, NOTIFY_SENSOR_ZERO, eSetBits);
}

/* ---------------- UART5 <-> ESP32 bridge ----------------
 * PC12 = UART5_TX  -> ESP32 GPIO16 (RX2)
 * PD2  = UART5_RX  <- ESP32 GPIO17 (TX2)
 * Both pins are unused by the LCD, SDRAM, gyro and touch screen on this board. */
static void uart_link_init(void)
{
    __HAL_RCC_UART5_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();

    GPIO_InitTypeDef g = {0};
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF8_UART5;
    g.Pin = GPIO_PIN_12; HAL_GPIO_Init(GPIOC, &g);
    g.Pin = GPIO_PIN_2;  HAL_GPIO_Init(GPIOD, &g);

    huart5.Instance = UART5;
    huart5.Init.BaudRate = LIN_UART_BAUD;
    huart5.Init.WordLength = UART_WORDLENGTH_8B;
    huart5.Init.StopBits = UART_STOPBITS_1;
    huart5.Init.Parity = UART_PARITY_NONE;
    huart5.Init.Mode = UART_MODE_TX_RX;
    huart5.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart5.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart5) != HAL_OK) Error_Handler();

    /* Priority 6 is numerically >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5),
     * so this ISR may call xStreamBufferSendFromISR(). */
    HAL_NVIC_SetPriority(UART5_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(UART5_IRQn);
    __HAL_UART_ENABLE_IT(&huart5, UART_IT_RXNE);
}

/* ---------------- TIM2: 100 kHz free-running counter for CPU-load statistics ---------------- */
void lin_runtime_timer_init(void)
{
    __HAL_RCC_TIM2_CLK_ENABLE();
    htim2.Instance = TIM2;
    /* TIM2 sits on APB1 (45 MHz); timer clock is doubled to 90 MHz. 90 MHz / 900 = 100 kHz. */
    htim2.Init.Prescaler = 900 - 1;
    htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim2.Init.Period = 0xFFFFFFFF;
    htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    HAL_TIM_Base_Init(&htim2);
    HAL_TIM_Base_Start(&htim2);
}
uint32_t lin_runtime_timer_get(void) { return TIM2->CNT; }

/* ---------------- 180 MHz from the 8 MHz crystal (from ST's examples) ---------------- */
static void SystemClock_Config(void)
{
    RCC_ClkInitTypeDef clk = {0};
    RCC_OscInitTypeDef osc = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_LSI;
    osc.HSEState = RCC_HSE_ON;
    osc.LSIState = RCC_LSI_ON;                /* used by the independent watchdog */
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 8;
    osc.PLL.PLLN = 360;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 7;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();

    if (HAL_PWREx_EnableOverDrive() != HAL_OK) Error_Handler();

    clk.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;       /* 45 MHz */
    clk.APB2CLKDivider = RCC_HCLK_DIV2;       /* 90 MHz */
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5) != HAL_OK) Error_Handler();
}

/* ---------------- FreeRTOS hooks: these catch the most common RTOS bugs ---------------- */
void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    taskDISABLE_INTERRUPTS();
    /* direct register write: the logger may not be safe here */
    const char *p = "\r\n!!! STACK OVERFLOW in task: ";
    while (*p) { while (!(USART1->SR & USART_SR_TXE)); USART1->DR = (uint8_t)*p++; }
    while (*name) { while (!(USART1->SR & USART_SR_TXE)); USART1->DR = (uint8_t)*name++; }
    BSP_LED_On(LED4);
    for (;;);
}

void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    BSP_LED_On(LED4);
    for (;;);
}

/* Fatal error: fast red blink forever (the watchdog will reset us once tasks stop). */
void Error_Handler(void)
{
    __disable_irq();
    BSP_LED_Init(LED4);
    for (;;) {
        BSP_LED_Toggle(LED4);
        for (volatile uint32_t i = 0; i < 2000000; i++);
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line) { (void)file; (void)line; Error_Handler(); }
#endif
