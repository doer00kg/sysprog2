/**
 * @file app_loop.c
 * @brief Модель виконання ЛР3: super loop (make VARIANT=superloop).
 *
 * Головний цикл по черзі викликає частини продукту з app.c. Кожна сама перевіряє, чи
 * настав її час. Завантаження CPU - частка часу, коли якась частина справді працювала.
 */
#include "app.h"
#include "app_sched.h"
#include "platform.h"
#include "out.h"

static uint32_t s_busy;
static uint32_t s_win_start;

const char *app_sched_name(void) { return "superloop"; }

void app_sched_ready(void)
{
    out("READY\r\n");
}

void app_sched_reset(void)
{
    s_busy = 0;
    s_win_start = platform_cycles();
}

void app_sched_dump_request(void)
{
    app_dump(); /* довга операція блокує весь цикл - саме це й вимірює ЛР3 */
}

void app_sched_event(const app_event_t *e)
{
    app_print_event(e);
}

void app_sched_stats_extra(void) {}

int app_sched_cmd(const cmd_t *c, uint32_t now)
{
    (void)c;
    (void)now;
    return 0;
}

int app_sched_bus_take(void) { return 1; } /* одна гілка виконання: шина завжди вільна */
void app_sched_bus_give(void) {}

static void run(unsigned id, int (*fn)(uint32_t), uint32_t now)
{
    s_busy += app_run_task(id, fn, now);
}

static void load_update(void)
{
    uint32_t t = platform_cycles();
    uint32_t win = t - s_win_start;
    if (win >= g_app_cpu * 1000000U) {
        uint32_t pct = s_busy / (win / 100U);
        if (pct > 100U) {
            pct = 100U;
        }
        g_app_load_last = pct;
        if (pct > g_app_load_max) {
            g_app_load_max = pct;
        }
        s_busy = 0;
        s_win_start = t;
    }
}

static int imu_if_due(uint32_t now)
{
    return app_imu_due(now) ? app_imu_run(now) : 0;
}

void app_step(void)
{
    uint32_t t_loop = platform_cycles();
    uint32_t now = platform_millis();

    run(T_BTN, app_button_poll, now);
    run(T_IMU, imu_if_due, now);
    run(T_ADC, app_adc_poll, now);
    run(T_TRAJ, app_traj_poll, now);
    run(T_CMD, app_cmd_poll, now);
    run(T_LED, app_led_poll, now);
    run(T_LOG, app_log_poll, now);

    perf_add(&g_app_loop, platform_cycles() - t_loop, g_app_cpu);
    load_update();
}

void app_run(void)
{
    for (;;) {
        app_step();
    }
}
