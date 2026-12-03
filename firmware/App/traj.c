#include "traj.h"

static uint8_t enc(uint16_t us)
{
    if (us < TRAJ_US_MIN) {
        us = TRAJ_US_MIN;
    }
    us = (uint16_t)((us - TRAJ_US_MIN + TRAJ_US_STEP / 2U) / TRAJ_US_STEP);
    return (uint8_t)((us > 250U) ? 250U : us);
}

static uint16_t dec(uint8_t v)
{
    return (uint16_t)(TRAJ_US_MIN + (uint16_t)v * TRAJ_US_STEP);
}

uint16_t traj_get(const traj_t *t, unsigned i)
{
    return dec(t->buf[i]);
}

void traj_init(traj_t *t)
{
    unsigned i;
    /* Порожні позиції - нейтраль серво: тоді DUMP завжди передає однаковий обсяг даних
     * і його тривалість можна порівнювати між прогонами. */
    for (i = 0; i < TRAJ_CAP; i++) {
        t->buf[i] = enc(TRAJ_FILL_US);
    }
    t->count = 0;
    t->pos = 0;
    t->mode = TRAJ_IDLE;
}

void traj_rec_start(traj_t *t)
{
    t->count = 0;
    t->pos = 0;
    t->mode = TRAJ_REC;
}

int traj_rec_push(traj_t *t, uint16_t us)
{
    if (t->mode != TRAJ_REC) {
        return 0;
    }
    t->buf[t->count++] = enc(us);
    if (t->count >= TRAJ_CAP) {
        t->mode = TRAJ_IDLE;
        return 0;
    }
    return 1;
}

int traj_play_start(traj_t *t)
{
    if (t->count == 0U) {
        t->mode = TRAJ_IDLE;
        return 0;
    }
    t->pos = 0;
    t->mode = TRAJ_PLAY;
    return 1;
}

int traj_play_next(traj_t *t, uint16_t *us)
{
    if (t->mode != TRAJ_PLAY || t->pos >= t->count) {
        t->mode = TRAJ_IDLE;
        return 0;
    }
    *us = dec(t->buf[t->pos++]);
    return 1;
}

void traj_stop(traj_t *t)
{
    t->mode = TRAJ_IDLE;
}
