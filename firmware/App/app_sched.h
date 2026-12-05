/**
 * @file app_sched.h
 * @brief Межа між логікою продукту (app.c) і моделлю виконання (ЛР4).
 *
 * app.c містить усе, що робить продукт, і однаковий вимірювальний код. Як і коли ці
 * функції викликаються, вирішує один з двох файлів, що збираються на вибір:
 *   app_loop.c - super loop з ЛР3 (make VARIANT=superloop);
 *   app_rtos.c - задачі FreeRTOS (make VARIANT=freertos, за замовчуванням).
 * Обидва файли реалізують функції app_sched_* нижче.
 */
#ifndef APP_SCHED_H
#define APP_SCHED_H

#include <stdint.h>
#include "metrics.h"
#include "cmd.h"

/* ---- Частини продукту ("задачі"), однакові для обох моделей ---------------------------- */
enum { T_BTN, T_IMU, T_ADC, T_TRAJ, T_CMD, T_LED, T_LOG, T_COUNT };

extern perf_stat_t g_app_task[T_COUNT]; /* час виконання кожної частини */
extern perf_stat_t g_app_loop;          /* прохід super loop (у FreeRTOS не використовується) */
extern uint32_t    g_app_load_last;     /* завантаження CPU за останню секунду, % */
extern uint32_t    g_app_load_max;
extern uint32_t    g_app_cpu;           /* тактів на мкс */

/** Виконати частину fn і виміряти її час. Повертає такти, якщо частина працювала, інакше 0. */
uint32_t app_run_task(unsigned id, int (*fn)(uint32_t), uint32_t now);

/* Тіла частин. Кожна сама перевіряє, чи настав її час (крім imu: час визначає викликач). */
int  app_imu_due(uint32_t now);
int  app_imu_run(uint32_t now);
int  app_button_poll(uint32_t now);   /* super loop: опитування з антидребезгом */
int  app_button_burst(uint32_t now);  /* FreeRTOS: реакція на початок пачки фронтів з EXTI */
int  app_adc_poll(uint32_t now);
int  app_traj_poll(uint32_t now);
int  app_cmd_poll(uint32_t now);      /* одна команда за виклик */
int  app_led_poll(uint32_t now);
int  app_log_poll(uint32_t now);
void app_dump(void);
uint32_t app_period_ms(void);

/* Події, які друкує лог (у FreeRTOS - через чергу задачі log, щоб задача-джерело не чекала UART). */
enum { EV_BUTTON = 1, EV_REC_FULL, EV_PLAY_DONE, EV_QTEST };
typedef struct {
    uint32_t t;     /* мс (EV_BUTTON) або мкс (EVT) */
    uint16_t a;
    uint8_t  b;
    uint8_t  kind;
} app_event_t;
void app_print_event(const app_event_t *e);

/* ---- Те, що реалізує модель виконання ---------------------------------------------------- */
const char *app_sched_name(void);
void app_sched_ready(void);                 /* надрукувати READY, коли команди вже приймаються */
void app_sched_reset(void);                 /* RESET: скинути метрики моделі */
void app_sched_dump_request(void);          /* DUMP: виконати довгу операцію */
void app_sched_event(const app_event_t *e); /* надрукувати подію (одразу або через чергу) */
void app_sched_stats_extra(void);           /* додаткові рядки STATS (TASK, STACK, HEAP...) */
int  app_sched_cmd(const cmd_t *c, uint32_t now); /* команди ЛР4; 0 - не підтримується */
int  app_sched_bus_take(void);              /* доступ до шини I2C; 0 - не дочекались */
void app_sched_bus_give(void);

#endif /* APP_SCHED_H */
