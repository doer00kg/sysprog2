/**
 * @file platform.c
 * @brief Реалізація platform.h поверх STM32 HAL. Єдиний файл (поза Core/),
 *        який знає про HAL.
 */
#include "platform.h"
#include "board.h"
#include <stddef.h>

extern I2C_HandleTypeDef hi2c1; /* створюється кодом CubeMX у Core/Src/main.c */

static ADC_HandleTypeDef hadc1;
static TIM_HandleTypeDef htim3;
static i2c_bus_t s_bus;
static uint32_t s_i2c_last_error;
static uint32_t s_busy_recoveries;
static int s_button_idle_level;

/* ---- I2C ------------------------------------------------------------- */

/* Якщо прапорець BUSY лишився встановленим (після збою або, як спостерігається у Wokwi,
 * навіть після успішної транзакції), HAL чекає на його скидання до тайм-ауту і повертає
 * помилку. Перезапуск периферії I2C1 (DeInit/Init) скидає її автомат. Викликається і
 * перед транзакцією, щоб не чекати марно, і після збою. */
static void i2c_recover_if_busy(I2C_HandleTypeDef *h)
{
    if (__HAL_I2C_GET_FLAG(h, I2C_FLAG_BUSY)) {
        s_busy_recoveries++;
        (void)HAL_I2C_DeInit(h);
        (void)HAL_I2C_Init(h);
        (void)HAL_I2CEx_ConfigAnalogFilter(h, I2C_ANALOGFILTER_ENABLE);
        (void)HAL_I2CEx_ConfigDigitalFilter(h, 0);
    }
}

static int s_fault;

/* ЛР3: емуляція відмови. NACK - звертаємось до сусідньої адреси, якої на шині немає;
 * TIMEOUT - відтворюємо поведінку HAL при «зависанні» шини: чекаємо повний тайм-аут. */
static int fault_apply(uint8_t *addr7)
{
    if (s_fault == PLATFORM_FAULT_NACK) {
        *addr7 ^= 0x01U;
    } else if (s_fault == PLATFORM_FAULT_TIMEOUT) {
        uint32_t t0 = HAL_GetTick();
        while ((HAL_GetTick() - t0) < BOARD_I2C_TIMEOUT_MS) {
        }
        s_i2c_last_error = HAL_I2C_ERROR_TIMEOUT;
        return -1;
    }
    return 0;
}

void platform_i2c_set_fault(int mode)
{
    s_fault = mode;
}

int platform_i2c_fault(void)
{
    return s_fault;
}

static int bus_write(void *ctx, uint8_t addr7, const uint8_t *data, uint16_t len)
{
    I2C_HandleTypeDef *h = (I2C_HandleTypeDef *)ctx;
    HAL_StatusTypeDef r;
    if (fault_apply(&addr7) != 0) {
        return -1;
    }
    i2c_recover_if_busy(h);
    r = HAL_I2C_Master_Transmit(h, (uint16_t)(addr7 << 1),
                                                  (uint8_t *)data, len, BOARD_I2C_TIMEOUT_MS);
    if (r != HAL_OK) {
        s_i2c_last_error = HAL_I2C_GetError(h);
        i2c_recover_if_busy(h);
        return -1;
    }
    return 0;
}

static int bus_read(void *ctx, uint8_t addr7, uint8_t *data, uint16_t len)
{
    I2C_HandleTypeDef *h = (I2C_HandleTypeDef *)ctx;
    HAL_StatusTypeDef r;
    if (fault_apply(&addr7) != 0) {
        return -1;
    }
    i2c_recover_if_busy(h);
    r = HAL_I2C_Master_Receive(h, (uint16_t)(addr7 << 1),
                                                 data, len, BOARD_I2C_TIMEOUT_MS);
    if (r != HAL_OK) {
        s_i2c_last_error = HAL_I2C_GetError(h);
        i2c_recover_if_busy(h);
        return -1;
    }
    return 0;
}

const i2c_bus_t *platform_i2c_bus(void)
{
    s_bus.write = bus_write;
    s_bus.read = bus_read;
    s_bus.ctx = &hi2c1;
    return &s_bus;
}

int platform_i2c_probe(uint8_t addr7)
{
    return HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(addr7 << 1), 1, 5) == HAL_OK;
}

/* ---- ADC1 IN0 (PA0) --------------------------------------------------- */

