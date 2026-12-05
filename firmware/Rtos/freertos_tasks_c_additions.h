/**
 * @file freertos_tasks_c_additions.h
 * @brief Діагностика ядра: у яких списках FreeRTOS зараз задача (підключається в кінець tasks.c).
 *
 * eTaskGetState показує "R" і для задачі, яка не стоїть у жодному списку, тож для
 * розслідування втраченої задачі btn потрібен прямий погляд на списки ядра.
 */
#include "rtos_debug.h"

void rtos_task_where(TaskHandle_t h, rtos_where_t *w)
{
    TCB_t *t = (TCB_t *)h;
    const List_t *c;
    UBaseType_t i;

    taskENTER_CRITICAL();
    c = (const List_t *)listLIST_ITEM_CONTAINER(&t->xStateListItem);
    w->list = 'N';
    w->ready_prio = 0xFFU;
    for (i = 0; i < (UBaseType_t)configMAX_PRIORITIES; i++) {
        if (c == &pxReadyTasksLists[i]) {
            w->list = 'R';
            w->ready_prio = (uint8_t)i;
        }
    }
    if (c == pxDelayedTaskList) {
        w->list = 'D';
    } else if (c == pxOverflowDelayedTaskList) {
        w->list = 'O';
    } else if (c != NULL && w->list == 'N') {
        w->list = '?';
    }
    c = (const List_t *)listLIST_ITEM_CONTAINER(&t->xEventListItem);
    w->event = (c == NULL) ? 'N' : ((c == &xPendingReadyList) ? 'P' : 'E');
    w->prio = (uint8_t)t->uxPriority;
#if (configUSE_MUTEXES == 1)
    w->base_prio = (uint8_t)t->uxBasePriority;
#else
    w->base_prio = (uint8_t)t->uxPriority; /* без м'ютексів базового пріоритету немає */
#endif
    w->top_ready = (uint8_t)uxTopReadyPriority;
    w->ready_len = (uint8_t)listCURRENT_LIST_LENGTH(&pxReadyTasksLists[t->uxPriority]);
    w->pending_len = (uint8_t)listCURRENT_LIST_LENGTH(&xPendingReadyList);
    w->notify_state = t->ucNotifyState[0];
    w->notify_value = t->ulNotifiedValue[0];
    w->item_value = listGET_LIST_ITEM_VALUE(&t->xStateListItem);
    w->tick = xTickCount;
    w->next_unblock = xNextTaskUnblockTime;
    w->suspended = (uint8_t)uxSchedulerSuspended;
    w->is_current = (uint8_t)(pxCurrentTCB == t);
    taskEXIT_CRITICAL();
}

/* Захист від аномалії, знайденої в E_events/S3 (Wokwi, FreeRTOS V11.1.0, порт ARM_CM0):
 * задача btn стоїть у ready-списку пріоритету 7, а uxTopReadyPriority менший, тож
 * планувальник її більше не обирає. Викликається з хука тіку (переривання заборонені):
 * якщо вищий ready-список не порожній, піднімає uxTopReadyPriority і просить перемикання. */
volatile uint32_t g_rtos_top_fix;
volatile uint8_t  g_rtos_top_fix_prio;

void rtos_ready_check(void)
{
    UBaseType_t p;
    for (p = (UBaseType_t)(configMAX_PRIORITIES - 1); p > uxTopReadyPriority; p--) {
        if (listCURRENT_LIST_LENGTH(&pxReadyTasksLists[p]) > 0U) {
            uxTopReadyPriority = p;
            xYieldPendings[0] = pdTRUE;
            g_rtos_top_fix++;
            g_rtos_top_fix_prio = (uint8_t)p;
            break;
        }
    }
}

#ifdef APP_QP
#include "fmt.h"
#include "platform.h"
/* ЛР5, F_fault: прошивка замовкає посеред STATS без жодного FATAL. Якщо та сама задача
 * не віддає процесор 2 с, друкуємо її ім'я і адресу, де її перервав тік (один раз). */
void rtos_stall_check(void)
{
    static TCB_t   *s_last;
    static uint32_t s_same;
    if (pxCurrentTCB != s_last) {
        s_last = pxCurrentTCB;
        s_same = 0U;
    } else if (++s_same == 2000U) {
        uint32_t *psp;
        char line[96];
        __asm volatile ("mrs %0, psp" : "=r" (psp));
        (void)fmt_snprintf(line, sizeof line, "\r\nSTALL task=%s pc=%08lx lr=%08lx top=%u\r\n",
                           pxCurrentTCB->pcTaskName, (unsigned long)psp[6],
                           (unsigned long)psp[5], (unsigned)uxTopReadyPriority);
        platform_uart_puts_raw(line);
    }
}
#endif
