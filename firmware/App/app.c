/**
 * @file app.c
 * @brief Motion-Mirror: логіка продукту і вимірювальний код, спільні для super loop (ЛР3)
 *        і FreeRTOS (ЛР4), а також для активних об'єктів QP/C (ЛР5).
 *
 * Тут кожна частина продукту ("задача": imu, button, adc, traj, cmd, led, log) - функція,
 * яка робить свою роботу і повертає 1, якщо працювала. Хто і коли її викликає, вирішує
 * модель виконання: app_loop.c (super loop) або app_rtos.c (задачі FreeRTOS), див. app_sched.h.
 * Обгортка app_run_task вимірює час виконання однаково в обох моделях.
 *
 * Лог пишеться цілими числами (key=value), щоб його було просто розбирати скриптом:
 *   _mg - тисячні частки g, _cdeg - соті частки градуса, _us - мікросекунди.
 */
#include "app.h"
#include <math.h>
#include "platform.h"
#include "mpu6050.h"
#include "motion.h"
#include "debounce.h"
#include "out.h"
#include "fmt.h"
#include "metrics.h"
#include "cmd.h"
#include "traj.h"
#include "app_sched.h"

/* Генерується під час збірки (firmware/build/version.c): git-хеш збірки. */
extern const char g_fw_version[];

#define SAMPLE_PERIOD_MS   5U     /* 200 Гц (FR-03) */
#define PERIOD_MIN_MS      1
#define PERIOD_MAX_MS      100
#define ADC_PERIOD_MS      100U
#define LOG_PERIOD_MS      1000U
#define LED_PERIOD_MS      500U
#define FILTER_ALPHA       0.98f
#define SERVO_NEUTRAL_US   1500U
#define ACCEL_MIN_MG       900    /* у спокої |a| = 1 g з точністю 10 % */
#define ACCEL_MAX_MG       1100
#define BURN_MAX_US        20000
#define MOTION_TIMEOUT_MS  3000U  /* маркер без реакції довше - не рахуємо */
#define DUMP_PER_LINE      10U

/* ---- Частини продукту та їхні метрики ------------------------------------------------------ */
perf_stat_t g_app_task[T_COUNT] = {
    { .name = "button" }, { .name = "imu" }, { .name = "adc" }, { .name = "traj" },
    { .name = "cmd" },    { .name = "led" }, { .name = "log" },
};
perf_stat_t g_app_loop = { .name = "loop" };
uint32_t    g_app_load_last, g_app_load_max;
uint32_t    g_app_cpu = 48; /* тактів на мкс */
static perf_stat_t s_i2c        = { .name = "i2c_read" };
static perf_stat_t s_dump       = { .name = "dump" };
static perf_stat_t s_lat_btn    = { .name = "btn" };
static perf_stat_t s_lat_motion = { .name = "motion" };
static perf_stat_t s_lat_cmd    = { .name = "cmd" };
static jitter_t    s_jit;

/* ---- Стан продукту ---------------------------------------------------------------------- */
static mpu6050_t       s_imu;
static motion_filter_t s_filter;
static servo_cmd_t     s_servo;
static debounce_t      s_button;
static traj_t          s_traj;
static cmd_line_t      s_line;
static int             s_sensor_ok;
static int             s_hold;
static float           s_gain = 1.0f;
static uint16_t        s_servo_us = SERVO_NEUTRAL_US;
static uint32_t        s_last_sample, s_last_adc, s_last_log, s_last_led, s_last_traj;
static uint32_t        s_read_errors;
static uint32_t        s_samples;          /* за останню секунду, для [LOG] */
static int             s_pass, s_fail;