static int adc_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    ADC_ChannelConfTypeDef ch = {0};

    __HAL_RCC_ADC_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    gpio.Pin = BOARD_POT_PIN;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(BOARD_POT_PORT, &gpio);

    hadc1.Instance = ADC1;
    hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV2;
    hadc1.Init.Resolution = ADC_RESOLUTION_12B;
    hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    hadc1.Init.ScanConvMode = ADC_SCAN_SEQ_FIXED;
    hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    hadc1.Init.LowPowerAutoWait = DISABLE;
    hadc1.Init.LowPowerAutoPowerOff = DISABLE;
    hadc1.Init.ContinuousConvMode = DISABLE;
    hadc1.Init.NbrOfConversion = 1;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    hadc1.Init.DMAContinuousRequests = DISABLE;
    hadc1.Init.Overrun = ADC_OVR_DATA_PRESERVED;
    hadc1.Init.SamplingTimeCommon1 = ADC_SAMPLETIME_12CYCLES_5;
    hadc1.Init.SamplingTimeCommon2 = ADC_SAMPLETIME_12CYCLES_5;
    hadc1.Init.OversamplingMode = DISABLE;
    hadc1.Init.TriggerFrequencyMode = ADC_TRIGGER_FREQ_HIGH;
    if (HAL_ADC_Init(&hadc1) != HAL_OK) {
        return -1;
    }

    ch.Channel = ADC_CHANNEL_0;
    ch.Rank = ADC_REGULAR_RANK_1;
    ch.SamplingTime = ADC_SAMPLINGTIME_COMMON_1;
    return (HAL_ADC_ConfigChannel(&hadc1, &ch) == HAL_OK) ? 0 : -1;
}

uint16_t platform_adc_read(void)
{
    uint16_t v = 0;
    if (HAL_ADC_Start(&hadc1) == HAL_OK) {
        if (HAL_ADC_PollForConversion(&hadc1, 20) == HAL_OK) {
            v = (uint16_t)HAL_ADC_GetValue(&hadc1);
        }
        (void)HAL_ADC_Stop(&hadc1);
    }
    return v;
}

/* ---- TIM3 CH1 (PA6): PWM для серво ------------------------------------ */

static int pwm_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    TIM_OC_InitTypeDef oc = {0};

    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    gpio.Pin = BOARD_SERVO_PIN;
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    gpio.Alternate = BOARD_SERVO_AF;
    HAL_GPIO_Init(BOARD_SERVO_PORT, &gpio);

    htim3.Instance = TIM3;
    htim3.Init.Prescaler = BOARD_SERVO_TIM_PRESCALER;
    htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim3.Init.Period = BOARD_SERVO_TIM_PERIOD;
    htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_PWM_Init(&htim3) != HAL_OK) {
        return -1;
    }

    oc.OCMode = TIM_OCMODE_PWM1;
    oc.Pulse = 1500;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;
    if (HAL_TIM_PWM_ConfigChannel(&htim3, &oc, TIM_CHANNEL_1) != HAL_OK) {
        return -1;
    }
    return (HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_1) == HAL_OK) ? 0 : -1;
}

void platform_servo_set_us(uint16_t us)
{
    if (us < 500U) {
        us = 500U;
    }
    if (us > 2500U) {
        us = 2500U;
    }
    __HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_1, us); /* тік = 1 мкс */
}

uint32_t platform_servo_update_wait_us(void)
{
    /* Регістр порівняння має preload (OC1PE, ставить HAL_TIM_PWM_ConfigChannel):
     * нове значення діє з наступної події оновлення, тобто з початку наступного періоду. */
    return (BOARD_SERVO_TIM_PERIOD + 1U) - __HAL_TIM_GET_COUNTER(&htim3);
}

/* ---- Кнопка, LED, час ------------------------------------------------- */

int platform_button_level(void)
{
    return HAL_GPIO_ReadPin(User_Button_GPIO_Port, User_Button_Pin) == GPIO_PIN_SET;
}

int platform_button_pressed(void)
{
    /* Натиснуто = рівень відрізняється від того, що був у спокої при старті */
    return platform_button_level() != s_button_idle_level;
}

uint32_t platform_i2c_last_error(void)
{
    return s_i2c_last_error;
}

uint32_t platform_i2c_busy_recoveries(void)
{
    return s_busy_recoveries;
}

