#include "fake_platform.h"
#include "platform.h"
#include <stddef.h>

fake_i2c_t *fake_plat_i2c;
uint32_t    fake_plat_millis;
uint16_t    fake_plat_adc;
int         fake_plat_button;
int         fake_plat_init_err;
uint16_t    fake_plat_servo_us;
int         fake_plat_servo_calls;
int         fake_plat_led_toggles;

char        fake_plat_out[16384];
unsigned    fake_plat_out_len;
const char *fake_plat_rx;
int         fake_plat_mark;
uint32_t    fake_plat_presses;
int         fake_plat_press_pending;
int         fake_plat_fault;
static uint32_t s_cycle_extra;
static uint32_t s_rx_bytes;

/* Версія збірки на хості (на платі генерується Makefile-ом прошивки). */
const char g_fw_version[] = "host";

static i2c_bus_t s_bus;

void fake_plat_reset(fake_i2c_t *i2c)
{
    fake_plat_i2c = i2c;
    fake_plat_millis = 1000;
    fake_plat_adc = 1365; /* підсилення 1.0 */
    fake_plat_button = 0;
    fake_plat_init_err = 0;
    fake_plat_servo_us = 0;
    fake_plat_servo_calls = 0;
    fake_plat_led_toggles = 0;
    fake_plat_out_len = 0;
    fake_plat_out[0] = '\0';
    fake_plat_rx = "";
    fake_plat_mark = 0;
    fake_plat_presses = 0;
    fake_plat_press_pending = 0;
    fake_plat_fault = 0;
    s_cycle_extra = 0;
    s_rx_bytes = 0;
}

/* Час: мілісекунди задає тест, а кожен виклик додає кілька «тактів», щоб цикли очікування
 * (burn) не зависали на хості. */
uint32_t platform_cycles(void)
{
    s_cycle_extra += 48U;
    return fake_plat_millis * 48000U + s_cycle_extra;
}
uint32_t platform_cycles_per_us(void) { return 48U; }
uint32_t platform_time_us(void) { return fake_plat_millis * 1000U; }

void platform_uart_write(const char *data, uint32_t len)
{
    while (len-- > 0U) {
        if (fake_plat_out_len + 1U < sizeof fake_plat_out) {
            fake_plat_out[fake_plat_out_len++] = *data;
            fake_plat_out[fake_plat_out_len] = '\0';
        }
        data++;
    }
}

int platform_uart_getc(void)
{
    if (fake_plat_rx == NULL || *fake_plat_rx == '\0') {
        return -1;
    }
    s_rx_bytes++;
    return (unsigned char)*fake_plat_rx++;
}

int platform_uart_take_eol(uint32_t *t_cycles)
{
    *t_cycles = platform_cycles();
    return 1;
}

int platform_uart_take_mark(uint32_t *t_cycles)
{
    if (!fake_plat_mark) {
        return 0;
    }
    fake_plat_mark = 0;
    *t_cycles = platform_cycles();
    return 1;
}

uint32_t platform_uart_rx_bytes(void) { return s_rx_bytes; }
uint32_t platform_uart_rx_dropped(void) { return 0; }
uint32_t platform_uart_rx_overruns(void) { return 0; }
uint32_t platform_uart_rx_capacity(void) { return 127; }

int platform_button_take_press(uint32_t *t_cycles)
{
    if (!fake_plat_press_pending) {
        return 0;
    }
    fake_plat_press_pending = 0;
    *t_cycles = platform_cycles() - 48000U * 20U; /* натискання 20 мс тому */
    return 1;
}
uint32_t platform_button_presses(void) { return fake_plat_presses; }
uint32_t platform_button_bursts(void) { return fake_plat_presses * 2U - 1U; }

void platform_probe(unsigned n, int on) { (void)n; (void)on; }
uint32_t platform_servo_update_wait_us(void) { return 0; }

void platform_i2c_set_fault(int mode) { fake_plat_fault = mode; }
int platform_i2c_fault(void) { return fake_plat_fault; }

void platform_stack_paint(void) {}
uint32_t platform_stack_used(void) { return 0; }
uint32_t platform_stack_reserved(void) { return 1024; }
uint32_t platform_stack_painted(void) { return 0; }
uint32_t platform_heap_used(void) { return 0; }

int platform_init(void) { return fake_plat_init_err; }
uint32_t platform_millis(void) { return fake_plat_millis; }

const i2c_bus_t *platform_i2c_bus(void)
{
    s_bus = fake_i2c_bus(fake_plat_i2c);
    return &s_bus;
}

int platform_i2c_probe(uint8_t addr7) { return addr7 == fake_plat_i2c->dev_addr; }
uint16_t platform_adc_read(void) { return fake_plat_adc; }

void platform_servo_set_us(uint16_t us)
{
    fake_plat_servo_us = us;
    fake_plat_servo_calls++;
}

int platform_button_pressed(void) { return fake_plat_button; }
void platform_led_toggle(void) { fake_plat_led_toggles++; }
int platform_button_level(void) { return fake_plat_button; }
uint32_t platform_i2c_last_error(void) { return 0; }
uint32_t platform_i2c_busy_recoveries(void) { return 0; }