/* ---- Стан вимірювань -------------------------------------------------------------------- */
static uint32_t s_period_ms = SAMPLE_PERIOD_MS;
static uint32_t s_burn_us;
static int      s_log_on = 1;
static uint32_t s_imu_prev_start;
static int      s_imu_have_prev;
static int      s_first_sample_seen;
static uint32_t s_first_sample_us;
static int      s_first_sample_printed;
static uint32_t s_toggles, s_presses_base;
static int      s_motion_pending;
static uint32_t s_t_mark, s_marks, s_motion_skipped;
static uint32_t s_cmd_lines, s_cmd_unknown;
static uint32_t s_rx_bytes_base, s_rx_dropped_base, s_rx_ovr_base;
static uint32_t s_err_base;

/* ========================================================================================= */

static void report(int ok)
{
    out("result=%s\r\n", ok ? "OK" : "FAIL");
    if (ok) {
        s_pass++;
    } else {
        s_fail++;
    }
}

static long to_mg(float g)
{
    return lroundf(g * 1000.0f);
}

static uint32_t cyc_to_us(uint32_t cyc)
{
    return cyc / g_app_cpu;
}

static void reset_metrics(void)
{
    unsigned i;
    for (i = 0; i < T_COUNT; i++) {
        perf_reset(&g_app_task[i]);
    }
    perf_reset(&g_app_loop);
    perf_reset(&s_i2c);
    perf_reset(&s_dump);
    perf_reset(&s_lat_btn);
    perf_reset(&s_lat_motion);
    perf_reset(&s_lat_cmd);
    jitter_reset(&s_jit);
    s_imu_have_prev = 0;
    g_app_load_last = 0;
    g_app_load_max = 0;
    s_toggles = 0;
    s_presses_base = platform_button_presses();
    s_motion_pending = 0;
    s_marks = 0;
    s_motion_skipped = 0;
    s_cmd_lines = 0;
    s_cmd_unknown = 0;
    s_rx_bytes_base = platform_uart_rx_bytes();
    s_rx_dropped_base = platform_uart_rx_dropped();
    s_rx_ovr_base = platform_uart_rx_overruns();
    s_err_base = s_read_errors;
    out_reset();
    app_sched_reset();
}