void platform_led_toggle(void)
{
    HAL_GPIO_TogglePin(Led_GPIO_Port, Led_Pin);
}

uint32_t platform_millis(void)
{
    return HAL_GetTick();
}

/* ======================= ЛР3: час, UART, EXTI, службові піни, пам'ять ======================= */

/* ---- Лічильник тактів на SysTick --------------------------------------------------------
 * SysTick лічить униз від LOAD (47999) до 0 і перезавантажується раз на 1 мс; обробник
 * переривання збільшує uwTick. Час = uwTick * (LOAD + 1) + (LOAD - VAL).
 * Гонка: якщо SysTick уже перезавантажився, а переривання ще не оброблене (ми всередині
 * обробника з вищим пріоритетом або переривання заборонені), uwTick відстає на 1 мс.
 * Це видно за прапорцем PENDSTSET: тоді беремо VAL заново і додаємо одну мілісекунду. */
static volatile uint32_t s_last_cycles; /* останнє видане значення, для захисту в ISR */

static void time_parts(uint32_t *ms, uint32_t *sub)
{
    uint32_t m;
    uint32_t v;
    uint32_t c;
    uint32_t tick = SysTick->LOAD + 1U;

    if (__get_IPSR() == 0U && __get_PRIMASK() == 0U) {
        /* Звичайний контекст: SysTick може перервати нас у будь-який момент. Якщо між
         * читанням uwTick і VAL стався перезапуск, обробник уже збільшив uwTick - повторюємо.
         * (Перша версія покладалась лише на PENDSTSET; у Wokwi лічильник зрідка йшов назад
         * на 1 мс, і різниця «кінець - початок» ставала ~89 с. Див. журнал проблем.) */
        do {
            m = uwTick;
            v = SysTick->VAL;
        } while (m != uwTick);
    } else {
        /* Обробник переривання з вищим пріоритетом або заборонені переривання: SysTick
         * не може виконатись, тож перезапуск видно лише за прапорцем PENDSTSET. */
        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        m = uwTick;
        v = SysTick->VAL;
        if ((SCB->ICSR & SCB_ICSR_PENDSTSET_Msk) != 0U) {
            v = SysTick->VAL;
            m++;
        }
        __set_PRIMASK(primask);
        /* У Wokwi PENDSTSET не встановлюється, а серія переривань (дребезг кнопки - до 190
         * фронтів за 2 мс) не дає SysTick виконатись: uwTick відстає, і час «стрибає» назад.
         * Час не може зменшуватись, тож додаємо пропущені мілісекунди. */
        c = m * tick + (SysTick->LOAD - v);
        while ((int32_t)(c - s_last_cycles) < 0) {
            m++;
            c += tick;
        }
    }
    *ms = m;
    *sub = SysTick->LOAD - v;
    s_last_cycles = m * tick + *sub;
}

uint32_t platform_cycles(void)
{
    uint32_t ms;
    uint32_t sub;
    time_parts(&ms, &sub);
    return ms * (SysTick->LOAD + 1U) + sub;
}

uint32_t platform_cycles_per_us(void)
{
    return SystemCoreClock / 1000000U;
}

uint32_t platform_time_us(void)
{
    uint32_t ms;
    uint32_t sub;
    time_parts(&ms, &sub);
    return ms * 1000U + sub / platform_cycles_per_us();
}

/* ---- UART: передача опитуванням, прийом у перериванні ----------------------------------- */
extern UART_HandleTypeDef huart2; /* створюється кодом CubeMX у Core/Src/main.c */

static volatile uint8_t  s_rx[BOARD_UART_RX_RING];
static volatile uint16_t s_rx_head; /* пише лише переривання */
static volatile uint16_t s_rx_tail; /* пише лише головний цикл */
static volatile uint32_t s_rx_bytes, s_rx_dropped, s_rx_overruns;
#define EOL_RING 8U
static volatile uint32_t s_eol_t[EOL_RING];
static volatile uint8_t  s_eol_head, s_eol_tail;
static volatile uint32_t s_mark_t;
static volatile uint8_t  s_mark_pending;

