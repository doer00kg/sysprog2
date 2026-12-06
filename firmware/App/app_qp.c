/**
 * @file app_qp.c
 * @brief Модель виконання ЛР5: активні об'єкти QP/C 8.1.6 поверх FreeRTOS (make VARIANT=qpc).
 *
 * Логіка продукту і вимірювальний код ті самі, що в super loop і FreeRTOS (app.c); тут лише
 * організація виконання: кожен AO - машина станів у своїй задачі FreeRTOS, яку створює порт
 * QP. AO не блокуються, час відміряють часові події QTimeEvt, взаємодія - лише подіями.
 *
 *  AO       Пріор.  Стани                        Що робить
 *  Btn        7     active{idle, settling}       реакція на кнопку (FR-08)
 *  Imu        6     active{serving, fault}       власник шини I2C: датчик, фільтр, серво
 *                                                (FR-03...06, FR-10); запити Hk до шини
 *  Console    4     active{idle, dumping}        власник UART TX: команди, [LOG], події, DUMP
 *  Traj       3     running                      запис/відтворення (FR-11/12), АЦП (FR-07);
 *                                                у сценарії інверсії - навантаження середнього
 *                                                пріоритету (HOG n)
 *  Hk         1     active{idle, waiting}        сценарій інверсії: службове читання шини;
 *                                                фоновий темп DUMP (PACE → DUMP_STEP)
 *
 * Шиною I2C користуються лише датчик (кожні 5 мс) і Hk (сценарій інверсії), тому власником
 * шини є сам AO датчика: окремий AO Bus додавав два перемикання і дві динамічні події на
 * кожен відлік (~1 мс), і при періоді 5 мс Imu не встигав (журнал проблем).
 * Задачі ЛР4 cmd, log і dump об'єднано в Console: усі три друкують в UART, а у UART TX має бути
 * один власник. Довгу операцію DUMP Console виконує по одному рядку за крок (DUMP_STEP); наступний
 * крок повертає найнижчий за пріоритетом Hk, тож DUMP іде у фоні, як задача dump у ЛР4.
 * Файл не використовує API FreeRTOS: усе потрібне від ядра - у bsp.c.
 */
#include "app_qp.h"
#include "app.h"
#include "app_sched.h"
#include "bsp.h"
#include "platform.h"
#include "out.h"

/* ---- Пріоритети, стеки (слів), черги (подій) --------------------------------------------- */
#define PRIO_HK       1U
#define PRIO_TRAJ     3U
#define PRIO_CONSOLE  4U
#define PRIO_IMU      6U
#define PRIO_BTN      7U

#define STK_BTN       112U
#define STK_IMU       160U
#define STK_CONSOLE   224U
#define STK_TRAJ      112U
#define STK_HK        80U

#define QLEN_BTN      6U
#define QLEN_IMU      6U    /* TICK одноразовий: у черзі щонайбільше TICK, RETRY і запит Hk */
#define QLEN_CONSOLE  16U
#define QLEN_TRAJ     32U   /* STATS (~400 мс на пріоритеті 4) - ~20 TRAJ_TICK у черзі */
#define QLEN_HK       8U

#define BTN_SETTLE_MS 4U    /* дребезг у Wokwi триває до 2,4 мс (ЛР3) */
#define BUS_FAIL_MAX  3U    /* збоїв поспіль до переходу Imu у fault */
#define BUS_RETRY_MS  100U
#define TRAJ_MS       20U
#define LOG_TICK_MS   100U
#define HK_MS         100U
#define HOG_PAUSE_MS  2U
#define MARGIN_LINE   4U    /* лишити місце в черзі Console для часових подій і DUMP_STEP */
#define MARGIN_PRINT  3U

/* ---- Події з параметрами ------------------------------------------------------------------ */
typedef struct {
    QEvt     super;
    QActive *client;   /* кому відповісти BUS_DONE */
    uint32_t t_req;    /* такти на момент запиту: очікування шини */
    uint32_t hold_us;  /* утримання шини (сценарій інверсії) */
} BusReqEvt;

typedef struct {
    QEvt     super;
    uint32_t wait_cyc; /* від запиту до початку обміну - аналог очікування м'ютекса ЛР4 */
    int8_t   ok;       /* 1 - виконано, 0 - помилка обміну, -1 - шина у fault */
} BusDoneEvt;