int app_init(void)
{
    uint8_t addr;
    uint8_t id = 0;
    int found = 0;
    int plat_err;
    mpu6050_status_t st;

    s_pass = 0;
    s_fail = 0;
    s_sensor_ok = 0;
    s_hold = 0;
    s_read_errors = 0;
    s_samples = 0;
    s_period_ms = SAMPLE_PERIOD_MS;
    s_burn_us = 0;
    s_log_on = 1;
    s_first_sample_seen = 0;
    s_first_sample_printed = 0;
    g_app_cpu = platform_cycles_per_us();
    if (g_app_cpu == 0U) {
        g_app_cpu = 1U;
    }
    cmd_line_init(&s_line);
    traj_init(&s_traj);

    /* Перший рядок логу - версія збірки, щоб результат можна було пов'язати з комітом. */
    out("\r\nBOOT fw=%s cpu_mhz=%lu variant=%s\r\n", g_fw_version, (unsigned long)g_app_cpu,
        app_sched_name());
    out("EVT t_us=%lu name=boot\r\n", (unsigned long)platform_time_us());
    out("[SELFTEST] begin\r\n");

    out("[SELFTEST] uart baud=115200 ");
    report(1);

    plat_err = platform_init();
    out("[SELFTEST] platform adc_pwm_init err=0x%02X ", plat_err);
    report(plat_err == 0);

    st = mpu6050_init(&s_imu, platform_i2c_bus(), MPU6050_ADDR_AD0_LOW);
    (void)mpu6050_read_who_am_i(&s_imu, &id);
    out("[SELFTEST] mpu6050 status=%d who_am_i=0x%02X fail_step=%u retries=%u busy_rec=%lu i2c_err=0x%02lX first_id=0x%02X ",
        (int)st, id, s_imu.fail_step, s_imu.retries, (unsigned long)platform_i2c_busy_recoveries(),
        (unsigned long)platform_i2c_last_error(), s_imu.first_id);
    s_sensor_ok = (st == MPU6050_OK);
    report(s_sensor_ok);

    if (s_sensor_ok) {
        mpu6050_raw_t raw;
        mpu6050_data_t d;
        if (mpu6050_read_raw(&s_imu, &raw) == MPU6050_OK) {
            long mag;
            mpu6050_convert(&raw, &d);
            mag = to_mg(sqrtf(d.ax_g * d.ax_g + d.ay_g * d.ay_g + d.az_g * d.az_g));
            out("[SELFTEST] imu_plausibility accel_mag_mg=%ld temp_cdeg=%ld ", mag,
                lroundf(d.temp_c * 100.0f));
            report(mag >= ACCEL_MIN_MG && mag <= ACCEL_MAX_MG);
        } else {
            out("[SELFTEST] imu_plausibility read_error ");
            report(0);
        }
    }

    /* Сканування шини після ініціалізації датчика: 7-бітні адреси 0x08 ... 0x77.
     * (Перед ініціалізацією воно залишало I2C-автомат у Wokwi у стані, при якому
     * перша транзакція падала, див. docs, проблема з порядком ініціалізації.) */
    out("[SELFTEST] i2c_scan found=");
    for (addr = 0x08; addr < 0x78; addr++) {
        if (platform_i2c_probe(addr)) {
            out("0x%02X,", addr);
            if (addr == MPU6050_ADDR_AD0_LOW) {
                found = 1;
            }
        }
    }
    out(" ");
    report(found);

    {
        uint16_t adc = platform_adc_read();
        out("[SELFTEST] adc raw=%u gain_x100=%ld ", adc, lroundf(motion_gain_from_adc(adc) * 100.0f));
        report(adc <= 4095U);
    }

    platform_servo_set_us(SERVO_NEUTRAL_US);
    out("[SELFTEST] servo pulse_us=%u ", SERVO_NEUTRAL_US);
    report(1);

    out("[SELFTEST] button idle_level=%d pressed=%d ", platform_button_level(), platform_button_pressed());
    report(1);

    out("[SELFTEST] summary pass=%d fail=%d\r\n", s_pass, s_fail);
    out("EVT t_us=%lu name=selftest_done\r\n", (unsigned long)platform_time_us());

    motion_filter_init(&s_filter, FILTER_ALPHA);
    s_servo.valid = 0;
    s_servo.last_deg = 0.0f;
    s_servo.last_us = SERVO_NEUTRAL_US;
    s_servo_us = SERVO_NEUTRAL_US;
    debounce_init(&s_button, platform_button_pressed(), platform_millis());
    s_last_sample = s_last_adc = s_last_log = s_last_led = s_last_traj = platform_millis();
    reset_metrics();
    app_sched_ready(); /* рядок READY: сценарії Wokwi чекають саме його */
    return s_fail;
}

/* ---- Допоміжне -------------------------------------------------------------------------- */

static void burn(uint32_t us)
{
    uint32_t t0 = platform_cycles();
    uint32_t n = us * g_app_cpu;
    while ((platform_cycles() - t0) < n) {
    }
}

void app_stat_line(const char *kind, const perf_stat_t *s)
{
    out("%s name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n", kind, s->name,
        (unsigned long)s->n, (unsigned long)cyc_to_us(s->min_cyc),
        (unsigned long)perf_avg_us(s), (unsigned long)cyc_to_us(s->max_cyc));
}

/* ---- Задача IMU: читання, фільтр, серво (FR-03...FR-06, FR-10) ---------------------------- */

/* Читання датчика по I2C з виміром часу. У ЛР5 викликає лише AO Bus - власник шини. */
int app_imu_read(mpu6050_raw_t *raw)
{
    uint32_t t0 = platform_cycles();
    int r = (mpu6050_read_raw(&s_imu, raw) == MPU6050_OK);
    perf_add(&s_i2c, platform_cycles() - t0, g_app_cpu);
    return r;
}

int app_imu_sensor_ok(void)
{
    return s_sensor_ok;
}

