/*
 * debug_log.c - printf-style logging to the ST-LINK virtual COM port.
 *
 * USART1 (PA9 TX / PA10 RX) is wired to the ST-LINK on this board, so these
 * messages appear on the board's USB COM port (115200 8N1) with no extra wires.
 * A mutex stops two tasks from interleaving their lines.
 */
#include "main.h"
#include <stdarg.h>
#include <stdio.h>

static SemaphoreHandle_t mtx_log;

void log_init(void)
{
    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitTypeDef g = {0};
    g.Pin = GPIO_PIN_9 | GPIO_PIN_10;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &g);

    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&huart1);

    mtx_log = xSemaphoreCreateMutex();
}

void log_printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof buf - 1) n = sizeof buf - 1;

    int rtos = xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
    if (rtos) xSemaphoreTake(mtx_log, portMAX_DELAY);
    HAL_UART_Transmit(&huart1, (uint8_t *)buf, (uint16_t)n, 100);
    if (rtos) xSemaphoreGive(mtx_log);
}
