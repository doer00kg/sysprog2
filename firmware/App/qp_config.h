/**
 * @file qp_config.h
 * @brief Налаштування QP/C 8.1.6 для Motion-Mirror (ЛР5, make VARIANT=qpc).
 *
 * Шаблон - templates/qp_config.h з QP/C. Змінено лише розміри лічильників: значень, більших
 * за 255 подій у черзі чи блоків у пулі, і таймерів довших за 65 с у прошивці немає.
 */
#ifndef QP_CONFIG_H_
#define QP_CONFIG_H_

#define QP_API_VERSION      0
#define QF_MAX_ACTIVE       7U   /* п'ять AO з пріоритетами 1...7 = пріоритети задач FreeRTOS */
#define QF_MAX_EPOOL        1U   /* один пул: блоки по 24 Б (найбільша подія BUS_REQ) */
#define QF_MAX_TICK_RATE    1U   /* одна частота тіку - тік FreeRTOS */
#define QF_TIMEEVT_CTR_SIZE 2U
#define QF_EQUEUE_CTR_SIZE  1U
#define QF_MPOOL_CTR_SIZE   1U

#endif /* QP_CONFIG_H_ */