typedef struct {
    QEvt        super;
    app_event_t ev;
} PrintEvt;

typedef struct {
    QEvt     super;
    uint32_t us;
} CfgEvt;

/* ---- Метрики (вимірювальні лічильники - виняток з правила «немає спільних змінних») ------- */
static perf_stat_t s_bus_wait = { .name = "bus_wait" }; /* Hk: від BUS_REQ до початку обміну */
static perf_stat_t s_bus_rt   = { .name = "bus_rt" };   /* Hk: від BUS_REQ до BUS_DONE */
static perf_stat_t s_hk_stat  = { .name = "hk" };
extern perf_stat_t g_rtos_tick; /* bsp.c */
static uint32_t s_imu_overruns, s_bus_fault_enter, s_bus_fault_replies;
static uint32_t s_print_sent, s_print_lost;
static uint32_t s_hold_us, s_hog_us; /* лише для рядка BUS у STATS */
uint32_t g_qp_isr_lost;

static const mpu6050_raw_t k_raw0 = { 0, 0, 0, 0, 0, 0, 0 };

/* ---- Робота на процесорі заданої тривалості (як у ЛР4, не залежить від витіснення) ------- */
static uint32_t s_work_per_us = 8U;

static void work(uint32_t us)
{
    volatile uint32_t n = us * s_work_per_us;
    while (n != 0U) {
        n--;
    }
}

static void work_calibrate(void)
{
    uint32_t t0 = platform_cycles();
    uint32_t dt;
    s_work_per_us = 8U;
    work(200U);
    dt = (platform_cycles() - t0) / g_app_cpu;
    if (dt != 0U) {
        s_work_per_us = 1600U / dt;
        if (s_work_per_us == 0U) {
            s_work_per_us = 1U;
        }
    }
}

static void post_cfg(QActive *ao, uint32_t us)
{
    CfgEvt *c = Q_NEW(CfgEvt, CFG_SIG);
    c->us = us;
    QACTIVE_POST(ao, &c->super, (void *)0);
}

/* ========================================================================================= */
/* Btn: реакція на кнопку. EXTI будить на початку пачки фронтів; після паузи на дребезг     */
/* рівень стабільний: натиснуто - реакція, ні - це було відпускання.                        */
/* ========================================================================================= */
typedef struct {
    QActive  super;
    QTimeEvt settle;
} Btn;

static Btn l_btn;
QActive * const AO_Btn = &l_btn.super;

static QState Btn_initial(Btn * const me, void const * const par);
static QState Btn_active(Btn * const me, QEvt const * const e);
static QState Btn_idle(Btn * const me, QEvt const * const e);
static QState Btn_settling(Btn * const me, QEvt const * const e);

static QState Btn_initial(Btn * const me, void const * const par)
{
    (void)par;
    return Q_TRAN(&Btn_idle);
}

/* Суперстан: спільна реакція для idle і settling - подія, яку жоден підстан не обробив,
 * тут явно ігнорується (місце для спільних переходів, напр. скидання). */
static QState Btn_active(Btn * const me, QEvt const * const e)
{
    (void)e;
    return Q_SUPER(&QHsm_top);
}

static QState Btn_idle(Btn * const me, QEvt const * const e)
{
    switch (e->sig) {
    case BUTTON_SIG:
        return Q_TRAN(&Btn_settling);
    default:
        break;
    }
    return Q_SUPER(&Btn_active);
}

static QState Btn_settling(Btn * const me, QEvt const * const e)
{
    switch (e->sig) {
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->settle, bsp_ms_to_ticks(BTN_SETTLE_MS), 0U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->settle);
        return Q_HANDLED();
    case BUTTON_SIG: /* ще одна пачка фронтів під час паузи: та сама подія кнопки */
        return Q_HANDLED();
    case SETTLE_SIG:
        (void)app_run_task(T_BTN, app_button_burst, platform_millis());
        return Q_TRAN(&Btn_idle);
    default:
        break;
    }
    return Q_SUPER(&Btn_active);
}

