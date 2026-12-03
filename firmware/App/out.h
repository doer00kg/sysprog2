/**
 * @file out.h
 * @brief Вивід рядка в UART (блокувальний) з вимірюванням його вартості.
 *
 * Кожен виклик формує рядок у статичному буфері й передає його через platform_uart_write.
 * На час передачі піднімається службовий пін PLATFORM_PROBE_UART, а тривалість
 * накопичується в лічильниках: так видно, скільки часу super loop витрачає на лог.
 */
#ifndef OUT_H
#define OUT_H

#include <stdint.h>

#define OUT_LINE_MAX 256U

/** Сформувати й надіслати рядок. Повертає кількість надісланих байтів. */
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
int out(const char *fmt, ...);

/** Скільки байтів надіслано від старту (або від out_reset). */
uint32_t out_bytes(void);
/** Скільки тактів ядро провело в блокувальній передачі. */
uint32_t out_cycles(void);
/** Найдовший окремий виклик out(), такти. */
uint32_t out_max_cycles(void);
void out_reset(void);
/** ЛР4: взаємне виключення для UART між задачами ОС (у super loop не задається). */
void out_set_lock(void (*lock)(void), void (*unlock)(void));

#endif /* OUT_H */
