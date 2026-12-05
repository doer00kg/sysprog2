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
/* ЛР5, E_events і F_fault: задача AO зрідка «застрягає» - Imu заблокована на своїй черзі,
 * хоча подія в черзі є (IMU замовкає назавжди), або задача, перервана посеред кроку, не
 * повертається. Та сама родина, що проблема 15 ЛР4. Викликається з хука тіку (переривання
 * заборонені) для кожної задачі AO: якщо стан неможливий два тіки поспіль, задача
 * повертається в ready-список. */
volatile uint32_t g_rtos_wake_fix; /* подія в черзі, задача заблокована */
volatile uint32_t g_rtos_lost_fix; /* задача не стоїть у жодному списку */

void rtos_wake_check(TaskHandle_t h, UBaseType_t waiting, uint8_t *stuck)
{
    TCB_t *t = (TCB_t *)h;
    const List_t *c = (const List_t *)listLIST_ITEM_CONTAINER(&t->xStateListItem);
    const List_t *e = (const List_t *)listLIST_ITEM_CONTAINER(&t->xEventListItem);
    int lost = (c == NULL);
    int asleep = (waiting > 0U) && (c != &pxReadyTasksLists[t->uxPriority]) &&
                 (e != NULL) && (e != &xPendingReadyList);

    if (t == pxCurrentTCB || uxSchedulerSuspended != 0U || !(lost || asleep)) {
        *stuck = 0U;
        return;
    }
    if (++*stuck < 2U) {
        return;
    }
    *stuck = 0U;
    if (lost) {
        g_rtos_lost_fix++;
    } else {
        g_rtos_wake_fix++;
        (void)uxListRemove(&t->xEventListItem);
        (void)uxListRemove(&t->xStateListItem);
    }
    prvAddTaskToReadyList(t);
    xYieldPendings[0] = pdTRUE; /* планувальник сам вибере вищий пріоритет */
}
#endif
