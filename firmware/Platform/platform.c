/**
 * @file platform.c
 * @brief Реалізація platform.h поверх STM32 HAL. Єдиний файл (поза Core/),
 *        який знає про HAL.
 */
#include "platform.h"
#include "board.h"
#include <stddef.h>

static i2c_bus_t s_bus;
static uint32_t s_i2c_last_error;
static uint32_t s_busy_recoveries;
static int s_button_idle_level;
static int s_fault;

/* ---- I2C1 (PB8 SCL, PB9 SDA), 100 кГц, опитування ------------------------------------
 * ЛР4: власний драйвер на регістрах замість HAL I2C (~2 КБ flash). Логіка та сама, що в HAL:
 * обмін з AUTOEND (START, адреса, NBYTES байтів, STOP), очікування прапорців з тайм-аутом
 * BOARD_I2C_TIMEOUT_MS, при NACK - помилка AF. Коди помилок ті самі, що HAL_I2C_ERROR_*. */
#define I2C_ERR_BERR     0x01U   /* HAL_I2C_ERROR_BERR: передчасний STOP або помилка шини */
#define I2C_ERR_AF       0x04U   /* HAL_I2C_ERROR_AF: NACK */
#define I2C_ERR_TIMEOUT  0x20U   /* HAL_I2C_ERROR_TIMEOUT */
#define I2C_TIMING       0x20303E5DU /* 100 кГц при PCLK 48 МГц (значення CubeMX) */

void platform_i2c_init(void)
{
    RCC->IOPENR |= RCC_IOPENR_GPIOBEN;
    platform_gpio_config(GPIOB, GPIO_PIN_8, PLATFORM_GPIO_AF_OD, 6U, 0U);
    platform_gpio_config(GPIOB, GPIO_PIN_9, PLATFORM_GPIO_AF_OD, 6U, 0U);
    RCC->APBENR1 |= RCC_APBENR1_I2C1EN; /* джерело тактування після скидання - PCLK */
    I2C1->CR1 = 0;
    I2C1->TIMINGR = I2C_TIMING;
    I2C1->CR1 = I2C_CR1_PE;             /* аналоговий фільтр увімкнений, цифровий вимкнений */
}

/* Скидання автомата I2C (PE = 0 щонайменше 3 такти APB). У Wokwi прапорець BUSY зрідка
 * лишається встановленим і після успішного обміну (див. журнал ЛР2/ЛР3). */
static void i2c_reset(void)
{
    volatile int d;
    I2C1->CR1 &= ~I2C_CR1_PE;
    for (d = 0; d < 4; d++) {
    }
    I2C1->CR1 |= I2C_CR1_PE;
}

/* Чекати, доки в ISR з'явиться будь-який біт з mask. NACK завершує очікування помилкою. */
static int i2c_wait(uint32_t mask, uint32_t t0)
{
    for (;;) {
        uint32_t isr = I2C1->ISR;
        if ((isr & mask) != 0U) {
            return 0;
        }
        if ((mask & I2C_ISR_STOPF) == 0U) {
            /* Обмін завершився раніше, ніж прийшов потрібний байт: NACK або STOP/помилка шини.
             * HAL робить так само (I2C_IsErrorOccurred і перевірка STOPF в очікуванні RXNE);
             * без цього очікування тривало до тайм-ауту 50 мс (журнал ЛР4, проблема 11). */
            if ((isr & I2C_ISR_NACKF) != 0U) {
                s_i2c_last_error = I2C_ERR_AF;
                return -1;
            }
            if ((isr & (I2C_ISR_STOPF | I2C_ISR_BERR | I2C_ISR_ARLO)) != 0U) {
                s_i2c_last_error = I2C_ERR_BERR;
                return -1;
            }
        }
        if ((HAL_GetTick() - t0) >= BOARD_I2C_TIMEOUT_MS) {
            s_i2c_last_error = I2C_ERR_TIMEOUT;
            return -1;
        }
    }
}