static void uart_rx_init(void)
{
    USART2->CR1 |= USART_CR1_RXNEIE_RXFNEIE;
    HAL_NVIC_SetPriority(USART2_IRQn, BOARD_UART_RX_IRQ_PRIO, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

/* Один виробник (переривання) і один споживач (цикл): кожен індекс пише лише одна сторона,
 * 16-бітні читання/записи на Cortex-M0+ атомарні, тому критична секція не потрібна. */
void USART2_IRQHandler(void)
{
    uint32_t isr = USART2->ISR;

    if ((isr & USART_ISR_ORE) != 0U) {
        USART2->ICR = USART_ICR_ORECF;
        s_rx_overruns++;
    }
    if ((isr & USART_ISR_RXNE_RXFNE) != 0U) {
        uint8_t c = (uint8_t)USART2->RDR;
        uint16_t next;
        static uint8_t prev;
        s_rx_bytes++;
        /* Кінець рядка: термінал VS Code на Enter надсилає '\r', Wokwi CLI - '\n', інші - "\r\n".
         * Зводимо все до одного '\n'; '\n' одразу після '\r' пропускаємо. */
        if (c == (uint8_t)'\n' && prev == (uint8_t)'\r') {
            prev = c;
            return;
        }
        prev = c;
        if (c == (uint8_t)'\r') {
            c = (uint8_t)'\n';
        }
        if (c == (uint8_t)'!') {
            s_mark_t = platform_cycles();
            s_mark_pending = 1U;
            return;
        }
        next = (uint16_t)((s_rx_head + 1U) % BOARD_UART_RX_RING);
        if (next == s_rx_tail) {
            s_rx_dropped++;
            return;
        }
        s_rx[s_rx_head] = c;
        s_rx_head = next;
        if (c == (uint8_t)'\n') {
            uint8_t n = (uint8_t)((s_eol_head + 1U) % EOL_RING);
            if (n != s_eol_tail) {
                s_eol_t[s_eol_head] = platform_cycles();
                s_eol_head = n;
            }
        }
    }
}

void platform_uart_write(const char *data, uint32_t len)
{
    while (len-- > 0U) {
        while ((USART2->ISR & USART_ISR_TXE_TXFNF) == 0U) {
        }
        USART2->TDR = (uint8_t)*data++;
    }
}

int platform_uart_getc(void)
{
    uint8_t c;
    if (s_rx_tail == s_rx_head) {
        return -1;
    }
    c = s_rx[s_rx_tail];
    s_rx_tail = (uint16_t)((s_rx_tail + 1U) % BOARD_UART_RX_RING);
    return c;
}

int platform_uart_take_eol(uint32_t *t_cycles)
{
    if (s_eol_tail == s_eol_head) {
        return 0;
    }
    *t_cycles = s_eol_t[s_eol_tail];
    s_eol_tail = (uint8_t)((s_eol_tail + 1U) % EOL_RING);
    return 1;
}

int platform_uart_take_mark(uint32_t *t_cycles)
{
    if (!s_mark_pending) {
        return 0;
    }
    /* Пара (мітка, прапорець) змінюється в перериванні: читаємо її атомарно. */
    __disable_irq();
    *t_cycles = s_mark_t;
    s_mark_pending = 0U;
    __enable_irq();
    return 1;
}

uint32_t platform_uart_rx_bytes(void) { return s_rx_bytes; }
uint32_t platform_uart_rx_dropped(void) { return s_rx_dropped; }
uint32_t platform_uart_rx_overruns(void) { return s_rx_overruns; }
uint32_t platform_uart_rx_capacity(void) { return BOARD_UART_RX_RING - 1U; }

/* ---- Кнопка: EXTI на обох фронтах ------------------------------------------------------- */
static volatile uint32_t s_btn_t_burst, s_btn_last_edge, s_btn_bursts;
static volatile uint8_t  s_btn_pending;
static volatile uint8_t  s_btn_armed; /* фронт від увімкнення підтяжки на старті не рахуємо */

/* Дребезг: Wokwi (як і справжня кнопка) дає до ~190 фронтів за 2 мс і при натисканні,
 * і при відпусканні. Читати рівень у перериванні марно - поки обробник дійде до читання,
 * рівень уже інший (перша версія через це приймала відпускання за натискання).
 * Тому переривання фіксує лише ПОЧАТОК пачки фронтів: перший фронт після 30 мс тиші.
 * Що це було (натискання чи відпускання), вирішує опитування з антидребезгом у циклі:
 * у момент реакції остання пачка - це саме натискання, що її викликало.
 * Кожне натискання дає дві пачки (натиснули і відпустили). */
static void button_edge(void)
{
    uint32_t t = platform_cycles();
    uint32_t quiet = t - s_btn_last_edge;
    s_btn_last_edge = t;
    if (!s_btn_armed) {
        return;
    }
    if (s_btn_bursts == 0U || quiet >= BOARD_BTN_LOCKOUT_MS * 1000U * platform_cycles_per_us()) {
        s_btn_bursts++;
        s_btn_t_burst = t;
        s_btn_pending = 1U;
    }
}

void HAL_GPIO_EXTI_Falling_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == User_Button_Pin) {
        button_edge();
    }
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == User_Button_Pin) {
        button_edge();
    }
}