/* ========================================================================================= */
/* Imu: власник шини I2C і датчика. Кожен TICK - читання, фільтр, серво; запити інших AO    */
/* до шини (BUS_REQ від Hk) виконуються між відліками, по одному (RTC), без м'ютекса.      */
/* Пріоритет власника вищий за пріоритети клієнтів: запит обслуговується одразу.            */
/* ========================================================================================= */
typedef struct {
    QActive  super;
    QTimeEvt tick;
    QTimeEvt retry;
    uint32_t nom;      /* номінальний момент наступного TICK, тіки ОС */
    uint8_t  fails;
} Imu;

static Imu l_imu;
QActive * const AO_Imu = &l_imu.super;

static QState Imu_initial(Imu * const me, void const * const par);
static QState Imu_active(Imu * const me, QEvt const * const e);
static QState Imu_serving(Imu * const me, QEvt const * const e);
static QState Imu_fault(Imu * const me, QEvt const * const e);

/* Наступний TICK - одноразова часова подія на номінальний момент nom = nom + період, як
 * xTaskDelayUntil у ЛР4. Якщо відлік тривав довше за період (тайм-аут шини, HOLD, BURN),
 * момент уже минув: період пропущено, наступний TICK - через 1 тік (як затримка в 1 тік у ЛР4).
 * У черзі ніколи немає більше одного TICK, тож довгі кроки не накопичують подій. */
static void imu_schedule(Imu * const me)
{
    uint32_t now = bsp_ticks();
    me->nom += bsp_ms_to_ticks(app_period_ms());
    if ((int32_t)(me->nom - now) <= 0) {
        s_imu_overruns++;
        me->nom = now + 1U;
    }
    QTimeEvt_armX(&me->tick, me->nom - now, 0U);
}

static void bus_reply(BusReqEvt const *rq, int ok, uint32_t wait)
{
    BusDoneEvt *d = Q_NEW(BusDoneEvt, BUS_DONE_SIG);
    d->wait_cyc = wait;
    d->ok = (int8_t)ok;
    QACTIVE_POST(rq->client, &d->super, AO_Imu);
}

/* Службове читання температури MPU-6050 і утримання шини hold_us (сценарій інверсії). */
static int bus_temp(uint32_t hold_us)
{
    static const uint8_t reg = 0x41U; /* TEMP_OUT_H */
    uint8_t d[2];
    const i2c_bus_t *bus = platform_i2c_bus();
    int r = (bus->write(bus->ctx, 0x68U, &reg, 1U) == 0) && (bus->read(bus->ctx, 0x68U, d, 2U) == 0);
    work(hold_us);
    return r;
}

static QState Imu_initial(Imu * const me, void const * const par)
{
    (void)par;
    me->nom = bsp_ticks();
    me->fails = 0U;
    imu_schedule(me);
    return Q_TRAN(&Imu_serving);
}

/* Суперстан: обслуговування запитів до шини - спільне; fault його перевизначає. */
static QState Imu_active(Imu * const me, QEvt const * const e)
{
    switch (e->sig) {
    case BUS_REQ_SIG: {
        BusReqEvt const *rq = Q_EVT_CAST(BusReqEvt);
        uint32_t wait = platform_cycles() - rq->t_req;
        bus_reply(rq, bus_temp(rq->hold_us), wait);
        return Q_HANDLED();
    }
    default:
        break;
    }
    return Q_SUPER(&QHsm_top);
}

static QState Imu_serving(Imu * const me, QEvt const * const e)
{
    switch (e->sig) {
    case TICK_SIG: {
        mpu6050_raw_t raw = k_raw0;
        int r = 0;
        uint32_t now = platform_millis();
        uint32_t t0 = platform_cycles();
        app_imu_begin(now); /* джитер - на початку обробки TICK, як у ЛР4 */
        if (app_imu_sensor_ok()) {
            r = app_imu_read(&raw);
        }
        app_imu_finish(now, &raw, r);
        perf_add(&g_app_task[T_IMU], platform_cycles() - t0, g_app_cpu);
        imu_schedule(me);
        if (r || !app_imu_sensor_ok()) {
            me->fails = 0U;
        } else if (++me->fails >= BUS_FAIL_MAX) {
            return Q_TRAN(&Imu_fault);
        }
        return Q_HANDLED();
    }
    default:
        break;
    }
    return Q_SUPER(&Imu_active);
}