static int i2c_xfer(uint8_t addr7, uint8_t *data, uint16_t len, int rd)
{
    uint32_t t0 = HAL_GetTick();
    uint16_t i;
    int err = 0;

    if ((I2C1->ISR & I2C_ISR_BUSY) != 0U) {
        s_busy_recoveries++;
        i2c_reset();
    }
    I2C1->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF | I2C_ICR_BERRCF | I2C_ICR_ARLOCF;
    I2C1->CR2 = ((uint32_t)addr7 << 1) | ((uint32_t)len << I2C_CR2_NBYTES_Pos) | I2C_CR2_AUTOEND |
                (rd ? I2C_CR2_RD_WRN : 0U) | I2C_CR2_START;
    for (i = 0; i < len && err == 0; i++) {
        if (rd) {
            err = i2c_wait(I2C_ISR_RXNE, t0);
            if (err == 0) {
                data[i] = (uint8_t)I2C1->RXDR;
            }
        } else {
            err = i2c_wait(I2C_ISR_TXIS, t0);
            if (err == 0) {
                I2C1->TXDR = data[i];
            }
        }
    }
    /* Після NACK апаратура сама формує STOP (AUTOEND); чекаємо його і в разі помилки. */
    if (i2c_wait(I2C_ISR_STOPF, t0) != 0 && err == 0) {
        err = -1;
    }
    if (err == 0 && (I2C1->ISR & I2C_ISR_NACKF) != 0U) {
        s_i2c_last_error = I2C_ERR_AF;
        err = -1;
    }
    I2C1->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF | I2C_ICR_BERRCF | I2C_ICR_ARLOCF;
    I2C1->CR2 = 0;
    if (err != 0) {
        i2c_reset();
    }
    return err;
}

/* ЛР3: емуляція відмови. NACK - звертаємось до сусідньої адреси, якої на шині немає;
 * TIMEOUT - відтворюємо «зависання» шини: чекаємо повний тайм-аут. */
