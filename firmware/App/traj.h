/**
 * @file traj.h
 * @brief Запис і відтворення траєкторії серво (FR-11, FR-12) у буфері RAM.
 *
 * Зберігається ширина імпульсу серво з частотою 50 Гц. Ємність обмежена RAM мікроконтролера
 * (12 КБ). ЛР4: значення стиснуто до 1 байта (крок 8 мкс, 500 ... 2500 мкс), щоб звільнити
 * 2 КБ RAM під стеки задач FreeRTOS: TRAJ_CAP значень = 2000 байт = 40 с запису, як у ЛР3.
 * Крок 8 мкс ~ 0,7 градуса серво - менше за мертву зону серво (FR-06).
 */
#ifndef TRAJ_H
#define TRAJ_H

#include <stdint.h>

#define TRAJ_CAP        2000U
#define TRAJ_PERIOD_MS  20U
#define TRAJ_FILL_US    1500U
#define TRAJ_US_MIN     500U
#define TRAJ_US_STEP    8U

typedef enum { TRAJ_IDLE = 0, TRAJ_REC, TRAJ_PLAY } traj_mode_t;

typedef struct {
    uint8_t     buf[TRAJ_CAP]; /* (us - 500) / 8 */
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
/** Значення i-ї позиції буфера в мкс (для DUMP). */
uint16_t traj_get(const traj_t *t, unsigned i);

#endif /* TRAJ_H */
