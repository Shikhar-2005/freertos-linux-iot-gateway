/*
 * FreeRTOSConfig.h - kernel configuration for the hub.
 * Every option here is documented at https://www.freertos.org/a00110.html
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>
extern uint32_t SystemCoreClock;

/* ---- scheduler ---- */
#define configUSE_PREEMPTION                    1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1
#define configCPU_CLOCK_HZ                      (SystemCoreClock)
#define configTICK_RATE_HZ                      ((TickType_t)1000)   /* 1 ms tick */
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                ((uint16_t)128)      /* words, not bytes */
#define configMAX_TASK_NAME_LEN                 12
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1

/* ---- memory: one heap (heap_4) shared by every task, queue and semaphore ---- */
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#define configTOTAL_HEAP_SIZE                   ((size_t)(64 * 1024))

/* ---- features we use ---- */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_QUEUE_SETS                    0
#define configQUEUE_REGISTRY_SIZE               8
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               (configMAX_PRIORITIES - 1)
#define configTIMER_QUEUE_LENGTH                8
#define configTIMER_TASK_STACK_DEPTH            256
#define configUSE_CO_ROUTINES                   0

/* ---- debugging aids: catch the classic beginner bugs early ---- */
#define configCHECK_FOR_STACK_OVERFLOW          2   /* calls vApplicationStackOverflowHook */
#define configUSE_MALLOC_FAILED_HOOK            1   /* calls vApplicationMallocFailedHook  */
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configUSE_TRACE_FACILITY                1   /* needed for uxTaskGetSystemState()   */
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

/* ---- run-time stats: used to compute CPU load (TIM2 runs at 100 kHz) ---- */
#define configGENERATE_RUN_TIME_STATS           1
void     lin_runtime_timer_init(void);
uint32_t lin_runtime_timer_get(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS() lin_runtime_timer_init()
#define portGET_RUN_TIME_COUNTER_VALUE()         lin_runtime_timer_get()

/* ---- optional API functions ---- */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetCurrentTaskHandle       1

/* ---- Cortex-M4 interrupt priorities ----
 * The STM32F4 has 4 priority bits (0 = most urgent, 15 = least).
 * Any ISR that calls a FreeRTOS "...FromISR" function MUST have a numeric
 * priority >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5). */
#define configPRIO_BITS                              4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY      15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5
#define configKERNEL_INTERRUPT_PRIORITY      (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))

/* Halt with interrupts off if an assertion fails - attach the debugger to see where. */
#define configASSERT(x) if ((x) == 0) { taskDISABLE_INTERRUPTS(); for (;;); }

/* Map the FreeRTOS port handlers onto the CMSIS vector names.
 * SysTick is NOT mapped here: stm32f4xx_it.c owns SysTick_Handler and
 * drives both the HAL tick and the FreeRTOS tick from it. */
#define vPortSVCHandler    SVC_Handler
#define xPortPendSVHandler PendSV_Handler

#endif /* FREERTOS_CONFIG_H */
