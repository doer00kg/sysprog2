/**
 * @file fmt.h
 * @brief Мінімальне форматування рядків замість printf з newlib-nano.
 *
 * Навіщо (ЛР3): printf тягнув у прошивку всю підсистему stdio newlib (vfprintf, fvwrite,
 * findfp, fflush, makebuf, malloc ...) - близько 6 КБ flash із 32 КБ, а також буфер stdout
 * у heap. Тут підтримано лише те, що використовує прошивка:
 *   %d %i %u %x %X %s %c %%, модифікатор l, ширина і заповнення нулями (%02X, %5u).
 * Чиста функція без залежностей від платформи: тестується на хості.
 */
#ifndef FMT_H
#define FMT_H

#include <stdarg.h>
#include <stddef.h>

/** Як vsnprintf: результат завжди закінчується '\0'; повертає кількість записаних символів. */
int fmt_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
#if defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
int fmt_snprintf(char *buf, size_t size, const char *fmt, ...);

#endif /* FMT_H */