/* Шина в аварійному стані: обміну немає, клієнти одразу отримують помилку, ніхто не чекає
 * тайм-аутів; раз на BUS_RETRY_MS Imu перевіряє шину і повертається в serving. */
static QState Imu_fault(Imu * const me, QEvt const * const e)
{
    switch (e->sig) {
    case Q_ENTRY_SIG:
        s_bus_fault_enter++;
        QTimeEvt_armX(&me->retry, bsp_ms_to_ticks(BUS_RETRY_MS), 0U);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        (void)QTimeEvt_disarm(&me->retry);
        return Q_HANDLED();
    case TICK_SIG: /* відлік без обміну: помилка, серво в нейтралі (FR-02) */
        app_imu_begin(platform_millis());
        app_imu_finish(platform_millis(), &k_raw0, -1);
        imu_schedule(me);
        return Q_HANDLED();
    case BUS_REQ_SIG: {
        BusReqEvt const *rq = Q_EVT_CAST(BusReqEvt);
        s_bus_fault_replies++;
        bus_reply(rq, -1, platform_cycles() - rq->t_req);
        return Q_HANDLED();
    }
    case RETRY_SIG: {
        mpu6050_raw_t raw;
        if (app_imu_read(&raw)) {
            me->fails = 0U;
            return Q_TRAN(&Imu_serving);
        }
        return Q_TRAN(&Imu_fault); /* exit + entry: новий інтервал перевірки */
    }
    default:
        break;
    }
    return Q_SUPER(&Imu_active);
}

/* ========================================================================================= */
/* Console: власник UART TX. Команди, [LOG] і світлодіод, події від інших AO, DUMP.         */
/* ========================================================================================= */
typedef struct {
    QActive  super;
    QTimeEvt log_tick;
    unsigned dump_i;
    uint8_t  dumping;
    uint8_t  dump_req;
    uint8_t  dump_again;
} Console;

static Console l_console;
QActive * const AO_Console = &l_console.super;

static const QEvt k_start     = QEVT_INITIALIZER(START_SIG);
static const QEvt k_dump_step = QEVT_INITIALIZER(DUMP_STEP_SIG);
static const QEvt k_pace      = QEVT_INITIALIZER(PACE_SIG);

static QState Console_initial(Console * const me, void const * const par);
static QState Console_active(Console * const me, QEvt const * const e);
static QState Console_idle(Console * const me, QEvt const * const e);
static QState Console_dumping(Console * const me, QEvt const * const e);

static QState Console_initial(Console * const me, void const * const par)
{
    uint32_t t = bsp_ms_to_ticks(LOG_TICK_MS);
    (void)par;
    QTimeEvt_armX(&me->log_tick, t, 0U);
    /* READY - лише коли планувальник працює і команди приймаються (журнал ЛР4, № 9) */
    QACTIVE_POST(&me->super, &k_start, me);
    return Q_TRAN(&Console_idle);
}

static QState Console_active(Console * const me, QEvt const * const e)
{
    switch (e->sig) {
    case START_SIG:
        bsp_snapshot_runtime();
        out("READY\r\n");
        return Q_HANDLED();
    case LINE_SIG: {
        uint32_t now = platform_millis();
        bsp_line_taken(); /* до розбору: рядок, що прийде під час розбору, дасть нову LINE */
        while (app_run_task(T_CMD, app_cmd_poll, now) != 0U) {
        }
        if (me->dump_req) { /* команда DUMP */
            me->dump_req = 0U;
            if (me->dumping) {
                me->dump_again = 1U;
            } else {
                return Q_TRAN(&Console_dumping);
            }
        }
        return Q_HANDLED();
    }
    case LOG_TICK_SIG: {
        uint32_t now = platform_millis();
        /* Одноразова подія, перезапуск у кожному кроці: поки Console виконує довгий крок
         * (STATS), періодична подія накопичувалась би в черзі і переповнила б її. */
        QTimeEvt_armX(&me->log_tick, bsp_ms_to_ticks(LOG_TICK_MS), 0U);
        bsp_load_update();
        (void)app_run_task(T_LED, app_led_poll, now);
        (void)app_run_task(T_LOG, app_log_poll, now);
        return Q_HANDLED();
    }
    case PRINT_SIG:
        app_print_event(&Q_EVT_CAST(PrintEvt)->ev);
        return Q_HANDLED();
    default:
        break;
    }
    return Q_SUPER(&QHsm_top);
}

