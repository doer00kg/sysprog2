/**
 * @file traj.h
 * @brief Запис і відтворення траєкторії серво (FR-11, FR-12) у буфері RAM.
 *
 * Зберігається ширина імпульсу серво (мкс) з частотою 50 Гц. Ємність обмежена RAM
 * мікроконтролера (12 КБ): TRAJ_CAP значень по 2 байти = 4000 байт = 40 с запису.
 */
#ifndef TRAJ_H
#define TRAJ_H

#include <stdint.h>

#define TRAJ_CAP        2000U
#define TRAJ_PERIOD_MS  20U
#define TRAJ_FILL_US    1500U

typedef enum { TRAJ_IDLE = 0, TRAJ_REC, TRAJ_PLAY } traj_mode_t;

typedef struct {
    uint16_t    buf[TRAJ_CAP];
    uint16_t    count;  /* скільки значень записано */
    uint16_t    pos;    /* позиція відтворення */
    traj_mode_t mode;
} traj_t;

void traj_init(traj_t *t);
void traj_rec_start(traj_t *t);
/** Додати значення під час запису. 0 - буфер заповнено, запис зупинено. */
int traj_rec_push(traj_t *t, uint16_t us);
/** Почати відтворення. 0 - нічого відтворювати. */
int traj_play_start(traj_t *t);
/** Наступне значення під час відтворення. 0 - кінець, відтворення зупинено. */
int traj_play_next(traj_t *t, uint16_t *us);
void traj_stop(traj_t *t);

#endif /* TRAJ_H */