/* Обробка відліку: r = 1 - прочитано, 0 - помилка читання, -1 - шину не отримано. */
static void imu_process(uint32_t now, const mpu6050_raw_t *raw, int r)
{
    mpu6050_data_t d;
    float dt = (float)(now - s_last_sample) / 1000.0f;

    s_last_sample = now;
    if (!s_sensor_ok) {
        return; /* FR-02: при помилці датчика серво лишається в нейтралі */
    }
    if (r < 0) {
        s_read_errors++; /* шина зайнята довше за тайм-аут: відлік пропущено */
        return;
    }
    if (!r) {
        s_read_errors++;
        s_servo_us = SERVO_NEUTRAL_US;
        platform_servo_set_us(s_servo_us);
        s_servo.valid = 0;
        motion_filter_init(&s_filter, FILTER_ALPHA);
        return;
    }
    if (!s_first_sample_seen) {
        /* друкуємо пізніше в задачі log, щоб не додавати 4 мс виводу до часу задачі IMU */
        s_first_sample_seen = 1;
        s_first_sample_us = platform_time_us();
    }
    s_samples++;
    mpu6050_convert(raw, &d);
    motion_filter_update(&s_filter, d.ax_g, d.ay_g, d.az_g, d.gx_dps, d.gy_dps, dt);

    if (!s_hold && s_traj.mode != TRAJ_PLAY) {
        uint16_t us = servo_cmd_update(&s_servo, s_filter.pitch_deg * s_gain);
        if (us != s_servo_us && s_motion_pending) {
            /* FR-10: від маркера руху до моменту, коли нова ширина з'явиться на виході PWM */
            uint32_t lat = platform_cycles() - s_t_mark + platform_servo_update_wait_us() * g_app_cpu;
            perf_add(&s_lat_motion, lat, g_app_cpu);
            s_motion_pending = 0;
        }
        s_servo_us = us;
        platform_servo_set_us(s_servo_us);
    }
}

int app_imu_due(uint32_t now)
{
    return (now - s_last_sample) >= s_period_ms;
}

uint32_t app_period_ms(void)
{
    return s_period_ms;
}

/* Початок запуску IMU: джитер (на самому початку) і маркер руху. */
void app_imu_begin(uint32_t now)
{
    uint32_t t;
    uint32_t t_mark;

    (void)now;
    t = platform_cycles();
    if (s_imu_have_prev) {
        jitter_add(&s_jit, cyc_to_us(t - s_imu_prev_start), s_period_ms * 1000U);
    }
    s_imu_prev_start = t;
    s_imu_have_prev = 1;

    /* Маркер руху ловить переривання UART; забираємо його до читання датчика. */
    if (platform_uart_take_mark(&t_mark)) {
        if (s_motion_pending) {
            s_motion_skipped++;
        }
        s_motion_pending = 1;
        s_t_mark = t_mark;
        s_marks++;
    } else if (s_motion_pending && (t - s_t_mark) > MOTION_TIMEOUT_MS * 1000U * g_app_cpu) {
        s_motion_pending = 0;
        s_motion_skipped++;
    }
    platform_probe(PLATFORM_PROBE_IMU, 1);
}

/* Кінець запуску IMU: фільтр, серво, штучна робота BURN. */
void app_imu_finish(uint32_t now, const mpu6050_raw_t *raw, int r)
{
    imu_process(now, raw, r);
    if (s_burn_us != 0U) {
        burn(s_burn_us);
    }
    platform_probe(PLATFORM_PROBE_IMU, 0);
}

/* Super loop і FreeRTOS: увесь запуск за один виклик, шина - через app_sched_bus_take. */
int app_imu_run(uint32_t now)
{
    mpu6050_raw_t raw = { 0, 0, 0, 0, 0, 0, 0 };
    int r = -1;

    app_imu_begin(now);
    if (s_sensor_ok && app_sched_bus_take()) {
        r = app_imu_read(&raw);
        app_sched_bus_give();
    }
    app_imu_finish(now, &raw, r);
    return 1;
}

