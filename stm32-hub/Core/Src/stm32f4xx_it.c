/*
 * stm32f4xx_it.c - interrupt handlers.
 *
 * Rule of thumb for RTOS interrupts: do the minimum (grab the byte, give the
 * semaphore) and let a task do the real work.
 */
#include "main.h"

extern void xPortSysTickHandler(void);

void NMI_Handler(void) { }
void HardFault_Handler(void)  { BSP_LED_On(LED4); for (;;); }
void MemManage_Handler(void)  { BSP_LED_On(LED4); for (;;); }
void BusFault_Handler(void)   { BSP_LED_On(LED4); for (;;); }
void UsageFault_Handler(void) { BSP_LED_On(LED4); for (;;); }
void DebugMon_Handler(void) { }
/* SVC_Handler and PendSV_Handler come from the FreeRTOS port (see FreeRTOSConfig.h). */

/* 1 ms tick: drives HAL_Delay()/HAL_GetTick() always, and FreeRTOS once it is running. */
void SysTick_Handler(void)
{
    HAL_IncTick();
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        xPortSysTickHandler();
}

/* Blue USER button (PA0). */
void EXTI0_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(KEY_BUTTON_PIN);
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin == KEY_BUTTON_PIN && sem_button) {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(sem_button, &woken);
        portYIELD_FROM_ISR(woken);   /* switch straight to the button task if it is higher priority */
    }
}

/* UART5: link to the ESP32 bridge.
 * RX: we read each byte ourselves and push it into a stream buffer.
 * TX: handled by the HAL interrupt driver (HAL_UART_Transmit_IT). */
void UART5_IRQHandler(void)
{
    BaseType_t woken = pdFALSE;
    uint32_t sr = UART5->SR;

    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        uint8_t b = (uint8_t)UART5->DR;      /* reading SR then DR clears RXNE and error flags */
        if ((sr & USART_SR_RXNE) && !(sr & (USART_SR_FE | USART_SR_NE)))
            xStreamBufferSendFromISR(sb_uart_rx, &b, 1, &woken);
    }

    HAL_UART_IRQHandler(&huart5);            /* TX empty / TX complete */
    portYIELD_FROM_ISR(woken);
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *h)
{
    if (h == &huart5 && h_tx) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(h_tx, &woken);
        portYIELD_FROM_ISR(woken);
    }
}
