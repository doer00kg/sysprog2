/**
 * @file app.h
 * @brief Motion-Mirror: самоперевірка при старті та основний цикл.
 *        Викликається з Core/Src/main.c; про HAL не знає.
 */
#ifndef APP_H
#define APP_H

/**
 * Самоперевірка (bring-up). У UART друкується по рядку на кожну перевірку у форматі
 *   [SELFTEST] <назва> key=value ... result=OK|FAIL
 * і підсумок "[SELFTEST] summary pass=N fail=M". Повертає кількість невдалих перевірок.
 */
int app_init(void);

/** Один крок головного циклу super loop (ЛР3; також використовують хостові тести). */
void app_step(void);

/** Запустити модель виконання: super loop або планувальник FreeRTOS. Не повертається. */
void app_run(void);

#endif /* APP_H */
