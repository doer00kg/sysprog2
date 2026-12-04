#include "fmt.h"

typedef struct {
    char  *buf;
    size_t size;
    size_t len;
} sink_t;

static void put(sink_t *s, char c)
{
    if (s->len + 1U < s->size) {
        s->buf[s->len] = c;
    }
    s->len++;
}

static void put_num(sink_t *s, unsigned long v, unsigned base, int upper, int neg,
                    unsigned width, char pad)
{
    char tmp[12];
    unsigned n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v != 0U && n < sizeof tmp);
    if (neg) {
        if (pad == '0') {
            put(s, '-');
        } else {
            tmp[n++] = '-';
        }
        if (width > 0U) {
            width--;
        }
    }
    while (width > n) {
        put(s, pad);
        width--;
    }
    while (n > 0U) {
        put(s, tmp[--n]);
    }
}

int fmt_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    sink_t s;
    s.buf = buf;
    s.size = size;
    s.len = 0;

    while (*fmt != '\0') {
        char pad = ' ';
        unsigned width = 0;
        int is_long = 0;
        char c = *fmt++;

        if (c != '%') {
            put(&s, c);
            continue;
        }
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10U + (unsigned)(*fmt++ - '0');
        }
        while (*fmt == 'l') {
            is_long = 1;
            fmt++;
        }
        c = *fmt;
        if (c == '\0') {
            break;
        }
        fmt++;
        switch (c) {
        case 'd':
        case 'i': {
            long v = is_long ? va_arg(ap, long) : (long)va_arg(ap, int);
            unsigned long u = (v < 0) ? (0UL - (unsigned long)v) : (unsigned long)v;
            put_num(&s, u, 10U, 0, v < 0, width, pad);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            unsigned long v = is_long ? va_arg(ap, unsigned long)
                                      : (unsigned long)va_arg(ap, unsigned int);
            put_num(&s, v, (c == 'u') ? 10U : 16U, c == 'X', 0, width, pad);
            break;
        }
        case 's': {
            const char *str = va_arg(ap, const char *);
            size_t n = 0;
            if (str == NULL) {
                str = "(null)";
            }
            while (str[n] != '\0') {
                n++;
            }
            while (width > n) {
                put(&s, ' ');
                width--;
            }
            while (*str != '\0') {
                put(&s, *str++);
            }
            break;
        }
        case 'c':
            put(&s, (char)va_arg(ap, int));
            break;
        default: /* '%' та невідомі специфікатори друкуються як є */
            put(&s, c);
            break;
        }
    }
    if (size > 0U) {
        buf[(s.len < size) ? s.len : size - 1U] = '\0';
    }
    return (int)((s.len < size) ? s.len : (size > 0U ? size - 1U : 0U));
}

int fmt_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = fmt_vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
