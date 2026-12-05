/**
 * @file platform.h
 * @brief Нейтральний інтерфейс до плати для прикладного шару.
 *
 * У цьому заголовку немає жодних типів HAL: App користується лише ним.
 * Реалізація (platform.c) викликає HAL; у хостових тестах її замінює
 * tests/fakes/fake_platform.c.
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include "i2c_bus.h"

#define PLATFORM_ERR_ADC 0x01
#define PLATFORM_ERR_PWM 0x02

/** Ініціалізувати ADC, PWM, кнопку (EXTI), прийом UART і службові піни.
 *  I2C, UART і GPIO вже ініціалізовані кодом CubeMX. 0 = успіх. */
int platform_init(void);

uint32_t platform_millis(void);

/** ЛР4: тактування 48 МГц і часова база TIM14 (замість HAL RCC); викликати після HAL_Init(). */
void platform_clock_init(void);
/** ЛР4: I2C1 100 кГц на регістрах (замість HAL I2C). */
void platform_i2c_init(void);
/** ЛР4: USART2 115200 8N1 на регістрах (замість HAL UART). */
void platform_uart_init(void);

/** I2C-шина до датчиків (для драйверів у шарі Devices). */
const i2c_bus_t *platform_i2c_bus(void);

/** 1, якщо пристрій з 7-бітною адресою відповів ACK (для сканування шини). */
int platform_i2c_probe(uint8_t addr7);

/** 12-бітне значення АЦП потенціометра (0 ... 4095). */
uint16_t platform_adc_read(void);

/** Ширина PWM-імпульсу серво в мікросекундах (обмежується 500 ... 2500). */
void platform_servo_set_us(uint16_t us);

/** Скільки мікросекунд лишилось до початку наступного періоду PWM, тобто до моменту,
 *  коли нове значення ширини з'явиться на виході (регістр порівняння з preload). */
uint32_t platform_servo_update_wait_us(void);

/** 1, якщо кнопку натиснуто (сире значення, без антидребезгу).
 *  Полярність визначається автоматично: натисканням вважається зміна рівня
 *  відносно стану, який був на піні в момент platform_init(). */
int platform_button_pressed(void);

/** Сирий рівень піна кнопки (0/1), для діагностики. */
int platform_button_level(void);

/** Код помилки I2C (значення як HAL_I2C_ERROR_*: 0x04 NACK, 0x20 тайм-аут) останньої невдалої транзакції, 0 якщо збоїв не було. */
uint32_t platform_i2c_last_error(void);

/** Скільки разів довелось примусово скидати I2C через стале прапорець BUSY. */
uint32_t platform_i2c_busy_recoveries(void);

void platform_led_toggle(void);

/* ---- ЛР3: вимірювання часу -------------------------------------------------------
 * Cortex-M0+ (STM32C031) не має лічильника DWT->CYCCNT, тому лічильник тактів зібрано з
 * SysTick (лічить такти ядра всередині мілісекунди) і HAL-тіку (кількість мілісекунд).
 * Роздільність 1 такт = 1/48 МГц ~ 20,8 нс. 32-бітне значення переповнюється раз на
 * 2^32 / 48e6 ~ 89,5 с; беззнакова різниця коректна для інтервалів, коротших за це. */
uint32_t platform_cycles(void);
/** Тактів ядра на мікросекунду (48). */
uint32_t platform_cycles_per_us(void);
/** Час від старту в мікросекундах (32 біти, переповнення раз на ~71,6 хв). */
uint32_t platform_time_us(void);

/* ---- ЛР3: UART ------------------------------------------------------------------- */
/** Блокувальна передача (чекає вільного регістра TDR на кожен байт). */
void platform_uart_write(const char *data, uint32_t len);
/** Наступний прийнятий байт із кільцевого буфера (заповнюється в перериванні), або -1. */
int platform_uart_getc(void);
/** Мітка часу (такти) прийому чергового символу '\n' у порядку надходження. 1 = є. */
int platform_uart_take_eol(uint32_t *t_cycles);
/** Мітка часу байта-маркера '!' (сценарій посилає його разом зі зміною нахилу). 1 = є. */
int platform_uart_take_mark(uint32_t *t_cycles);
uint32_t platform_uart_rx_bytes(void);    /**< прийнято байтів усього */
uint32_t platform_uart_rx_dropped(void);  /**< втрачено через переповнення кільцевого буфера */
uint32_t platform_uart_rx_overruns(void); /**< апаратні переповнення приймача (ORE) */
uint32_t platform_uart_rx_capacity(void); /**< розмір кільцевого буфера, байт */

/* ---- ЛР3: кнопка через EXTI ------------------------------------------------------ */
/** Мітка часу (такти) початку останньої пачки фронтів кнопки (перший фронт після 30 мс тиші),
 *  зафіксована в перериванні. 1 = була нова пачка з минулого виклику. */
int platform_button_take_press(uint32_t *t_cycles);
/** Кількість натискань, побачених перериванням: пачки фронтів / 2 (натиснули + відпустили). */
uint32_t platform_button_presses(void);
/** Кількість пачок фронтів від старту: непарна - натискання, парна - відпускання. */
uint32_t platform_button_bursts(void);
/** Такти на початку останньої пачки фронтів (діагностика). */
uint32_t platform_button_burst_time(void);

/* ---- ЛР4: виклики з переривань для варіанта з ОС (у super loop - порожні) -------------
 * Викликаються в контексті переривання; реалізація може лише розбудити задачу (FromISR). */
void platform_button_hook(void);   /**< почалась нова пачка фронтів кнопки */
void platform_uart_line_hook(void); /**< прийнято кінець рядка або байт-маркер */
/** Вивести рядок напряму в UART (без блокувань ОС): аварійні повідомлення з хуків. */
void platform_uart_puts_raw(const char *s);

/* ---- ЛР3: службові піни для логічного аналізатора --------------------------------- */
#define PLATFORM_PROBE_IMU    0u  /* PB3, аналізатор D5: задача IMU */
#define PLATFORM_PROBE_REACT  1u  /* PB4, аналізатор D6: реакція на подію */
#define PLATFORM_PROBE_UART   2u  /* PB5, аналізатор D7: блокувальний вивід у UART */
#define PLATFORM_PROBE_ADC    3u  /* PB10, аналізатор D1: момент вимірювання АЦП */
void platform_probe(unsigned n, int on);

/* ---- ЛР3: емуляція відмови I2C (у Wokwi датчик не можна від'єднати на ходу) ------- */
#define PLATFORM_FAULT_NONE    0
#define PLATFORM_FAULT_NACK    1  /* звернення до відсутньої адреси 0x69: швидкий NACK */
#define PLATFORM_FAULT_TIMEOUT 2  /* шина «зависла»: кожна транзакція чекає повний timeout */
void platform_i2c_set_fault(int mode);
int platform_i2c_fault(void);

/* ---- ЛР3: пам'ять ---------------------------------------------------------------- */
/** Заповнити вільну RAM між heap і стеком шаблоном. Викликати першим рядком main(). */
void platform_stack_paint(void);
/** Виміряна максимальна глибина стека, байт (stack painting). */
uint32_t platform_stack_used(void);
/** Скільки байт зарезервовано під стек у лінкер-скрипті (_Min_Stack_Size). */
uint32_t platform_stack_reserved(void);
/** Розмір пофарбованої області (максимальна глибина, яку можна виміряти). */
uint32_t platform_stack_painted(void);
/** Скільки байт heap забрано через _sbrk (0, якщо malloc не використовується). */
uint32_t platform_heap_used(void);

#endif /* PLATFORM_H */
