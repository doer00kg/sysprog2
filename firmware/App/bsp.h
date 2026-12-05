/**
 * @file bsp.h
 * @brief ЛР5: усе, що активним об'єктам потрібно від FreeRTOS, через функції BSP.
 *
 * За правилом 9 методички файли AO (app_qp.c) використовують лише API QP; виклики FreeRTOS
 * (run-time stats, стеки задач, заповненість черг, хук тіку) зібрано в bsp.c.
 */
#ifndef BSP_H
#define BSP_H

#include <stdint.h>
#include "qpc.h"

uint32_t bsp_ms_to_ticks(uint32_t ms);           /* не менше 1 тіку */
uint32_t bsp_ticks(void);                       /* лічильник тіків ОС */
int      bsp_running(void);                      /* планувальник уже запущено */
void     bsp_trace_ao(QActive *ao, uint16_t stack_words, uint16_t queue_len);
void     bsp_snapshot_runtime(void);             /* RESET: частки TASKS від цього моменту */
void     bsp_load_update(void);                  /* завантаження CPU за IDLE, раз на ~1 с */
void     bsp_print_tasks(uint32_t imu_overruns);
void     bsp_print_stack(void);
void     bsp_print_queues(void);                 /* QSTAT: черги AO і пули подій */
void     bsp_reset_queues(void);

void     bsp_line_taken(void); /* Console взяла LINE: наступний рядок знову публікує LINE */

#endif /* BSP_H */
