/**
 * @file rtos_debug.h
 * @brief Знімок стану задачі в списках ядра FreeRTOS (див. freertos_tasks_c_additions.h).
 */
#ifndef RTOS_DEBUG_H
#define RTOS_DEBUG_H

#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

typedef struct {
    char     list;         /* R - ready, D - delayed, O - overflow delayed, N - жоден, ? - інший */
    char     event;        /* N - жоден, P - pending ready, E - інший список подій */
    uint8_t  ready_prio;   /* номер ready-списку, якщо list == R */
    uint8_t  prio, base_prio, top_ready, ready_len, pending_len;
    uint8_t  notify_state, suspended, is_current;
    uint32_t notify_value, item_value, tick, next_unblock;
} rtos_where_t;

void rtos_task_where(TaskHandle_t h, rtos_where_t *w);

/* Перевірка uxTopReadyPriority з хука тіку; лічильник виправлень і останній пріоритет. */
void rtos_ready_check(void);
extern volatile uint32_t g_rtos_top_fix;
extern volatile uint8_t  g_rtos_top_fix_prio;

/* ЛР5 (лише APP_QP): виправлення задачі AO, що застрягла; лічильники - у рядку OS. */
void rtos_wake_check(TaskHandle_t h, UBaseType_t waiting, uint8_t *stuck);
extern volatile uint32_t g_rtos_wake_fix;
extern volatile uint32_t g_rtos_lost_fix;

#endif