static QState Console_idle(Console * const me, QEvt const * const e)
{
    switch (e->sig) {
    case DUMP_STEP_SIG: /* запізнілий крок після завершення DUMP: ігнорується */
        return Q_HANDLED();
    default:
        break;
    }
    return Q_SUPER(&Console_active);
}

static QState Console_dumping(Console * const me, QEvt const * const e)
{
    switch (e->sig) {
    case Q_ENTRY_SIG:
        me->dumping = 1U;
        me->dump_i = 0U;
        app_dump_begin();
        QACTIVE_POST(&me->super, &k_dump_step, me);
        return Q_HANDLED();
    case Q_EXIT_SIG:
        me->dumping = 0U;
        return Q_HANDLED();
    case DUMP_STEP_SIG:
        /* Один рядок за крок (~4 мс блокувального виводу). Наступний крок замовляє фоновий
         * Hk (пріоритет 1): PACE повертається DUMP_STEP лише тоді, коли Imu, Btn, Traj і
         * решта подій Console вже оброблені - DUMP іде у фоні, як задача dump (1) у ЛР4.
         * Самопублікація DUMP_STEP тримала б Console (4) готовою весь DUMP і Traj не
         * отримувала б процесор; пауза часовою подією в 1 тік давала довгі DUMP і зависання
         * (журнал ЛР5). Команди обробляються між рядками. */
        if (app_dump_step(&me->dump_i)) {
            QACTIVE_POST(AO_Hk, &k_pace, me);
            return Q_HANDLED();
        }
        app_dump_end();
        if (me->dump_again) {
            me->dump_again = 0U;
            return Q_TRAN(&Console_dumping);
        }
        return Q_TRAN(&Console_idle);
    default:
        break;
    }
    return Q_SUPER(&Console_active);
}

/* ========================================================================================= */
/* Traj: запис і відтворення траєкторії кожні 20 мс, потенціометр кожні 100 мс.            */
/* ========================================================================================= */
typedef struct {
    QActive  super;
    QTimeEvt tick;
    QTimeEvt hog_te;
    uint32_t hog_us;
} Traj;

static Traj l_traj;
QActive * const AO_Traj = &l_traj.super;

static QState Traj_initial(Traj * const me, void const * const par);
static QState Traj_running(Traj * const me, QEvt const * const e);

static QState Traj_initial(Traj * const me, void const * const par)
{
    uint32_t t = bsp_ms_to_ticks(TRAJ_MS);
    (void)par;
    me->hog_us = 0U;
    QTimeEvt_armX(&me->tick, t, 0U);
    return Q_TRAN(&Traj_running);
}

static QState Traj_running(Traj * const me, QEvt const * const e)
{
    switch (e->sig) {
    case TRAJ_TICK_SIG: { /* одноразова подія з перезапуском - як LOG_TICK у Console */
        uint32_t now = platform_millis();
        QTimeEvt_armX(&me->tick, bsp_ms_to_ticks(TRAJ_MS), 0U);
        (void)app_run_task(T_TRAJ, app_traj_poll, now);
        (void)app_run_task(T_ADC, app_adc_poll, now);
        return Q_HANDLED();
    }
    case CFG_SIG: /* HOG n: навантаження середнього пріоритету (сценарій інверсії) */
        me->hog_us = Q_EVT_CAST(CfgEvt)->us;
        (void)QTimeEvt_disarm(&me->hog_te);
        if (me->hog_us != 0U) {
            QTimeEvt_armX(&me->hog_te, 1U, 0U);
        }
        return Q_HANDLED();
    case HOG_TICK_SIG: /* n мкс роботи, 2 мс паузи */
        if (me->hog_us != 0U) {
            work(me->hog_us);
            QTimeEvt_armX(&me->hog_te, bsp_ms_to_ticks(HOG_PAUSE_MS), 0U);
        }
        return Q_HANDLED();
    default:
        break;
    }
    return Q_SUPER(&QHsm_top);
}

