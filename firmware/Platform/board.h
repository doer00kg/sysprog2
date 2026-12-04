/**
 * @file board.h
 * @brief Єдине місце, де записано зв'язок "функція - пін - периферія" для
 *        NUCLEO-C031C6. Відповідає таблиці docs/pinout.md.
 *
 *  Функція        Пін    AF    Периферія / сигнал     Роз'єм Arduino
 *  I2C SCL        PB8    AF6   I2C1_SCL               D15
 *  I2C SDA        PB9    AF6   I2C1_SDA               D14
 *  UART TX (VCP)  PA2    AF1   USART2_TX              - (morpho, ST-LINK)
 *  UART RX (VCP)  PA3    AF1   USART2_RX              - (morpho, ST-LINK)
 *  Потенціометр   PA0    -     ADC1_IN0               A0
 *  Серво (PWM)    PA6    AF1   TIM3_CH1               D12
 *  Кнопка B1      PC13   -     GPIO (вхід, pull-up)  -   (полярність - автоматично)
 *  LED LD4        PA5    -     GPIO (вихід)           D13
 */
#ifndef BOARD_H
#define BOARD_H

#include "main.h"

/* PWM серво: тік таймера 1 мкс, період 20 мс (50 Гц) */
#define BOARD_SERVO_TIM_PRESCALER   47U      /* 48 МГц / (47 + 1) = 1 МГц */
#define BOARD_SERVO_TIM_PERIOD      19999U   /* 20000 тіків = 20 мс */
#define BOARD_SERVO_PIN             GPIO_PIN_6
#define BOARD_SERVO_PORT            GPIOA
#define BOARD_SERVO_AF              GPIO_AF1_TIM3

#define BOARD_POT_PIN               GPIO_PIN_0
#define BOARD_POT_PORT              GPIOA

/* Тайм-аут одного I2C-запиту, мс */
#define BOARD_I2C_TIMEOUT_MS        50U

/* ЛР3: службові піни (вихід push-pull) для логічного аналізатора, усі на GPIOB,
 * щоб перемикати одним записом у BSRR. На Nucleo: PB3 = D3, PB4 = D5, PB5 = D6, PB10 = D4.
 * Вільні: не зайняті ні периферією проєкту, ні бортовими компонентами (UM2953, табл. 11). */
#define BOARD_PROBE_PORT            GPIOB
#define BOARD_PROBE0_PIN            GPIO_PIN_3   /* IMU */
#define BOARD_PROBE1_PIN            GPIO_PIN_4   /* реакція */
#define BOARD_PROBE2_PIN            GPIO_PIN_5   /* вивід UART */
#define BOARD_PROBE3_PIN            GPIO_PIN_10  /* АЦП */

/* ЛР3: пріоритети переривань (Cortex-M0+: 0 - найвищий, 3 - найнижчий).
 * EXTI кнопки = 0 (задав CubeMX), прийом UART = 1, SysTick = 3 (TICK_INT_PRIORITY). */
#define BOARD_UART_RX_IRQ_PRIO      1U

/* ЛР3: кільцевий буфер прийому UART, байт */
#define BOARD_UART_RX_RING          128U

/* ЛР3: блокування дребезгу в перериванні кнопки для підрахунку натискань, мс */
#define BOARD_BTN_LOCKOUT_MS        30U

#endif /* BOARD_H */
