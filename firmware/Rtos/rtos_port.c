/**
 * @file rtos_port.c
 * @brief Хуки FreeRTOS для Motion-Mirror (ЛР4, ЛР5): тік, переповнення стека, нестача heap, assert.
 *
 * Хуки виконуються в контексті переривання (тік) або з призупиненим планувальником
 * (нестача heap), тому друкують напряму в UART без м'ютекса.
 */
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"
#include "platform.h"
#include "fmt.h"
#include "metrics.h"
#include "rtos_debug.h"

volatile uint32_t g_rtos_switches;
extern perf_stat_t g_rtos_tick;
#ifdef APP_QP
void bsp_tick_from_isr(void);
#endif

/* Вартість тіку: скільки тактів минуло від перезапуску SysTick (момент переривання) до хука.
 * Хук викликається наприкінці xTaskIncrementTick, тож це вхід в обробник + обробка тіку. */
void vApplicationTickHook(void)
{
    uint32_t dt = SysTick->LOAD - SysTick->VAL;
    perf_add(&g_rtos_tick, dt, 48U);
    rtos_ready_check();
#ifdef APP_QP
    rtos_stall_check();
    bsp_tick_from_isr(); /* ЛР5: часові події QP (App/bsp.c) */
#endif
}

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    char line[64];
    (void)t;
    (void)fmt_snprintf(line, sizeof line, "\r\nFATAL stack_overflow task=%s\r\n", name);
    platform_uart_puts_raw(line);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    platform_uart_puts_raw("EVT name=malloc_failed\r\n");
}

void rtos_assert_failed(int line)
{
    char buf[48];
    (void)fmt_snprintf(buf, sizeof buf, "\r\nFATAL assert line=%d\r\n", line);
    platform_uart_puts_raw(buf);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}