static int fault_apply(uint8_t *addr7)
{
    if (s_fault == PLATFORM_FAULT_NACK) {
        *addr7 ^= 0x01U;
    } else if (s_fault == PLATFORM_FAULT_TIMEOUT) {
        uint32_t t0 = HAL_GetTick();
        while ((HAL_GetTick() - t0) < BOARD_I2C_TIMEOUT_MS) {
        }
        s_i2c_last_error = I2C_ERR_TIMEOUT;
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
    (void)ctx;
    if (fault_apply(&addr7) != 0) {
        return -1;
    }
    return i2c_xfer(addr7, (uint8_t *)data, len, 0);
}

static int bus_read(void *ctx, uint8_t addr7, uint8_t *data, uint16_t len)
{
    (void)ctx;
    if (fault_apply(&addr7) != 0) {
        return -1;
    }
    return i2c_xfer(addr7, data, len, 1);
}

const i2c_bus_t *platform_i2c_bus(void)
{
    s_bus.write = bus_write;
    s_bus.read = bus_read;
    s_bus.ctx = 0;
    return &s_bus;
}

int platform_i2c_probe(uint8_t addr7)
{
    return i2c_xfer(addr7, 0, 0, 0) == 0;
}

/* ---- Мінімальні драйвери на регістрах ----------------------------------------------------
 * ЛР4: HAL ADC, TIM, UART і RCC займали ~6 КБ flash із 32 КБ; без цього місця FreeRTOS не
 * вміщується. Тут лише те, що потрібно продукту: ті самі налаштування, що робив HAL.  */

void platform_gpio_config(GPIO_TypeDef *port, uint32_t pin, uint32_t mode, uint32_t af, uint32_t pull)
{
    uint32_t n = 0;
    while (((pin >> n) & 1U) == 0U) {
        n++;
    }
    if (mode == PLATFORM_GPIO_AF || mode == PLATFORM_GPIO_AF_OD) {
        volatile uint32_t *afr = &port->AFR[n >> 3];
        uint32_t sh = (n & 7U) * 4U;
        *afr = (*afr & ~(0xFUL << sh)) | (af << sh);
    }
    if (mode == PLATFORM_GPIO_AF_OD) {
        port->OTYPER |= pin;
        mode = PLATFORM_GPIO_AF;
    } else {
        port->OTYPER &= ~pin;
    }
    port->OSPEEDR |= (3UL << (n * 2U));
    port->PUPDR = (port->PUPDR & ~(3UL << (n * 2U))) | (pull << (n * 2U));
    port->MODER = (port->MODER & ~(3UL << (n * 2U))) | (mode << (n * 2U));
}

/* Час очікування в циклах з обмеженням, щоб збій периферії (або симулятора) не завісив МК. */
static int wait_set(volatile uint32_t *reg, uint32_t mask)
{
    uint32_t n = 100000U;
    while ((*reg & mask) == 0U) {
        if (--n == 0U) {
            return -1;
        }
    }
    return 0;
}

/* ---- ADC1 IN0 (PA0) --------------------------------------------------- */

static int adc_init(void)
{
    volatile uint32_t d;

    RCC->IOPENR |= RCC_IOPENR_GPIOAEN;
    RCC->APBENR2 |= RCC_APBENR2_ADCEN;
    platform_gpio_config(BOARD_POT_PORT, BOARD_POT_PIN, PLATFORM_GPIO_ANALOG, 0, 0);

    ADC1->CFGR2 = ADC_CFGR2_CKMODE_0;          /* тактування PCLK/2, як ADC_CLOCK_SYNC_PCLK_DIV2 */
    ADC1->CR = ADC_CR_ADVREGEN;                /* регулятор: tADCVREG_STUP = 20 мкс */
    for (d = 0; d < 400U; d++) {
    }
    ADC1->CFGR1 = 0;                           /* 12 біт, праве вирівнювання, одиночне, програмний старт */
    ADC1->SMPR = ADC_SMPR_SMP1_1 | ADC_SMPR_SMP1_0; /* 12,5 такту */
    ADC1->ISR = ADC_ISR_CCRDY;
    ADC1->CHSELR = ADC_CHSELR_CHSEL0;          /* канал 0 = PA0 */
    (void)wait_set(&ADC1->ISR, ADC_ISR_CCRDY);
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    return wait_set(&ADC1->ISR, ADC_ISR_ADRDY);
}

uint16_t platform_adc_read(void)
{
    ADC1->ISR = ADC_ISR_EOC | ADC_ISR_EOS | ADC_ISR_OVR;
    ADC1->CR |= ADC_CR_ADSTART;
    if (wait_set(&ADC1->ISR, ADC_ISR_EOC) != 0) {
        return 0;
    }
    return (uint16_t)ADC1->DR;
}

/* ---- TIM3 CH1 (PA6): PWM для серво ------------------------------------ */

static int pwm_init(void)
{
    RCC->IOPENR |= RCC_IOPENR_GPIOAEN;
    RCC->APBENR1 |= RCC_APBENR1_TIM3EN;
    platform_gpio_config(BOARD_SERVO_PORT, BOARD_SERVO_PIN, PLATFORM_GPIO_AF, BOARD_SERVO_AF, 0);

    TIM3->CR1 = 0;
    TIM3->PSC = BOARD_SERVO_TIM_PRESCALER;      /* тік 1 мкс */
    TIM3->ARR = BOARD_SERVO_TIM_PERIOD;         /* 20 мс */
    TIM3->CCR1 = 1500U;
    /* PWM1 з preload регістра порівняння (OC1PE): нове значення діє з наступного періоду */
    TIM3->CCMR1 = TIM_CCMR1_OC1M_2 | TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1PE;
    TIM3->CCER = TIM_CCER_CC1E;
    TIM3->EGR = TIM_EGR_UG;
    TIM3->CR1 = TIM_CR1_CEN;
    return 0;
}

void platform_servo_set_us(uint16_t us)
{
    if (us < 500U) {
        us = 500U;
    }
    if (us > 2500U) {
        us = 2500U;
    }
    TIM3->CCR1 = us; /* тік = 1 мкс */
}

uint32_t platform_servo_update_wait_us(void)
{
    /* Регістр порівняння має preload (OC1PE): нове значення ширини діє з наступної події
     * оновлення, тобто з початку наступного періоду. */
    return (BOARD_SERVO_TIM_PERIOD + 1U) - TIM3->CNT;
}

/* ---- USART2: 115200 8N1 (PA2 TX, PA3 RX) ------------------------------ */

void platform_uart_init(void)
{
    RCC->IOPENR |= RCC_IOPENR_GPIOAEN;
    RCC->APBENR1 |= RCC_APBENR1_USART2EN;
    platform_gpio_config(GPIOA, GPIO_PIN_2, PLATFORM_GPIO_AF, 1U, 0);
    platform_gpio_config(GPIOA, GPIO_PIN_3, PLATFORM_GPIO_AF, 1U, 0);
    USART2->CR1 = 0;
    USART2->BRR = (SystemCoreClock + 115200U / 2U) / 115200U;
    USART2->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

/* ---- Тактування: HSI 48 МГц без дільника ------------------------------ */

void platform_clock_init(void)
{
    /* Після скидання HSISYS = HSI48 / 4 = 12 МГц. Для 48 МГц flash потрібна 1 затримка. */
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_0;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_0) {
    }
    RCC->CR &= ~RCC_CR_HSIDIV;
    (void)wait_set(&RCC->CR, RCC_CR_HSIRDY);
    SystemCoreClockUpdate();
    (void)HAL_InitTick(TICK_INT_PRIORITY);
}

/* ---- Часова база HAL на TIM14 ------------------------------------------
 * ЛР4: SysTick забирає FreeRTOS, тому HAL_GetTick() і лічильник тактів для вимірювань
 * переведено на TIM14 в обох варіантах прошивки (super loop і FreeRTOS), щоб вимірювальний
 * код був однаковий. TIM14 рахує такти ядра 0 ... 47999 і раз на 1 мс викликає HAL_IncTick().
 * Пріоритет 0 (найвищий): переривання часу витісняє всі інші, тому uwTick завжди актуальний,
 * крім ділянок із забороненими перериваннями (див. time_parts). */
HAL_StatusTypeDef HAL_InitTick(uint32_t TickPriority)
{
    (void)TickPriority;
    RCC->APBENR2 |= RCC_APBENR2_TIM14EN;
    TIM14->CR1 = 0;
    TIM14->PSC = 0;
    TIM14->ARR = (SystemCoreClock / 1000U) - 1U;
    TIM14->EGR = TIM_EGR_UG;
    TIM14->SR = 0;
    TIM14->DIER = TIM_DIER_UIE;
    NVIC_SetPriority(TIM14_IRQn, BOARD_TIMEBASE_IRQ_PRIO);
    NVIC_EnableIRQ(TIM14_IRQn);
    TIM14->CR1 = TIM_CR1_CEN;
    uwTickPrio = BOARD_TIMEBASE_IRQ_PRIO;
    return HAL_OK;
}

void TIM14_IRQHandler(void)
{
    TIM14->SR = ~TIM_SR_UIF;
    HAL_IncTick();
}

/* ---- Кнопка, LED, час ------------------------------------------------- */

int platform_button_level(void)
{
    return (User_Button_GPIO_Port->IDR & User_Button_Pin) != 0U;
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
    Led_GPIO_Port->ODR ^= Led_Pin;
}

uint32_t platform_millis(void)
{
    return HAL_GetTick();
}

/* ======================= ЛР3: час, UART, EXTI, службові піни, пам'ять ======================= */

/* ---- Лічильник тактів на TIM14 --------------------------------------------------------
 * TIM14 лічить угору 0 ... 47999 і перезапускається раз на 1 мс; обробник збільшує uwTick.
 * Час (такти) = uwTick * (ARR + 1) + CNT. 32 біти переповнюються раз на ~89,5 с.
 * ЛР3 використовувала SysTick; у ЛР4 SysTick належить FreeRTOS (див. HAL_InitTick вище). */
static volatile uint32_t s_last_cycles; /* останнє видане значення, для захисту в ISR */

static void time_parts(uint32_t *ms, uint32_t *sub)
{
    uint32_t m;
    uint32_t c;
    uint32_t tick = TIM14->ARR + 1U;

    if (__get_PRIMASK() == 0U) {
        /* Переривання дозволені: TIM14 (найвищий пріоритет) обробляється одразу після
         * перезапуску, тож якщо між читаннями uwTick і CNT він стався, uwTick уже інший. */
        do {
            m = uwTick;
            c = TIM14->CNT;
        } while (m != uwTick);
    } else {
        /* Переривання заборонені (критична секція FreeRTOS, PendSV, SysTick): перезапуск
         * видно лише за прапорцем UIF, який скидає обробник TIM14. */
        m = uwTick;
        c = TIM14->CNT;
        if ((TIM14->SR & TIM_SR_UIF) != 0U) {
            c = TIM14->CNT;
            m++;
        }
        /* Час не може зменшуватись (захист, як у ЛР3). */
        while ((int32_t)((m * tick + c) - s_last_cycles) < 0) {
            m++;
        }
    }
    *ms = m;
    *sub = c;
    s_last_cycles = m * tick + c;
}

uint32_t platform_cycles(void)
{
    uint32_t ms;
    uint32_t sub;
    time_parts(&ms, &sub);
    return ms * (TIM14->ARR + 1U) + sub;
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
    NVIC_SetPriority(USART2_IRQn, BOARD_UART_RX_IRQ_PRIO);
    NVIC_EnableIRQ(USART2_IRQn);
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
            platform_uart_line_hook();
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
        platform_button_hook();
    }
}