/* ---- Кнопка (FR-08) --------------------------------------------------------------------- */

static void button_toggle(uint32_t now)
{
    uint32_t t_press;
    app_event_t e;

    platform_probe(PLATFORM_PROBE_REACT, 1);
    s_hold = !s_hold;
    s_toggles++;
    if (platform_button_take_press(&t_press)) {
        perf_add(&s_lat_btn, platform_cycles() - t_press, g_app_cpu);
    }
    s_motion_pending = 0; /* зміна режиму робить вимір FR-10 некоректним */
    platform_probe(PLATFORM_PROBE_REACT, 0);
    e.kind = EV_BUTTON;
    e.t = now;
    e.a = (uint16_t)platform_button_level();
    e.b = (uint8_t)s_hold;
    app_sched_event(&e);
}

/* Super loop: опитування рівня з антидребезгом. */
int app_button_poll(uint32_t now)
{
    if (!debounce_update(&s_button, platform_button_pressed(), now)) {
        return 0;
    }
    button_toggle(now);
    return 1;
}

/* FreeRTOS: переривання розбудило задачу на початку пачки фронтів. */
int app_button_burst(uint32_t now)
{
    /* Викликається після паузи на дребезг (задача btn чекає BTN_SETTLE_MS): рівень уже
     * стабільний. Натиснуто - це натискання; ні - відпускання, на яке не реагуємо.
     * Парність пачок фронтів (перша версія) збивалась, коли дребезг давав зайву пачку. */
    if (!platform_button_pressed()) {
        uint32_t t;
        (void)platform_button_take_press(&t); /* відпускання: мітку часу відкидаємо */
        return 0;
    }
    button_toggle(now);
    return 1;
}

void app_print_event(const app_event_t *e)
{
    switch (e->kind) {
    case EV_BUTTON:
        out("[EVENT] t_ms=%lu button_level=%u mode=%s\r\n", (unsigned long)e->t, e->a,
            e->b ? "HOLD" : "LIVE");
        break;
    case EV_REC_FULL:
        out("EVT t_us=%lu name=rec_full n=%u\r\n", (unsigned long)e->t, e->a);
        break;
    case EV_PLAY_DONE:
        out("EVT t_us=%lu name=play_done\r\n", (unsigned long)e->t);
        break;
    case EV_QTEST:
        out("EVT t_us=%lu name=qtest seq=%u\r\n", (unsigned long)e->t, e->a);
        break;
    default:
        break;
    }
}

/* ---- Потенціометр (FR-07) --------------------------------------------------------------- */

int app_adc_poll(uint32_t now)
{
    if ((now - s_last_adc) < ADC_PERIOD_MS) {
        return 0;
    }
    s_last_adc = now;
    platform_probe(PLATFORM_PROBE_ADC, 1);
    s_gain = motion_gain_from_adc(platform_adc_read());
    platform_probe(PLATFORM_PROBE_ADC, 0);
    return 1;
}

/* ---- Запис / відтворення траєкторії (FR-11, FR-12) -------------------------------------- */

int app_traj_poll(uint32_t now)
{
    uint16_t us;
    app_event_t e = { 0, 0, 0, 0 };

    if (s_traj.mode == TRAJ_IDLE || (now - s_last_traj) < TRAJ_PERIOD_MS) {
        return 0;
    }
    s_last_traj = now;
    if (s_traj.mode == TRAJ_REC) {
        if (!traj_rec_push(&s_traj, s_servo_us)) {
            e.kind = EV_REC_FULL;
            e.t = platform_time_us();
            e.a = s_traj.count;
            app_sched_event(&e);
        }
    } else if (traj_play_next(&s_traj, &us)) {
        platform_servo_set_us(us);
    } else {
        e.kind = EV_PLAY_DONE;
        e.t = platform_time_us();
        app_sched_event(&e);
    }
    return 1;
}

/* ---- Довга операція: вивантаження траєкторії (FR-13) ------------------------------------ */