/* ========================================================================================= */
/* Hk: лише для сценарію інверсії (HOLD n) - низькопріоритетний клієнт шини.               */
/* ========================================================================================= */
typedef struct {
    QActive  super;
    QTimeEvt te;
    uint32_t hold_us;
    uint32_t t0;
} Hk;

static Hk l_hk;
QActive * const AO_Hk = &l_hk.super;

static QState Hk_initial(Hk * const me, void const * const par);
static QState Hk_active(Hk * const me, QEvt const * const e);
static QState Hk_idle(Hk * const me, QEvt const * const e);
static QState Hk_waiting(Hk * const me, QEvt const * const e);

static QState Hk_initial(Hk * const me, void const * const par)
{
    (void)par;
    me->hold_us = 0U; /* таймер не запущено: без HOLD Hk не навантажує тік */
    return Q_TRAN(&Hk_idle);
}

static QState Hk_active(Hk * const me, QEvt const * const e)
{
    switch (e->sig) {
    case CFG_SIG: {
        uint32_t t = bsp_ms_to_ticks(HK_MS);
        me->hold_us = Q_EVT_CAST(CfgEvt)->us;
        (void)QTimeEvt_disarm(&me->te);
        if (me->hold_us != 0U) {
            QTimeEvt_armX(&me->te, t, 0U);
        }
        return Q_HANDLED();
    }
    case PACE_SIG: /* фоновий темп DUMP: Hk отримує процесор останнім серед AO */
        QACTIVE_POST(AO_Console, &k_dump_step, me);
        return Q_HANDLED();
    case HK_TICK_SIG: /* у waiting: попередній запит ще не виконано - лише перезапуск */
        if (me->hold_us != 0U) {
            QTimeEvt_armX(&me->te, bsp_ms_to_ticks(HK_MS), 0U);
        }
        return Q_HANDLED();
    default:
        break;
    }
    return Q_SUPER(&QHsm_top);
}

static QState Hk_idle(Hk * const me, QEvt const * const e)
{
    switch (e->sig) {
    case HK_TICK_SIG: {
        BusReqEvt *rq;
        if (me->hold_us == 0U) {
            return Q_HANDLED(); /* HOLD 0: таймер більше не перезапускається */
        }
        QTimeEvt_armX(&me->te, bsp_ms_to_ticks(HK_MS), 0U);
        me->t0 = platform_cycles();
        rq = Q_NEW(BusReqEvt, BUS_REQ_SIG);
        rq->client = &me->super;
        rq->hold_us = me->hold_us;
        rq->t_req = me->t0;
        QACTIVE_POST(AO_Imu, &rq->super, me);
        return Q_TRAN(&Hk_waiting);
    }
    default:
        break;
    }
    return Q_SUPER(&Hk_active);
}

static QState Hk_waiting(Hk * const me, QEvt const * const e)
{
    switch (e->sig) {
    case BUS_DONE_SIG:
        perf_add(&s_bus_wait, Q_EVT_CAST(BusDoneEvt)->wait_cyc, g_app_cpu);
        perf_add(&s_bus_rt, platform_cycles() - me->t0, g_app_cpu);
        perf_add(&s_hk_stat, platform_cycles() - me->t0, g_app_cpu);
        return Q_TRAN(&Hk_idle);
    default:
        break;
    }
    return Q_SUPER(&Hk_active);
}

/* ========================================================================================= */
/* Те, що потрібно app.c                                                                     */
/* ========================================================================================= */
const char *app_sched_name(void) { return "qpc"; }

void app_sched_ready(void) {}

void app_sched_reset(void)
{
    perf_reset(&s_bus_wait);
    perf_reset(&s_bus_rt);
    perf_reset(&s_hk_stat);
    perf_reset(&g_rtos_tick);
    s_imu_overruns = 0U;
    s_bus_fault_enter = 0U;
    s_bus_fault_replies = 0U;
    s_print_sent = 0U;
    s_print_lost = 0U;
    g_qp_isr_lost = 0U;
    bsp_snapshot_runtime();
    bsp_reset_queues();
}