__attribute__((weak)) void platform_button_hook(void) {}
__attribute__((weak)) void platform_uart_line_hook(void) {}

void platform_uart_puts_raw(const char *s)
{
    while (*s != '\0') {
        while ((USART2->ISR & USART_ISR_TXE_TXFNF) == 0U) {
        }
        USART2->TDR = (uint8_t)*s++;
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
uint32_t platform_button_bursts(void) { return s_btn_bursts; }
uint32_t platform_button_burst_time(void) { return s_btn_t_burst; }

/* ---- Службові піни ---------------------------------------------------------------------- */
static const uint16_t k_probe_pins[4] = {
    BOARD_PROBE0_PIN, BOARD_PROBE1_PIN, BOARD_PROBE2_PIN, BOARD_PROBE3_PIN
};

static void probes_init(void)
{
    unsigned i;
    RCC->IOPENR |= RCC_IOPENR_GPIOBEN;
    BOARD_PROBE_PORT->BRR = BOARD_PROBE0_PIN | BOARD_PROBE1_PIN | BOARD_PROBE2_PIN | BOARD_PROBE3_PIN;
    for (i = 0; i < 4U; i++) {
        platform_gpio_config(BOARD_PROBE_PORT, k_probe_pins[i], PLATFORM_GPIO_OUT, 0, 0);
    }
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
    int err = 0;

    /* Кнопка B1 (PC13) підключається між піном і GND (у Wokwi - wokwi-pushbutton), тому
     * потрібна внутрішня підтяжка; полярність все одно визначаємо за станом у спокої.
     * EXTI на обох фронтах (ЛР3): мітка часу натискання в перериванні. */
    RCC->IOPENR |= RCC_IOPENR_GPIOCEN;
    platform_gpio_config(User_Button_GPIO_Port, User_Button_Pin, PLATFORM_GPIO_IN, 0, PLATFORM_PULL_UP);
    EXTI->EXTICR[3] = (EXTI->EXTICR[3] & ~(0xFFUL << 8)) | (0x02UL << 8); /* лінія 13 <- порт C */
    EXTI->RTSR1 |= User_Button_Pin;
    EXTI->FTSR1 |= User_Button_Pin;
    EXTI->RPR1 = User_Button_Pin;
    EXTI->FPR1 = User_Button_Pin;
    EXTI->IMR1 |= User_Button_Pin;
    NVIC_SetPriority(EXTI4_15_IRQn, BOARD_BTN_IRQ_PRIO);
    NVIC_EnableIRQ(EXTI4_15_IRQn);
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