static uint32_t s_dump_t0, s_dump_b0;

void app_dump_begin(void)
{
    s_dump_t0 = platform_cycles();
    s_dump_b0 = out_bytes();
    out("EVT t_us=%lu name=dump_start\r\n", (unsigned long)platform_time_us());
    out("DUMP begin n=%u valid=%u\r\n", TRAJ_CAP, s_traj.count);
}

/* Один рядок DUMP (DUMP_PER_LINE значень) з позиції *i. 0 - рядків більше немає. */
int app_dump_step(unsigned *i)
{
    char line[80];
    int n = 0;
    unsigned k;

    if (*i >= TRAJ_CAP) {
        return 0;
    }
    for (k = 0; k < DUMP_PER_LINE && *i + k < TRAJ_CAP; k++) {
        n += fmt_snprintf(line + n, sizeof line - (unsigned)n, (k == 0U) ? "%u" : ",%u",
                          traj_get(&s_traj, *i + k));
    }
    out("%s\r\n", line);
    *i += DUMP_PER_LINE;
    return 1;
}

void app_dump_end(void)
{
    uint32_t dt;
    uint32_t bytes;

    out("DUMP end\r\n");
    dt = platform_cycles() - s_dump_t0;
    bytes = out_bytes() - s_dump_b0;
    perf_add(&s_dump, dt, g_app_cpu);
    /* Розрахунок для порівняння: 8N1 = 10 біт на байт, 115200 біт/с -> 86,8 мкс на байт */
    out("EVT t_us=%lu name=dump_done dur_us=%lu bytes=%lu calc_us=%lu\r\n",
        (unsigned long)platform_time_us(), (unsigned long)cyc_to_us(dt), (unsigned long)bytes,
        (unsigned long)(bytes * 3125U / 36U));
}

/* Super loop і FreeRTOS: уся довга операція за один виклик. */
void app_dump(void)
{
    unsigned i = 0;

    app_dump_begin();
    while (app_dump_step(&i)) {
    }
    app_dump_end();
}

/* ---- Вивід метрик ----------------------------------------------------------------------- */

static void print_mem(void)
{
    out("MEM stack_used=%lu stack_reserved=%lu painted=%lu heap_used=%lu traj_bytes=%lu rx_ring=%lu line_buf=%u\r\n",
        (unsigned long)platform_stack_used(), (unsigned long)platform_stack_reserved(),
        (unsigned long)platform_stack_painted(), (unsigned long)platform_heap_used(),
        (unsigned long)sizeof s_traj.buf, (unsigned long)platform_uart_rx_capacity(), OUT_LINE_MAX);
}