/* Викликається з exec_cmd у кроці Console: перехід у dumping - після розбору команд. */
void app_sched_dump_request(void)
{
    l_console.dump_req = 1U;
}

/* Подія для журналу: Btn і Traj не друкують самі - UART TX належить Console. */
void app_sched_event(const app_event_t *e)
{
    PrintEvt *pe;
    if (!bsp_running()) {
        app_print_event(e); /* самоперевірка, до старту AO */
        return;
    }
    pe = Q_NEW_X(PrintEvt, 1U, PRINT_SIG);
    if (pe == (PrintEvt *)0) {
        s_print_lost++; /* пул вичерпано */
        return;
    }
    pe->ev = *e;
    if (QACTIVE_POST_X(AO_Console, &pe->super, MARGIN_PRINT, (void *)0)) {
        s_print_sent++;
    } else {
        s_print_lost++; /* черга Console заповнена; QP сам повертає подію в пул */
    }
}

static void print_heap(void)
{
    /* Heap FreeRTOS у ЛР5 не використовується: уся пам'ять AO статична (пули - у QSTAT). */
    out("HEAP total=0\r\n");
}

static void print_lost(void)
{
    out("LOST print=%lu print_sent=%lu isr=%lu\r\n", (unsigned long)s_print_lost,
        (unsigned long)s_print_sent, (unsigned long)g_qp_isr_lost);
}

