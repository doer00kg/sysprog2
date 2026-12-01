/**
 * @file metrics.h
 * @brief Статистика часу виконання, затримок і джитера (ЛР3, розділ 5.1 методички).
 *
 * Значення додаються в тактах ядра; сума зберігається в мікросекундах (32 біти), щоб
 * не тягнути на Cortex-M0+ 64-бітне ділення. Формат виводу - по рядку на метрику:
 *   STAT name=imu n=12000 min_us=180 avg_us=195 max_us=410
 * Модуль не знає про платформу: такти на мікросекунду передаються параметром.
 */
#ifndef METRICS_H
#define METRICS_H

#include <stdint.h>

typedef struct {
    const char *name;
    uint32_t n;
    uint32_t min_cyc;
    uint32_t max_cyc;
    uint32_t sum_us;
} perf_stat_t;

void perf_reset(perf_stat_t *s);
void perf_add(perf_stat_t *s, uint32_t cycles, uint32_t cyc_per_us);
uint32_t perf_avg_us(const perf_stat_t *s);

/* Межі кошиків гістограми модуля джитера, мкс: [0,50) [50,100) ... [5000, inf) */
#define JIT_BINS 8U
extern const uint32_t jit_bin_upper_us[JIT_BINS - 1U];

typedef struct {
    uint32_t n;
    int32_t  min_us;
    int32_t  max_us;
    uint32_t missed;          /* оцінка пропущених запусків: інтервал > 2 періодів */
    uint32_t hist[JIT_BINS];  /* гістограма |джитер| */
} jitter_t;

void jitter_reset(jitter_t *j);
/** dt_us - фактичний інтервал між запусками, period_us - заданий період. */
void jitter_add(jitter_t *j, uint32_t dt_us, uint32_t period_us);
/** Верхня межа кошика, в який потрапляє 99-й перцентиль |джитера|, мкс (0xFFFFFFFF = понад). */
uint32_t jitter_p99_le_us(const jitter_t *j);

#endif /* METRICS_H */