int platform_button_take_press(uint32_t *t_cycles)
{
    int r = 0;
    __disable_irq();
    if (s_btn_pending) {
        *t_cycles = s_btn_t_burst;
        s_btn_pending = 0U;
        r = 1;
    }
    __enable_irq();
    return r;
}

uint32_t platform_button_presses(void) { return (s_btn_bursts + 1U) / 2U; }

/* ---- Службові піни ---------------------------------------------------------------------- */
static const uint16_t k_probe_pins[4] = {
    BOARD_PROBE0_PIN, BOARD_PROBE1_PIN, BOARD_PROBE2_PIN, BOARD_PROBE3_PIN
};

static void probes_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    __HAL_RCC_GPIOB_CLK_ENABLE();
    gpio.Pin = BOARD_PROBE0_PIN | BOARD_PROBE1_PIN | BOARD_PROBE2_PIN | BOARD_PROBE3_PIN;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(BOARD_PROBE_PORT, &gpio);
    BOARD_PROBE_PORT->BRR = gpio.Pin;
}

void platform_probe(unsigned n, int on)
{
    if (n < 4U) {
        /* один запис у BSRR: старші 16 біт скидають пін, молодші - встановлюють */
        BOARD_PROBE_PORT->BSRR = on ? (uint32_t)k_probe_pins[n] : ((uint32_t)k_probe_pins[n] << 16);
    }
}

/* ---- Пам'ять: stack painting і heap ----------------------------------------------------- */
#define STACK_PATTERN 0xDEADBEEFU
extern uint32_t _estack;         /* вершина стека (кінець RAM) */
extern uint32_t _Min_Stack_Size; /* абсолютний символ: адреса = розмір */
extern uint32_t _end;            /* кінець .bss, початок heap */
extern void *_sbrk(ptrdiff_t incr);

static uint32_t *heap_top(void)
{
    uint32_t a = (uint32_t)_sbrk(0);
    a = (a + 3U) & ~3U;
    return (uint32_t *)a;
}

void platform_stack_paint(void)
{
    uint32_t *p = &_end;
    uint32_t *sp = (uint32_t *)__get_MSP();
    while (p < sp - 16) { /* поточний кадр не чіпаємо */
        *p++ = STACK_PATTERN;
    }
}

uint32_t platform_stack_used(void)
{
    uint32_t *p = heap_top();
    while (p < &_estack && *p == STACK_PATTERN) {
        p++;
    }
    return (uint32_t)&_estack - (uint32_t)p;
}

uint32_t platform_stack_reserved(void) { return (uint32_t)&_Min_Stack_Size; }
uint32_t platform_stack_painted(void) { return (uint32_t)&_estack - (uint32_t)&_end; }
uint32_t platform_heap_used(void) { return (uint32_t)heap_top() - (uint32_t)&_end; }

int platform_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    int err = 0;

    /* Кнопка B1 читається опитуванням (антидребезг у шарі App).
     * Кнопка підключається між PC13 і GND (у Wokwi - компонент wokwi-pushbutton), тому
     * потрібна внутрішня підтяжка; полярність все одно визначаємо за станом у спокої. */
    gpio.Pin = User_Button_Pin;
    gpio.Mode = GPIO_MODE_IT_RISING_FALLING; /* ЛР3: обидва фронти - мітка часу в EXTI */
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(User_Button_GPIO_Port, &gpio);
    s_button_idle_level = platform_button_level();

    probes_init();
    uart_rx_init();
    s_btn_armed = 1U;

    if (adc_init() != 0) {
        err |= PLATFORM_ERR_ADC;
    }
    if (pwm_init() != 0) {
        err |= PLATFORM_ERR_PWM;
    }
    return err;
}