void app_sched_stats_extra(void)
{
    bsp_print_tasks(s_imu_overruns);
    print_heap();
    app_stat_line("LAT", &s_bus_wait);
    app_stat_line("LAT", &s_bus_rt);
    app_stat_line("STAT", &s_hk_stat);
    app_stat_line("STAT", &g_rtos_tick);
    out("BUS lock=ao timeouts=%lu hold_us=%lu hog_us=%lu fault_enter=%lu\r\n",
        (unsigned long)s_bus_fault_replies, (unsigned long)s_hold_us, (unsigned long)s_hog_us,
        (unsigned long)s_bus_fault_enter);
    bsp_print_queues();
    print_lost();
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

static uint32_t arg_u(const cmd_t *c)
{
    return (c->has_arg && c->arg > 0) ? (uint32_t)c->arg : 0U;
}

int app_sched_cmd(const cmd_t *c, uint32_t now)
{
    (void)now;
    switch (c->id) {
    case CMD_TASKS:
        bsp_print_tasks(s_imu_overruns);
        break;
    case CMD_STACK:
        bsp_print_tasks(s_imu_overruns);
        bsp_print_stack();
        break;
    case CMD_HEAP:
        print_heap();
        break;
    case CMD_QSTAT:
        bsp_print_queues();
        print_lost();
        break;
    case CMD_HOLD:
        s_hold_us = arg_u(c) * 1000U;
        post_cfg(AO_Hk, s_hold_us);
        out("OK HOLD %lu\r\n", (unsigned long)(s_hold_us / 1000U));
        break;
    case CMD_HOG:
        s_hog_us = arg_u(c) * 1000U;
        post_cfg(AO_Traj, s_hog_us);
        out("OK HOG %lu\r\n", (unsigned long)(s_hog_us / 1000U));
        break;
    case CMD_ALLOC: {
        /* Вичерпання пулу подій: n блоків забрати назавжди. Наступний Q_NEW без запасу -
         * Q_onError у qf_dyn; Q_NEW_X із запасом повертає NULL і рахується як втрата. */
        uint32_t i;
        uint32_t n = arg_u(c);
        uint32_t ok = 0;
        for (i = 0; i < n; i++) {
            if (Q_NEW_X(BusReqEvt, 0U, BUS_REQ_SIG) != (BusReqEvt *)0) {
                ok++;
            }
        }
        out("ALLOC n=%lu ok=%lu\r\n", (unsigned long)n, (unsigned long)ok);
        break;
    }
    case CMD_OVF: {
        int depth = (c->has_arg && c->arg > 0) ? (int)(c->arg / 48) : 0;
        out("EVT t_us=%lu name=ovf_start bytes=%ld\r\n", (unsigned long)platform_time_us(),
            (long)c->arg);
        out("OVF r=%d\r\n", ovf(depth));
        break;
    }
    default:
        return 0;
    }
    return 1;
}

int app_sched_bus_take(void) { return 1; } /* у ЛР5 шиною володіє AO Imu */
void app_sched_bus_give(void) {}

/* ========================================================================================= */
/* Старт                                                                                    */
/* ========================================================================================= */
static BusReqEvt l_pool[16]; /* усі динамічні події: найбільша - BUS_REQ (24 Б) */

static QEvtPtr  l_q_btn[QLEN_BTN], l_q_imu[QLEN_IMU], l_q_console[QLEN_CONSOLE];
static QEvtPtr  l_q_traj[QLEN_TRAJ], l_q_hk[QLEN_HK];
static uint32_t l_stk_btn[STK_BTN], l_stk_imu[STK_IMU], l_stk_console[STK_CONSOLE];
static uint32_t l_stk_traj[STK_TRAJ], l_stk_hk[STK_HK];

/* Опис кожного AO: початковий стан, часова подія, пріоритет, черга, стек, ім'я задачі. */
typedef struct {
    QActive      *ao;
    QStateHandler initial;
    QTimeEvt     *te;
    uint8_t       te_sig;
    uint8_t       prio;
    uint8_t       qlen;
    uint16_t      words;
    QEvtPtr      *q;
    uint32_t     *stk;
    const char   *name;
} ao_def_t;

static const ao_def_t k_ao[] = {
    { &l_btn.super, Q_STATE_CAST(&Btn_initial), &l_btn.settle, SETTLE_SIG, PRIO_BTN, QLEN_BTN,
      STK_BTN, l_q_btn, l_stk_btn, "Btn" },
    { &l_imu.super, Q_STATE_CAST(&Imu_initial), &l_imu.tick, TICK_SIG, PRIO_IMU, QLEN_IMU,
      STK_IMU, l_q_imu, l_stk_imu, "Imu" },
    { &l_console.super, Q_STATE_CAST(&Console_initial), &l_console.log_tick, LOG_TICK_SIG,
      PRIO_CONSOLE, QLEN_CONSOLE, STK_CONSOLE, l_q_console, l_stk_console, "Console" },
    { &l_traj.super, Q_STATE_CAST(&Traj_initial), &l_traj.tick, TRAJ_TICK_SIG, PRIO_TRAJ, QLEN_TRAJ,
      STK_TRAJ, l_q_traj, l_stk_traj, "Traj" },
    { &l_hk.super, Q_STATE_CAST(&Hk_initial), &l_hk.te, HK_TICK_SIG, PRIO_HK, QLEN_HK,
      STK_HK, l_q_hk, l_stk_hk, "Hk" },
};

void app_run(void)
{
    unsigned i;

    /* Самоперевірка (app_init) уже виконана: після першого створення об'єкта ядра FreeRTOS
     * тримає переривання забороненими до старту планувальника (журнал ЛР4, № 4). */
    work_calibrate();
    QF_init();
    QF_poolInit(l_pool, sizeof l_pool, sizeof l_pool[0]);
    QTimeEvt_ctorX(&l_traj.hog_te, &l_traj.super, HOG_TICK_SIG, 0U);
    QTimeEvt_ctorX(&l_imu.retry, &l_imu.super, RETRY_SIG, 0U);
    for (i = 0; i < sizeof k_ao / sizeof k_ao[0]; i++) {
        const ao_def_t *d = &k_ao[i];
        QActive_ctor(d->ao, d->initial);
        QTimeEvt_ctorX(d->te, d->ao, d->te_sig, 0U);
    }
    for (i = 0; i < sizeof k_ao / sizeof k_ao[0]; i++) {
        const ao_def_t *d = &k_ao[i];
        QActive_setAttr(d->ao, TASK_NAME_ATTR, d->name);
        QActive_start(d->ao, d->prio, d->q, d->qlen, d->stk,
                      (uint_fast16_t)(d->words * sizeof(uint32_t)), (void *)0);
        bsp_trace_ao(d->ao, d->words, d->qlen);
    }

    (void)QF_run(); /* запускає планувальник FreeRTOS; не повертається: задачі й IDLE статичні, нестачі пам'яті немає */
    for (;;) {
    }
}
