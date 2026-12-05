/**
 * @file bsp.c
 * @brief ЛР5: межа між активними об'єктами і FreeRTOS (make VARIANT=qpc).
 *
 * Тут і лише тут прикладний шар звертається до FreeRTOS: колбеки QP (QF_onStartup, Q_onError),
 * пам'ять задачі IDLE, переривання (лише FromISR-варіанти QP), run-time stats і стеки задач AO,
 * найбільша заповненість черг AO (trace-макрос traceQUEUE_RECEIVE у FreeRTOSConfig.h).
 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "rtos_debug.h"
#include "bsp.h"
#include "app_qp.h"
#include "app_sched.h"
#include "platform.h"
#include "out.h"
#include "fmt.h"
#include "rtos_debug.h"

/* Задачі AO, зареєстровані після QActive_start(): для STACK, TASKS і QSTAT. */
typedef struct {
    QActive *ao;
    uint16_t stack_words;
    uint16_t queue_len;
    uint8_t  q_max;
    uint8_t  stuck; /* тіків поспіль у неможливому стані (rtos_wake_check) */
} ao_info_t;

#define MAX_TASKS (QF_MAX_ACTIVE + 1U)

static ao_info_t    s_ao[QF_MAX_ACTIVE + 1U]; /* за пріоритетом QP */
static TaskStatus_t s_ts[MAX_TASKS];
static uint32_t     s_rt0[MAX_TASKS + 1U];
static uint32_t     s_t0_us, s_sw0, s_idle_last, s_win_t0;

extern volatile uint32_t g_rtos_switches;   /* Rtos/rtos_port.c */
perf_stat_t g_rtos_tick = { .name = "tick" }; /* заповнює хук тіку */

/* ---- Колбеки QP ------------------------------------------------------------------------- */
void QF_onStartup(void)
{
    /* Пріоритети NVIC задає platform_init (як у ЛР4): TIM14 = 0, EXTI = 1, USART2 = 2,
     * SysTick і PendSV = 3. На ARMv6-M критична секція FreeRTOS маскує все через PRIMASK. */
}

void QF_onCleanup(void)
{
}

Q_NORETURN Q_onError(char const * const module, int_t const id)
{
    char line[64];
    (void)fmt_snprintf(line, sizeof line, "\r\nFATAL qp module=%s id=%d\r\n", module, (int)id);
    platform_uart_puts_raw(line);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack, configSTACK_DEPTH_TYPE *words)
{
    static StaticTask_t s_idle_tcb;
    static StackType_t  s_idle_stack[configMINIMAL_STACK_SIZE];
    *tcb = &s_idle_tcb;
    *stack = s_idle_stack;
    *words = configMINIMAL_STACK_SIZE;
}

/* Хук тіку FreeRTOS (Rtos/rtos_port.c) після виміру вартості тіку: часові події QP. */
/* Перевірка задач AO, що застрягли (журнал ЛР5). Не в хуку тіку: кожна мікросекунда в
 * перериванні тіку збільшує кількість помилок I2C у Wokwi (журнал ЛР4, № 11). IDLE працює,
 * лише коли всі задачі AO заблоковані, тобто саме тоді, коли застрягла задача чекає даремно;
 * перевірка - раз на тік. */
void vApplicationIdleHook(void)
{
    static TickType_t s_last;
    TickType_t now = xTaskGetTickCount();
    unsigned p;
    if (now == s_last) {
        return;
    }
    s_last = now;
    for (p = 1U; p <= QF_MAX_ACTIVE; p++) {
        if (s_ao[p].ao != 0) {
            taskENTER_CRITICAL();
            rtos_wake_check(s_ao[p].ao->thread, uxQueueMessagesWaiting(s_ao[p].ao->eQueue),
                            &s_ao[p].stuck);
            taskEXIT_CRITICAL();
        }
    }
}

void bsp_tick_from_isr(void)
{
    BaseType_t woken = pdFALSE;
    QTIMEEVT_TICK_FROM_ISR(0U, &woken, (void *)0);
    portYIELD_FROM_ISR(woken);
}

/* ---- Допоміжне для AO ------------------------------------------------------------------- */
uint32_t bsp_ms_to_ticks(uint32_t ms)
{
    uint32_t t = (uint32_t)pdMS_TO_TICKS(ms);
    return (t == 0U) ? 1U : t;
}

uint32_t bsp_ticks(void)
{
    return (uint32_t)xTaskGetTickCount();
}

