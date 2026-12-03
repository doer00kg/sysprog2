#include "out.h"
#include <stdarg.h>
#include "fmt.h"
#include "platform.h"

static char     s_line[OUT_LINE_MAX];
static uint32_t s_bytes;
static uint32_t s_cycles;
static uint32_t s_max_cycles;
static void (*s_lock)(void);
static void (*s_unlock)(void);

void out_set_lock(void (*lock)(void), void (*unlock)(void))
{
    s_lock = lock;
    s_unlock = unlock;
}

int out(const char *fmt, ...)
{
    int n;
    uint32_t t0;
    uint32_t dt;
    va_list ap;

    if (s_lock != 0) {
        s_lock(); /* буфер рядка і лічильники спільні: формування теж під замком */
    }
    va_start(ap, fmt);
    n = fmt_vsnprintf(s_line, sizeof s_line, fmt, ap);
    va_end(ap);

    platform_probe(PLATFORM_PROBE_UART, 1);
    t0 = platform_cycles();
    platform_uart_write(s_line, (uint32_t)n);
    dt = platform_cycles() - t0;
    platform_probe(PLATFORM_PROBE_UART, 0);

    s_bytes += (uint32_t)n;
    s_cycles += dt;
    if (dt > s_max_cycles) {
        s_max_cycles = dt;
    }
    if (s_unlock != 0) {
        s_unlock();
    }
    return n;
}

uint32_t out_bytes(void) { return s_bytes; }
uint32_t out_cycles(void) { return s_cycles; }
uint32_t out_max_cycles(void) { return s_max_cycles; }

void out_reset(void)
{
    s_bytes = 0;
    s_cycles = 0;
    s_max_cycles = 0;
}
