#include "metrics.h"

const uint32_t jit_bin_upper_us[JIT_BINS - 1U] = { 50U, 100U, 250U, 500U, 1000U, 2000U, 5000U };

void perf_reset(perf_stat_t *s)
{
    s->n = 0;
    s->min_cyc = 0;
    s->max_cyc = 0;
    s->sum_us = 0;
}

void perf_add(perf_stat_t *s, uint32_t cycles, uint32_t cyc_per_us)
{
    if (s->n == 0U || cycles < s->min_cyc) {
        s->min_cyc = cycles;
    }
    if (cycles > s->max_cyc) {
        s->max_cyc = cycles;
    }
    s->sum_us += cycles / cyc_per_us;
    s->n++;
}

uint32_t perf_avg_us(const perf_stat_t *s)
{
    return (s->n != 0U) ? s->sum_us / s->n : 0U;
}

void jitter_reset(jitter_t *j)
{
    unsigned i;
    j->n = 0;
    j->min_us = 0;
    j->max_us = 0;
    j->missed = 0;
    for (i = 0; i < JIT_BINS; i++) {
        j->hist[i] = 0;
    }
}

void jitter_add(jitter_t *j, uint32_t dt_us, uint32_t period_us)
{
    int32_t jit = (int32_t)dt_us - (int32_t)period_us;
    uint32_t mag = (jit < 0) ? (uint32_t)(-jit) : (uint32_t)jit;
    unsigned b = 0;

    if (j->n == 0U || jit < j->min_us) {
        j->min_us = jit;
    }
    if (j->n == 0U || jit > j->max_us) {
        j->max_us = jit;
    }
    if (period_us != 0U && dt_us > 2U * period_us) {
        j->missed += dt_us / period_us - 1U;
    }
    while (b < JIT_BINS - 1U && mag >= jit_bin_upper_us[b]) {
        b++;
    }
    j->hist[b]++;
    j->n++;
}

uint32_t jitter_p99_le_us(const jitter_t *j)
{
    uint32_t need;
    uint32_t acc = 0;
    unsigned b;

    if (j->n == 0U) {
        return 0U;
    }
    need = j->n - j->n / 100U; /* щонайменше 99 % значень */
    for (b = 0; b < JIT_BINS; b++) {
        acc += j->hist[b];
        if (acc >= need) {
            return (b < JIT_BINS - 1U) ? jit_bin_upper_us[b] : 0xFFFFFFFFU;
        }
    }
    return 0xFFFFFFFFU;
}