int bsp_running(void)
{
    return xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

void bsp_trace_ao(QActive *ao, uint16_t stack_words, uint16_t queue_len)
{
    s_ao[ao->prio].ao = ao;
    s_ao[ao->prio].stack_words = stack_words;
    s_ao[ao->prio].queue_len = queue_len;
}

/* traceQUEUE_RECEIVE: задача AO забирає подію; uxMessagesWaiting - скільки подій у черзі
 * в цей момент, разом із тією, що забирається. Максимум цього числа - найбільша заповненість. */
void trace_queue_rx(void const *q, unsigned long waiting)
{
    unsigned p;
    for (p = 1U; p <= QF_MAX_ACTIVE; p++) {
        if (s_ao[p].ao != 0 && (void const *)s_ao[p].ao->eQueue == q) {
            if (waiting > s_ao[p].q_max) {
                s_ao[p].q_max = (uint8_t)waiting;
            }
            break;
        }
    }
}

/* ---- Метрики ОС, ті самі, що в ЛР4 ------------------------------------------------------- */
void bsp_snapshot_runtime(void)
{
    UBaseType_t i;
    UBaseType_t n;
    if (!bsp_running()) {
        return;
    }
    n = uxTaskGetSystemState(s_ts, MAX_TASKS, 0);
    for (i = 0; i < n; i++) {
        if (s_ts[i].xTaskNumber <= MAX_TASKS) {
            s_rt0[s_ts[i].xTaskNumber] = s_ts[i].ulRunTimeCounter;
        }
    }
    s_t0_us = platform_time_us();
    s_sw0 = g_rtos_switches;
    s_idle_last = ulTaskGetIdleRunTimeCounter();
    s_win_t0 = s_t0_us;
}

void bsp_load_update(void)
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

static uint16_t stack_words(TaskHandle_t h)
{
    unsigned p;
    for (p = 1U; p <= QF_MAX_ACTIVE; p++) {
        if (s_ao[p].ao != 0 && s_ao[p].ao->thread == h) {
            return s_ao[p].stack_words;
        }
    }
    return configMINIMAL_STACK_SIZE; /* IDLE */
}

static char state_char(eTaskState st)
{
    static const char k[] = "XRBSDI"; /* Running, Ready, Blocked, Suspended, Deleted, Invalid */
    return ((unsigned)st < sizeof k - 1U) ? k[st] : '?';
}

void bsp_print_tasks(uint32_t imu_overruns)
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
            stack_words(s_ts[i].xHandle));
    }
    out("OS tick_hz=%lu switches=%lu window_us=%lu imu_overruns=%lu topfix=%lu wakefix=%lu lostfix=%lu\r\n",
        (unsigned long)configTICK_RATE_HZ, (unsigned long)(g_rtos_switches - s_sw0),
        (unsigned long)total, (unsigned long)imu_overruns, (unsigned long)g_rtos_top_fix,
        (unsigned long)g_rtos_wake_fix, (unsigned long)g_rtos_lost_fix);
}

void bsp_print_stack(void)
{
    /* Запас стека кожної задачі AO - у рядках TASK (stack_free_w), окремо лише MSP. */
    out("STACK task=MSP used=%lu reserved=%lu\r\n", (unsigned long)platform_stack_used(),
        (unsigned long)platform_stack_reserved());
}

void bsp_print_queues(void)
{
    unsigned p;
    for (p = QF_MAX_ACTIVE; p >= 1U; p--) {
        if (s_ao[p].ao != 0) {
            out("QUEUE name=%s len=%u max_used=%u\r\n", pcTaskGetName(s_ao[p].ao->thread),
                s_ao[p].queue_len, s_ao[p].q_max);
        }
    }
    out("POOL n=1 block=24 min_free=%u\r\n", (unsigned)QF_getPoolMin(1U));
}

void bsp_reset_queues(void)
{
    unsigned p;
    for (p = 1U; p <= QF_MAX_ACTIVE; p++) {
        s_ao[p].q_max = 0;
    }
}

/* ---- Переривання: лише FromISR-варіанти QP ---------------------------------------------- */
extern uint32_t g_qp_isr_lost; /* події з переривань, на які не вистачило місця в черзі */

/* Запас вільних місць у черзі для подій із переривань. Часові події (SETTLE, LOG_TICK,
 * DUMP_STEP) QP публікує без запасу: якби переривання заповнили чергу до кінця, наступна
 * часова подія викликала б Q_onError qf_port 630 (журнал ЛР5, U_flood). */
#define ISR_MARGIN 2U

static volatile uint8_t s_line_pending; /* LINE уже в черзі Console */

void platform_button_hook(void)
{
    static QEvt const k_button = QEVT_INITIALIZER(BUTTON_SIG);
    BaseType_t woken = pdFALSE;
    if (AO_Btn->eQueue == 0) {
        return; /* AO ще не запущено (самоперевірка) */
    }
    if (!QACTIVE_POST_X_FROM_ISR(AO_Btn, &k_button, ISR_MARGIN, &woken, (void *)0)) {
        g_qp_isr_lost++;
    }
    portYIELD_FROM_ISR(woken);
}

void platform_uart_line_hook(void)
{
    static QEvt const k_line = QEVT_INITIALIZER(LINE_SIG);
    BaseType_t woken = pdFALSE;
    if (AO_Console->eQueue == 0) {
        return;
    }
    /* Одна LINE на всі рядки, що надійшли, поки Console її не взяла: Console на кожну LINE
     * розбирає всі рядки з буфера, тож потік команд не заповнює її чергу. */
    if (s_line_pending != 0U) {
        return;
    }
    s_line_pending = 1U;
    if (!QACTIVE_POST_X_FROM_ISR(AO_Console, &k_line, ISR_MARGIN, &woken, (void *)0)) {
        s_line_pending = 0U;
        g_qp_isr_lost++;
    }
    portYIELD_FROM_ISR(woken);
}

void bsp_line_taken(void)
{
    s_line_pending = 0U; /* рядки, що прийдуть далі, знову дадуть LINE */
}
