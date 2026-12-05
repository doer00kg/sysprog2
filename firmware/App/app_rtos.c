/**
 * @file app_rtos.c
 * @brief Модель виконання ЛР4: задачі FreeRTOS (make VARIANT=freertos).
 *
 * Логіка продукту та сама, що в super loop (app.c); змінюється лише організація виконання.
 *
 *  Задача  Пріор.  Запуск                              Що робить
 *  btn       7     сповіщення з EXTI (початок пачки)   реакція на кнопку (FR-08), вимір CSW
 *  imu       6     vTaskDelayUntil, 5 мс               датчик, фільтр, серво (FR-03...06, FR-10)
 *  cmd       5     сповіщення з ISR UART (кінець рядка) команди (FR-09)
 *  traj      4     vTaskDelayUntil, 20 мс              запис/відтворення (FR-11/12), АЦП (FR-07)
 *  hog       3     лише в сценарії інверсії            навантаження середнього пріоритету
 *  log       2     черга подій або 0,5 с               [LOG], LED, події з інших задач
 *  dump      1     сповіщення від cmd                  довга операція DUMP (FR-13)
 *  hk        1     vTaskDelay, 100 мс                  службове читання температури по I2C
 *  IDLE      0     ядро                                простій
 *
 * Спільні ресурси: UART TX (м'ютекс s_uart, усі задачі, що друкують) і шина I2C (м'ютекс
 * s_i2c або, у сценарії інверсії, двійковий семафор s_i2c_sem: imu і hk).
 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "rtos_debug.h"

#include "app.h"
#include "app_sched.h"
#include "platform.h"
#include "out.h"

#define PRIO_BTN   7
#define PRIO_IMU   6
#define PRIO_CMD   5
#define PRIO_TRAJ  4
#define PRIO_HOG   3
#define PRIO_LOG   2
#define PRIO_DUMP  1
#define PRIO_HK    1

/* Стеки, слів (4 байти). Стартові оцінки; виміряний запас - команда STACK. */
#define STK_BTN    112
#define STK_IMU    160
#define STK_CMD    224
#define STK_TRAJ   112
#define STK_HOG    80
#define STK_LOG    176
#define STK_DUMP   160
#define STK_HK     112

#define LOGQ_LEN       8U
#define BUS_TIMEOUT_MS 50U
#define MAX_TASKS      10U
#define CSW_ROUNDS     100U
#define BTN_SETTLE_MS  4U   /* дребезг у Wokwi триває до 2,4 мс (ЛР3) */

static TaskHandle_t      s_h_btn, s_h_cmd, s_h_dump;
static QueueHandle_t     s_logq;
static SemaphoreHandle_t s_uart;     /* м'ютекс UART TX */
static SemaphoreHandle_t s_i2c;      /* м'ютекс шини I2C (успадкування пріоритету) */
static SemaphoreHandle_t s_i2c_sem;  /* двійковий семафор шини (без успадкування) */
static volatile int      s_lock_sem; /* LOCK 1: шину захищає семафор */
static int               s_create_fail;

/* ---- Метрики ОС ---------------------------------------------------------------------- */
static perf_stat_t s_bus_wait = { .name = "bus_wait" };
static perf_stat_t s_csw      = { .name = "csw" };
static perf_stat_t s_hk_stat  = { .name = "hk" };
static uint32_t    s_bus_timeouts;
static uint32_t    s_imu_overruns;
static uint32_t    s_btn_wakes, s_btn_released, s_btn_extra, s_btn_settle_max; /* діагностика btn */
static volatile uint32_t s_btn_hooks; /* сповіщень з переривання кнопки */
static volatile uint8_t  s_btn_stage; /* де задача btn: 1 чекає, 2 пауза, 3 перевірка, 4 обробка */
static volatile uint32_t s_csw_t0;
static uint32_t    s_q_sent, s_q_lost, s_q_max;
static uint32_t    s_idle_last, s_win_t0;
static uint32_t    s_hold_us, s_hog_us;   /* сценарій інверсії */
static uint32_t    s_work_per_us = 8U;    /* ітерацій work() на мкс, калібрується */