static void print_stats(void)
{
    unsigned i;
    uint32_t presses = platform_button_presses() - s_presses_base;

    out("STATS begin fw=%s t_us=%lu period_ms=%lu burn_us=%lu log=%d fault=%d\r\n", g_fw_version,
        (unsigned long)platform_time_us(), (unsigned long)s_period_ms, (unsigned long)s_burn_us,
        s_log_on, platform_i2c_fault());
    for (i = 0; i < T_COUNT; i++) {
        app_stat_line("STAT", &g_app_task[i]);
    }
    app_stat_line("STAT", &g_app_loop);
    app_stat_line("STAT", &s_i2c);
    app_stat_line("STAT", &s_dump);
    app_stat_line("LAT", &s_lat_btn);
    app_stat_line("LAT", &s_lat_motion);
    app_stat_line("LAT", &s_lat_cmd);
    out("JIT name=imu period_us=%lu n=%lu min_us=%ld max_us=%ld missed=%lu p99_le_us=%lu hist=%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\r\n",
        (unsigned long)(s_period_ms * 1000U), (unsigned long)s_jit.n, (long)s_jit.min_us,
        (long)s_jit.max_us, (unsigned long)s_jit.missed, (unsigned long)jitter_p99_le_us(&s_jit),
        (unsigned long)s_jit.hist[0], (unsigned long)s_jit.hist[1], (unsigned long)s_jit.hist[2],
        (unsigned long)s_jit.hist[3], (unsigned long)s_jit.hist[4], (unsigned long)s_jit.hist[5],
        (unsigned long)s_jit.hist[6], (unsigned long)s_jit.hist[7]);
    out("LOAD last_pct=%lu max_pct=%lu\r\n", (unsigned long)g_app_load_last, (unsigned long)g_app_load_max);
    out("UART tx_bytes=%lu tx_us=%lu max_out_us=%lu\r\n", (unsigned long)out_bytes(),
        (unsigned long)cyc_to_us(out_cycles()), (unsigned long)cyc_to_us(out_max_cycles()));
    out("RX bytes=%lu dropped=%lu overruns=%lu lines=%lu unknown=%lu\r\n",
        (unsigned long)(platform_uart_rx_bytes() - s_rx_bytes_base),
        (unsigned long)(platform_uart_rx_dropped() - s_rx_dropped_base),
        (unsigned long)(platform_uart_rx_overruns() - s_rx_ovr_base), (unsigned long)s_cmd_lines,
        (unsigned long)s_cmd_unknown);
    out("BTN presses=%lu toggles=%lu lost=%lu\r\n", (unsigned long)presses, (unsigned long)s_toggles,
        (unsigned long)((presses > s_toggles) ? presses - s_toggles : 0U));
    out("MOTION marks=%lu measured=%lu skipped=%lu\r\n", (unsigned long)s_marks,
        (unsigned long)s_lat_motion.n, (unsigned long)s_motion_skipped);
    out("IMU read_err=%lu retries=%u i2c_err=0x%02lX\r\n", (unsigned long)(s_read_errors - s_err_base),
        s_imu.retries, (unsigned long)platform_i2c_last_error());
    app_sched_stats_extra();
    print_mem();
    out("STATS end\r\n");
}

/* ---- Команди ---------------------------------------------------------------------------- */

static void exec_cmd(cmd_t c, uint32_t now, int have_eol, uint32_t t_eol)
{
    switch (c.id) {
    case CMD_STATS:
        print_stats();
        break;
    case CMD_RESET:
        reset_metrics();
        out("OK RESET\r\n");
        break;
    case CMD_VER:
        out("VER fw=%s\r\n", g_fw_version);
        break;
    case CMD_MEM:
        print_mem();
        break;
    case CMD_LOG:
        s_log_on = c.has_arg ? (c.arg != 0) : 1;
        out("OK LOG %d\r\n", s_log_on);
        break;
    case CMD_PERIOD:
        if (c.has_arg && c.arg >= PERIOD_MIN_MS && c.arg <= PERIOD_MAX_MS) {
            s_period_ms = (uint32_t)c.arg;
            jitter_reset(&s_jit);
            s_imu_have_prev = 0;
            out("OK PERIOD %lu\r\n", (unsigned long)s_period_ms);
        } else {
            out("ERR PERIOD 1..100\r\n");
        }
        break;
    case CMD_BURN:
        if (c.has_arg && c.arg >= 0 && c.arg <= BURN_MAX_US) {
            s_burn_us = (uint32_t)c.arg;
            out("OK BURN %lu\r\n", (unsigned long)s_burn_us);
        } else {
            out("ERR BURN 0..20000\r\n");
        }
        break;
    case CMD_FAULT:
        if (c.has_arg && c.arg >= PLATFORM_FAULT_NONE && c.arg <= PLATFORM_FAULT_TIMEOUT) {
            platform_i2c_set_fault((int)c.arg);
            out("EVT t_us=%lu name=fault mode=%ld\r\n", (unsigned long)platform_time_us(), (long)c.arg);
        } else {
            out("ERR FAULT 0..2\r\n");
        }
        break;
    case CMD_REC:
        traj_rec_start(&s_traj);
        s_last_traj = now;
        out("EVT t_us=%lu name=rec_start\r\n", (unsigned long)platform_time_us());
        break;
    case CMD_PLAY:
        if (traj_play_start(&s_traj)) {
            s_last_traj = now;
            out("EVT t_us=%lu name=play_start n=%u\r\n", (unsigned long)platform_time_us(), s_traj.count);
        } else {
            out("ERR PLAY empty\r\n");
        }
        break;
    case CMD_STOP:
        traj_stop(&s_traj);
        out("EVT t_us=%lu name=stop n=%u\r\n", (unsigned long)platform_time_us(), s_traj.count);
        break;
    case CMD_DUMP:
        app_sched_dump_request();
        break;
    case CMD_PING:
        out("PONG lat_us=%lu\r\n", have_eol ? (unsigned long)cyc_to_us(platform_cycles() - t_eol) : 0UL);
        break;
    case CMD_HELP:
        out("CMDS STATS RESET VER MEM LOG n PERIOD n BURN n FAULT n REC PLAY STOP DUMP PING; '!'=mark\r\n");
        break;
    case CMD_UNKNOWN:
        s_cmd_unknown++;
        out("ERR unknown\r\n");
        break;
    case CMD_NONE:
        break;
    default:
        if (!app_sched_cmd(&c, now)) {
            out("ERR rtos-only\r\n");
        }
        break;
    }
}

