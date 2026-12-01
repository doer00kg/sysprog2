#include "traj.h"

void traj_init(traj_t *t)
{
    unsigned i;
    /* Порожні позиції - нейтраль серво: тоді DUMP завжди передає однаковий обсяг даних
     * і його тривалість можна порівнювати між прогонами. */
    for (i = 0; i < TRAJ_CAP; i++) {
        t->buf[i] = TRAJ_FILL_US;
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
    t->buf[t->count++] = us;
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
    *us = t->buf[t->pos++];
    return 1;
}

void traj_stop(traj_t *t)
{
    t->mode = TRAJ_IDLE;
}