/* Знімок лічильників часу задач на момент RESET: TASKS показує частки від цього моменту. */
static TaskStatus_t s_ts[MAX_TASKS];
static uint32_t     s_rt0[MAX_TASKS + 1U];
static uint32_t     s_t0_us;

extern volatile uint32_t g_rtos_switches;
static uint32_t s_sw0;
perf_stat_t g_rtos_tick = { .name = "tick" }; /* заповнює хук тіку (Rtos/rtos_port.c) */

/* ---- Робота на процесорі заданої тривалості (не залежить від витіснення) ---------------- */
static void work(uint32_t us)
{
    volatile uint32_t n = us * s_work_per_us;
    while (n != 0U) {
        n--;
    }
}

static void work_calibrate(void)
{
    /* Переривання в цей момент уже заборонені (створено задачі, планувальник ще не запущено),
     * тому калібруємо коротко (< 1 мс): лічильник тактів бачить лише один перезапуск TIM14. */
    uint32_t t0 = platform_cycles();
    uint32_t dt;
    s_work_per_us = 8U;
    work(200U);
    dt = (platform_cycles() - t0) / g_app_cpu; /* мкс на 1600 ітерацій */
    if (dt != 0U) {
        s_work_per_us = 1600U / dt;
        if (s_work_per_us == 0U) {
            s_work_per_us = 1U;
        }
    }
}

/* ---- Замки ------------------------------------------------------------------------------ */
static void uart_lock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreTake(s_uart, portMAX_DELAY);
    }
}

static void uart_unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreGive(s_uart);
    }
}

static SemaphoreHandle_t s_bus_held; /* яким об'єктом захоплено шину зараз */

int app_sched_bus_take(void)
{
    SemaphoreHandle_t m = s_lock_sem ? s_i2c_sem : s_i2c;
    uint32_t t0 = platform_cycles();
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        s_bus_held = 0;
        return 1; /* самоперевірка до старту планувальника */
    }
    if (xSemaphoreTake(m, pdMS_TO_TICKS(BUS_TIMEOUT_MS)) != pdTRUE) {
        s_bus_timeouts++;
        return 0;
    }
    perf_add(&s_bus_wait, platform_cycles() - t0, g_app_cpu);
    s_bus_held = m;
    return 1;
}

void app_sched_bus_give(void)
{
    if (s_bus_held != 0) {
        SemaphoreHandle_t m = s_bus_held;
        s_bus_held = 0;
        (void)xSemaphoreGive(m);
    }
}