int app_cmd_poll(uint32_t now)
{
    int c;
    int have_eol = 0;
    uint32_t t_eol = 0;

    while ((c = platform_uart_getc()) >= 0) {
        if (c == '\n') {
            have_eol = platform_uart_take_eol(&t_eol);
        }
        if (cmd_feed(&s_line, (char)c)) {
            s_cmd_lines++;
            if (have_eol) {
                perf_add(&s_lat_cmd, platform_cycles() - t_eol, g_app_cpu);
            }
            exec_cmd(cmd_parse(s_line.buf), now, have_eol, t_eol);
            return 1; /* одна команда за прохід циклу */
        }
    }
    return 0;
}

/* ---- Світлодіод і лог (FR-09) ----------------------------------------------------------- */

int app_led_poll(uint32_t now)
{
    if ((now - s_last_led) < LED_PERIOD_MS) {
        return 0;
    }
    s_last_led = now;
    platform_led_toggle();
    return 1;
}

int app_log_poll(uint32_t now)
{
    if ((now - s_last_log) < LOG_PERIOD_MS) {
        return 0;
    }
    s_last_log = now;
    if (s_first_sample_seen && !s_first_sample_printed) {
        s_first_sample_printed = 1;
        out("EVT t_us=%lu name=first_sample\r\n", (unsigned long)s_first_sample_us);
    }
    if (s_log_on) {
        out("[LOG] t_ms=%lu pitch_cdeg=%ld roll_cdeg=%ld gain_x100=%ld servo_us=%u mode=%s btn_level=%d read_err=%lu samples=%lu retries=%u busy_rec=%lu i2c_err=0x%02lX load_pct=%lu\r\n",
            (unsigned long)now, lroundf(s_filter.pitch_deg * 100.0f),
            lroundf(s_filter.roll_deg * 100.0f), lroundf(s_gain * 100.0f), s_servo_us,
            s_hold ? "HOLD" : "LIVE", platform_button_level(), (unsigned long)s_read_errors,
            (unsigned long)s_samples, s_imu.retries, (unsigned long)platform_i2c_busy_recoveries(),
            (unsigned long)platform_i2c_last_error(), (unsigned long)g_app_load_last);
    }
    s_samples = 0;
    return 1;
}

/* ---- Вимір часу частини ------------------------------------------------------------------- */

uint32_t app_run_task(unsigned id, int (*fn)(uint32_t), uint32_t now)
{
    uint32_t t0 = platform_cycles();
    if (fn(now)) {
        uint32_t dt = platform_cycles() - t0;
        perf_add(&g_app_task[id], dt, g_app_cpu);
        return dt; /* частина, що лише перевірила час, не вважається зайнятою */
    }
    return 0;
}
