/**
 * @file FreeRTOSConfig.h
 * @brief Налаштування FreeRTOS-Kernel V11.1.0 для Motion-Mirror (ЛР4, ЛР5), STM32C031C6, Cortex-M0+.
 *
 * ЛР5 (APP_QP, make VARIANT=qpc): те саме ядро з тими самими параметрами; змінено лише те, чого
 * вимагає порт QP/C - статичне створення об'єктів - і прибрано м'ютекси й heap.
 *
 * Параметри, які змінюються в сценаріях ЛР4, задаються при збірці:
 *   make TICK_HZ=100        - частота тіку (сценарій «вплив частоти тіку»), за замовчуванням 1000
 *   make RTOS_HEAP=2048     - розмір heap ОС (сценарій «вичерпання heap»), за замовчуванням 6656
 *   make STACK_CHECK=0      - вимкнути контроль переповнення стека (сценарій «переповнення стека»)
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

#ifndef TICK_HZ
#define TICK_HZ 1000
#endif
#ifndef RTOS_HEAP
#define RTOS_HEAP 6656
#endif
#ifndef STACK_CHECK
#define STACK_CHECK 2
#endif

/* ---- Планувальник ---------------------------------------------------------------------- */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configCPU_CLOCK_HZ                      48000000UL
#define configTICK_RATE_HZ                      ((TickType_t)TICK_HZ)
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                ((uint16_t)96)   /* слів: стек задачі IDLE */
#define configMAX_TASK_NAME_LEN                 8
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1

/* ---- Об'єкти ядра ---------------------------------------------------------------------- */
#ifdef APP_QP
#define configUSE_MUTEXES                       0  /* ЛР5: м'ютексів немає, ресурсами володіють AO */
#else
#define configUSE_MUTEXES                       1
#endif
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           0
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0
#define configUSE_TIMERS                        0
#define configUSE_CO_ROUTINES                   0
#define configUSE_EVENT_GROUPS                  0
#define configUSE_STREAM_BUFFERS                0
#define configUSE_NEWLIB_REENTRANT              0  /* newlib не використовується: свій форматер */

/* ---- Пам'ять: усі об'єкти створюються в heap ОС (heap_4) під час ініціалізації -------- */
#ifdef APP_QP
/* ЛР5: порт QP/C створює черги і задачі AO статично (xQueueCreateStatic, xTaskCreateStatic);
 * heap ОС не потрібен. */
#define configSUPPORT_DYNAMIC_ALLOCATION        0
#define configSUPPORT_STATIC_ALLOCATION         1
#else
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#endif
#define configTOTAL_HEAP_SIZE                   ((size_t)RTOS_HEAP)
#define configAPPLICATION_ALLOCATED_HEAP        0

/* ---- Хуки і діагностика ---------------------------------------------------------------- */
#ifdef APP_QP
#define configUSE_IDLE_HOOK                     1  /* перевірка задач AO, що застрягли (App/bsp.c) */
#else
#define configUSE_IDLE_HOOK                     0
#endif
#define configUSE_TICK_HOOK                     1  /* час HAL (uwTick) і вимір вартості тіку */
#define configCHECK_FOR_STACK_OVERFLOW          STACK_CHECK
#ifdef APP_QP
#define configUSE_MALLOC_FAILED_HOOK            0
#else
#define configUSE_MALLOC_FAILED_HOOK            1
#endif
#define configINCLUDE_FREERTOS_TASK_C_ADDITIONS_H 1 /* rtos_task_where: діагностика задачі btn */
#define configUSE_TRACE_FACILITY                1  /* uxTaskGetSystemState для TASKS і STACK */
#define configUSE_STATS_FORMATTING_FUNCTIONS    0  /* vTaskGetRunTimeStats тягне sprintf: свій вивід */
#define configGENERATE_RUN_TIME_STATS           1
#define configRUN_TIME_COUNTER_TYPE             uint32_t

/* Лічильник для run-time stats: мікросекунди з лічильника тактів платформи (SysTick + тік).
 * На Cortex-M0+ немає DWT CYCCNT; 32 біти мікросекунд переповнюються раз на 71,6 хв, тому
 * TASKS рахує частки від моменту останньої команди RESET (різниця беззнакова). */
uint32_t platform_time_us(void);
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS()
#define portGET_RUN_TIME_COUNTER_VALUE()        platform_time_us()

/* Лічильник перемикань контексту (команда TASKS) */
extern volatile uint32_t g_rtos_switches;
#define traceTASK_SWITCHED_IN()                 (g_rtos_switches++)

#ifdef APP_QP
/* ЛР5: найбільша заповненість черг AO (QActive_getQueueMin у порті FreeRTOS не працює).
 * Макрос розгортається в queue.c, коли задача забирає подію з черги. */
void trace_queue_rx(void const *q, unsigned long waiting);
#define traceQUEUE_RECEIVE(pxQueue)             trace_queue_rx((pxQueue), (pxQueue)->uxMessagesWaiting)
#endif

/* configASSERT: без імені файлу (рядки __FILE__ займали б flash), лише номер рядка. */
void rtos_assert_failed(int line);
#define configASSERT(x)                         do { if (!(x)) { rtos_assert_failed(__LINE__); } } while (0)

/* ---- Функції API ----------------------------------------------------------------------- */
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_vTaskPrioritySet                0
#define INCLUDE_uxTaskPriorityGet               0
#define INCLUDE_vTaskDelete                     0
#define INCLUDE_vTaskSuspend                    0
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetHandle                  0
#define INCLUDE_xTaskResumeFromISR              0
#define INCLUDE_eTaskGetState                   0

/* Cortex-M0+: SysTick і PendSV мають найнижчий пріоритет (ставить порт). Переривання,
 * що викликають ...FromISR, можуть мати будь-який пріоритет: на ARMv6-M ядро маскує все
 * через PRIMASK (BASEPRI немає), тому configMAX_SYSCALL_INTERRUPT_PRIORITY не використовується. */
#define configENABLE_MPU                        0

#endif /* FREERTOS_CONFIG_H */