/* ---- Переривання: лише розбудити задачу ---------------------------------------------- */
void platform_button_hook(void)
{
    BaseType_t woken = pdFALSE;
    if (s_h_btn != 0) {
        s_btn_hooks++;
        vTaskNotifyGiveFromISR(s_h_btn, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

void platform_uart_line_hook(void)
{
    BaseType_t woken = pdFALSE;
    if (s_h_cmd != 0) {
        vTaskNotifyGiveFromISR(s_h_cmd, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

/* ---- Задачі ----------------------------------------------------------------------------- */
/* Задачу btn будять два джерела: переривання кнопки і (у вимірі CSW) задача cmd. Щоб не
 * тягнути у flash загальний механізм сповіщень з бітами, використано лічильне сповіщення,
 * а джерело розрізняє прапорець s_csw_t0 (не 0 - вимір CSW). */
static void task_btn(void *arg)
{
    (void)arg;
    for (;;) {
        s_btn_stage = 1U;
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_csw_t0 != 0U) {
            perf_add(&s_csw, platform_cycles() - s_csw_t0, g_app_cpu);
            s_csw_t0 = 0U;
            continue;
        }
        s_btn_wakes++;
        s_btn_stage = 2U;
        vTaskDelay(pdMS_TO_TICKS(BTN_SETTLE_MS) ? pdMS_TO_TICKS(BTN_SETTLE_MS) : 1U);
        s_btn_stage = 3U;
        /* Скидання лічильника без ulTaskNotifyTake(..., 0): та з нульовим тайм-аутом
         * ставить задачі стан "чекає сповіщення", хоча задача виконується. */
        if (ulTaskNotifyValueClear(NULL, 0xFFFFFFFFU) != 0U) {
            s_btn_extra++; /* ще одне сповіщення за час паузи */
        }
        if (s_csw_t0 == 0U) {
            uint32_t since = platform_cycles() - platform_button_burst_time();
            if (since > s_btn_settle_max) {
                s_btn_settle_max = since;
            }
            s_btn_stage = 4U;
            if (app_run_task(T_BTN, app_button_burst, platform_millis()) == 0U) {
                s_btn_released++;
            }
        }
    }
}

static void task_imu(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    for (;;) {
        TickType_t per = pdMS_TO_TICKS(app_period_ms());
        if (per == 0U) {
            per = 1U; /* при тіку 100 Гц 5 мс = 0 тіків: найменший можливий період - 1 тік */
        }
        if (xTaskDelayUntil(&last, per) == pdFALSE) {
            /* Період уже минув (перевантаження, напр. FAULT 2: кожне читання чекає 50 мс).
             * Без паузи imu з найвищим робочим пріоритетом займала б CPU повністю, і cmd не
             * отримала б навіть команду FAULT 0. Віддаємо один тік і починаємо відлік заново. */
            s_imu_overruns++;
            vTaskDelay(1);
            last = xTaskGetTickCount();
        }
        (void)app_run_task(T_IMU, app_imu_run, platform_millis()); /* джитер - на початку */
    }
}

static void task_cmd(void *arg)
{
    (void)arg;
    out("READY\r\n");
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (app_run_task(T_CMD, app_cmd_poll, platform_millis()) != 0U) {
        }
    }
}

static void task_traj(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    TickType_t per = pdMS_TO_TICKS(20);
    (void)arg;
    if (per == 0U) {
        per = 1U;
    }
    for (;;) {
        uint32_t now;
        vTaskDelayUntil(&last, per);
        now = platform_millis();
        (void)app_run_task(T_TRAJ, app_traj_poll, now);
        (void)app_run_task(T_ADC, app_adc_poll, now);
    }
}

static void load_update(void)
{
    uint32_t t = platform_time_us();
    uint32_t idle = ulTaskGetIdleRunTimeCounter();
    uint32_t win = t - s_win_t0;
    if (win >= 900000U) {
        uint32_t idle_pct = (idle - s_idle_last) / (win / 100U);
        uint32_t pct = (idle_pct > 100U) ? 0U : 100U - idle_pct;
        g_app_load_last = pct;
        if (pct > g_app_load_max) {
            g_app_load_max = pct;
        }
        s_idle_last = idle;
        s_win_t0 = t;
    }
}

static void task_log(void *arg)
{
    app_event_t e;
    (void)arg;
    for (;;) {
        if (xQueueReceive(s_logq, &e, pdMS_TO_TICKS(100)) == pdTRUE) {
            app_print_event(&e);
        }
        uint32_t now = platform_millis();
        load_update();
        (void)app_run_task(T_LED, app_led_poll, now);
        (void)app_run_task(T_LOG, app_log_poll, now);
    }
}

static void task_dump(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        app_dump();
    }
}

/* Службова задача низького пріоритету, що теж працює з шиною: у сценарії інверсії (HOLD n)
 * кожні 100 мс читає температуру MPU-6050 і тримає шину ще n мс роботи процесора (повільна
 * операція під замком). Без HOLD задача лише спить, щоб не змінювати навантаження в S1-S3. */
static void task_hk(void *arg)
{
    static const uint8_t reg = 0x41U; /* TEMP_OUT_H */
    uint8_t d[2];
    const i2c_bus_t *bus = platform_i2c_bus();
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (s_hold_us == 0U) {
            continue;
        }
        uint32_t t0 = platform_cycles();
        if (app_sched_bus_take()) {
            if (bus->write(bus->ctx, 0x68U, &reg, 1U) == 0) {
                (void)bus->read(bus->ctx, 0x68U, d, 2U);
            }
            work(s_hold_us);
            app_sched_bus_give();
        }
        perf_add(&s_hk_stat, platform_cycles() - t0, g_app_cpu);
    }
}

/* Навантаження середнього пріоритету (HOG n): n мкс роботи, 2 мс паузи. */
static void task_hog(void *arg)
{
    (void)arg;
    for (;;) {
        if (s_hog_us != 0U) {
            work(s_hog_us);
            vTaskDelay(pdMS_TO_TICKS(2) ? pdMS_TO_TICKS(2) : 1U);
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

/* ---- Те, що потрібно app.c ------------------------------------------------------------- */
const char *app_sched_name(void) { return "freertos"; }

/* READY друкує задача cmd, коли планувальник уже працює. Якщо надрукувати його в app_init,
 * сценарій одразу шле команди, а між створенням першої задачі і стартом планувальника
 * переривання заборонені: байти UART губляться через переповнення (журнал, проблема 9). */
void app_sched_ready(void) {}

static void snapshot_runtime(void)
{
    UBaseType_t i;
    UBaseType_t n = uxTaskGetSystemState(s_ts, MAX_TASKS, 0);
    for (i = 0; i < n; i++) {
        if (s_ts[i].xTaskNumber <= MAX_TASKS) {
            s_rt0[s_ts[i].xTaskNumber] = s_ts[i].ulRunTimeCounter;
        }
    }
    s_t0_us = platform_time_us();
    s_sw0 = g_rtos_switches;
}

void app_sched_reset(void)
{
    perf_reset(&s_bus_wait);
    perf_reset(&s_csw);
    perf_reset(&s_hk_stat);
    perf_reset(&g_rtos_tick);
    s_bus_timeouts = 0;
    s_imu_overruns = 0;
    s_q_sent = s_q_lost = s_q_max = 0;
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        snapshot_runtime();
        s_idle_last = ulTaskGetIdleRunTimeCounter();
        s_win_t0 = platform_time_us();
    }
}

void app_sched_dump_request(void)
{
    xTaskNotifyGive(s_h_dump); /* cmd одразу вільна; DUMP виконується на найнижчому пріоритеті */
}

void app_sched_event(const app_event_t *e)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        app_print_event(e);
        return;
    }
    if (xQueueSend(s_logq, e, 0) == pdTRUE) {
        UBaseType_t used = uxQueueMessagesWaiting(s_logq);
        s_q_sent++;
        if (used > s_q_max) {
            s_q_max = used;
        }
    } else {
        s_q_lost++;
    }
}

static char state_char(eTaskState st)
{
    static const char k[] = "XRBSDI"; /* Running, Ready, Blocked, Suspended, Deleted, Invalid */
    return ((unsigned)st < sizeof k - 1U) ? k[st] : '?';
}

static uint16_t stack_size_words(const char *name)
{
    static const struct { char c0, c1; uint16_t w; } k[] = {
        { 'b', 't', STK_BTN }, { 'i', 'm', STK_IMU }, { 'c', 'm', STK_CMD }, { 't', 'r', STK_TRAJ },
        { 'h', 'o', STK_HOG }, { 'l', 'o', STK_LOG }, { 'd', 'u', STK_DUMP }, { 'h', 'k', STK_HK },
        { 'I', 'D', configMINIMAL_STACK_SIZE },
    };
    unsigned i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (name[0] == k[i].c0 && name[1] == k[i].c1) {
            return k[i].w;
        }
    }
    return 0;
}

static void print_tasks(void)
{
    UBaseType_t i;
    UBaseType_t n = uxTaskGetSystemState(s_ts, MAX_TASKS, 0);
    uint32_t total = platform_time_us() - s_t0_us;
    if (total == 0U) {
        total = 1U;
    }
    for (i = 0; i < n; i++) {
        uint32_t num = s_ts[i].xTaskNumber;
        uint32_t rt = s_ts[i].ulRunTimeCounter - ((num <= MAX_TASKS) ? s_rt0[num] : 0U);
        out("TASK name=%s prio=%lu state=%c run_us=%lu pct_x10=%lu stack_free_w=%u stack_w=%u\r\n",
            s_ts[i].pcTaskName, (unsigned long)s_ts[i].uxCurrentPriority,
            state_char(s_ts[i].eCurrentState), (unsigned long)rt,
            (unsigned long)(rt / (total / 1000U + 1U)), (unsigned)s_ts[i].usStackHighWaterMark,
            stack_size_words(s_ts[i].pcTaskName));
    }
    out("OS tick_hz=%lu switches=%lu window_us=%lu imu_overruns=%lu create_fail=%d\r\n",
        (unsigned long)configTICK_RATE_HZ, (unsigned long)(g_rtos_switches - s_sw0),
        (unsigned long)total, (unsigned long)s_imu_overruns, s_create_fail);
}

static void print_heap(void)
{
    /* heap_1: пам'ять лише виділяється (усі об'єкти створюються на старті), тож поточний
     * вільний залишок і є мінімальним за весь час. */
    out("HEAP free=%u min_ever_free=%u total=%u\r\n", (unsigned)xPortGetFreeHeapSize(),
        (unsigned)xPortGetFreeHeapSize(), (unsigned)configTOTAL_HEAP_SIZE);
}

static void stat(const char *kind, const perf_stat_t *s)
{
    out("%s name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n", kind, s->name,
        (unsigned long)s->n, (unsigned long)(s->min_cyc / g_app_cpu), (unsigned long)perf_avg_us(s),
        (unsigned long)(s->max_cyc / g_app_cpu));
}

void app_sched_stats_extra(void)
{
    print_tasks();
    print_heap();
    stat("LAT", &s_bus_wait);
    stat("LAT", &s_csw);
    stat("STAT", &s_hk_stat);
    stat("STAT", &g_rtos_tick);
    out("BUS lock=%s timeouts=%lu hold_us=%lu hog_us=%lu\r\n", s_lock_sem ? "semaphore" : "mutex",
        (unsigned long)s_bus_timeouts, (unsigned long)s_hold_us, (unsigned long)s_hog_us);
    out("BTNRT wakes=%lu released_at_check=%lu extra_notify=%lu settle_max_us=%lu\r\n",
        (unsigned long)s_btn_wakes, (unsigned long)s_btn_released, (unsigned long)s_btn_extra,
        (unsigned long)(s_btn_settle_max / g_app_cpu));
    {
        rtos_where_t w;
        rtos_task_where(s_h_btn, &w);
        out("BTNTCB hooks=%lu stage=%u list=%c rp=%u ev=%c prio=%u base=%u top=%u rlen=%u plen=%u "
            "nst=%u nval=%lu item=%lu tick=%lu next=%lu susp=%u cur=%u topfix=%lu topfix_prio=%u\r\n",
            (unsigned long)s_btn_hooks, s_btn_stage, w.list, w.ready_prio, w.event, w.prio,
            w.base_prio, w.top_ready, w.ready_len, w.pending_len, w.notify_state,
            (unsigned long)w.notify_value, (unsigned long)w.item_value, (unsigned long)w.tick,
            (unsigned long)w.next_unblock, w.suspended, w.is_current,
            (unsigned long)g_rtos_top_fix, g_rtos_top_fix_prio);
    }
    out("QUEUE name=log len=%u sent=%lu lost=%lu max_used=%lu\r\n", LOGQ_LEN,
        (unsigned long)s_q_sent, (unsigned long)s_q_lost, (unsigned long)s_q_max);
}

static int ovf(int depth)
{
    volatile uint8_t buf[32];
    buf[0] = (uint8_t)depth;
    buf[31] = (uint8_t)depth;
    if (depth <= 0) {
        return buf[0];
    }
    return ovf(depth - 1) + buf[31];
}

int app_sched_cmd(const cmd_t *c, uint32_t now)
{
    (void)now;
    switch (c->id) {
    case CMD_TASKS:
        print_tasks();
        break;
    case CMD_STACK: {
        UBaseType_t i;
        UBaseType_t n = uxTaskGetSystemState(s_ts, MAX_TASKS, 0);
        for (i = 0; i < n; i++) {
            out("STACK task=%s free_min_words=%u size_words=%u\r\n", s_ts[i].pcTaskName,
                (unsigned)s_ts[i].usStackHighWaterMark, stack_size_words(s_ts[i].pcTaskName));
        }
        out("STACK task=MSP used=%lu reserved=%lu\r\n", (unsigned long)platform_stack_used(),
            (unsigned long)platform_stack_reserved());
        break;
    }
    case CMD_HEAP:
        print_heap();
        break;
    case CMD_HOLD:
        s_hold_us = c->has_arg && c->arg > 0 ? (uint32_t)c->arg * 1000U : 0U;
        out("OK HOLD %lu\r\n", (unsigned long)(s_hold_us / 1000U));
        break;
    case CMD_HOG:
        s_hog_us = c->has_arg && c->arg > 0 ? (uint32_t)c->arg * 1000U : 0U;
        out("OK HOG %lu\r\n", (unsigned long)(s_hog_us / 1000U));
        break;
    case CMD_LOCK:
        s_lock_sem = c->has_arg && c->arg == 1;
        out("OK LOCK %s\r\n", s_lock_sem ? "semaphore" : "mutex");
        break;
    case CMD_STARVE: {
        /* Сценарій голодування: задача cmd (пріоритет 5) не блокується n мс - активно чекає
         * прапорця. Усі задачі з нижчим пріоритетом і IDLE у цей час не виконуються. */
        uint32_t t0 = platform_cycles();
        uint32_t n = (c->has_arg && c->arg > 0) ? (uint32_t)c->arg : 0U;
        out("EVT t_us=%lu name=starve_start ms=%lu\r\n", (unsigned long)platform_time_us(),
            (unsigned long)n);
        while ((platform_cycles() - t0) < n * 1000U * g_app_cpu) {
        }
        out("EVT t_us=%lu name=starve_end\r\n", (unsigned long)platform_time_us());
        break;
    }
    case CMD_QFLOOD: {
        /* Сценарій вичерпання черги: cmd (5) кладе n подій у чергу задачі log (2) без
         * очікування. Поки cmd працює, log не виконується - черга заповнюється. */
        uint32_t i;
        uint32_t n = (c->has_arg && c->arg > 0) ? (uint32_t)c->arg : 0U;
        uint32_t lost0 = s_q_lost;
        app_event_t e;
        for (i = 0; i < n; i++) {
            UBaseType_t used;
            e.kind = EV_QTEST;
            e.t = platform_time_us();
            e.a = (uint16_t)i;
            e.b = 0;
            if (xQueueSend(s_logq, &e, 0) == pdTRUE) {
                s_q_sent++;
            } else {
                s_q_lost++;
            }
            used = uxQueueMessagesWaiting(s_logq);
            if (used > s_q_max) {
                s_q_max = used;
            }
        }
        out("QFLOOD n=%lu lost=%lu len=%u\r\n", (unsigned long)n, (unsigned long)(s_q_lost - lost0),
            LOGQ_LEN);
        break;
    }
    case CMD_ALLOC: {
        uint32_t n = (c->has_arg && c->arg > 0) ? (uint32_t)c->arg : 0U;
        void *p = pvPortMalloc(n);
        out("ALLOC n=%lu ok=%d free=%u\r\n", (unsigned long)n, p != 0, (unsigned)xPortGetFreeHeapSize());
        break;
    }
    case CMD_OVF: {
        /* Сценарій переповнення стека: рекурсія, кожен рівень ~48 байт стека задачі cmd. */
        int depth = (c->has_arg && c->arg > 0) ? (int)(c->arg / 48) : 0;
        out("EVT t_us=%lu name=ovf_start bytes=%ld\r\n", (unsigned long)platform_time_us(),
            (long)c->arg);
        out("OVF r=%d\r\n", ovf(depth));
        break;
    }
    case CMD_CSW: {
        /* Вартість перемикання: від xTaskNotify у cmd (5) до першої інструкції btn (7). */
        unsigned i;
        perf_reset(&s_csw);
        for (i = 0; i < CSW_ROUNDS; i++) {
            s_csw_t0 = platform_cycles() | 1U; /* | 1: ніколи не 0 (0 означає «не CSW») */
            xTaskNotifyGive(s_h_btn);
        }
        stat("LAT", &s_csw);
        break;
    }
    default:
        return 0;
    }
    return 1;
}

/* ---- Старт ------------------------------------------------------------------------------ */
static void create(TaskFunction_t fn, const char *name, uint16_t words, UBaseType_t prio, TaskHandle_t *h)
{
    if (xTaskCreate(fn, name, words, 0, prio, h) != pdPASS) {
        s_create_fail++;
    }
}

void app_run(void)
{
    /* Самоперевірка (app_init) уже виконана: до першого створення об'єкта ядра переривання
     * дозволені, і тайм-аути HAL працюють. Після нього FreeRTOS тримає переривання
     * забороненими до запуску планувальника. */
    s_uart = xSemaphoreCreateMutex();
    s_i2c = xSemaphoreCreateMutex();
    s_i2c_sem = xSemaphoreCreateBinary();
    if (s_i2c_sem != 0) {
        (void)xSemaphoreGive(s_i2c_sem);
    }
    s_logq = xQueueCreate(LOGQ_LEN, sizeof(app_event_t));
    if (s_uart == 0 || s_i2c == 0 || s_i2c_sem == 0 || s_logq == 0) {
        s_create_fail++;
    }

    create(task_btn, "btn", STK_BTN, PRIO_BTN, &s_h_btn);
    create(task_imu, "imu", STK_IMU, PRIO_IMU, 0);
    create(task_cmd, "cmd", STK_CMD, PRIO_CMD, &s_h_cmd);
    create(task_traj, "traj", STK_TRAJ, PRIO_TRAJ, 0);
    create(task_hog, "hog", STK_HOG, PRIO_HOG, 0);
    create(task_log, "log", STK_LOG, PRIO_LOG, 0);
    create(task_dump, "dump", STK_DUMP, PRIO_DUMP, &s_h_dump);
    create(task_hk, "hk", STK_HK, PRIO_HK, 0);
    work_calibrate();

    if (s_create_fail != 0) {
        /* Друк напряму: м'ютекса UART може не бути (сценарій «вичерпання heap»). */
        platform_uart_puts_raw("EVT name=rtos_create_failed\r\n");
    }
    if (s_uart != 0) {
        out_set_lock(uart_lock, uart_unlock);
    }
    s_t0_us = platform_time_us();
    s_win_t0 = s_t0_us;
    vTaskStartScheduler(); /* не повертається, якщо вистачило пам'яті на задачу IDLE */
    platform_uart_puts_raw("FATAL scheduler did not start\r\n");
    for (;;) {
    }
}
