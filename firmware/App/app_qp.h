/**
 * @file app_qp.h
 * @brief ЛР5: сигнали подій і активні об'єкти Motion-Mirror на QP/C (make VARIANT=qpc).
 */
#ifndef APP_QP_H
#define APP_QP_H

#include "qpc.h"

enum AppSignals {
    BUTTON_SIG = Q_USER_SIG, /* ISR EXTI -> Btn: почалась пачка фронтів кнопки */
    SETTLE_SIG,              /* Btn: минула пауза на дребезг (часова подія) */
    TICK_SIG,                /* Imu: період опитування (часова подія) */
    BUS_REQ_SIG,             /* Hk -> Imu (власник шини): запит обміну по I2C */
    BUS_DONE_SIG,            /* Imu -> Hk: результат обміну */
    RETRY_SIG,               /* Imu у fault: перевірити шину знову (часова подія) */
    TRAJ_TICK_SIG,           /* Traj: період 20 мс (часова подія) */
    LINE_SIG,                /* ISR USART2 -> Console: кінець рядка або маркер руху */
    START_SIG,               /* Console: перший крок після старту планувальника */
    LOG_TICK_SIG,            /* Console: 100 мс - лог, світлодіод, завантаження */
    PRINT_SIG,               /* Btn, Traj -> Console: подія для журналу */
    DUMP_STEP_SIG,           /* Hk -> Console: наступний рядок DUMP */
    PACE_SIG,                /* Console -> Hk: рядок DUMP виведено, черга за фоновим AO */
    CFG_SIG,                 /* Console -> Traj, Hk: параметр сценарію інверсії */
    HOG_TICK_SIG,            /* Traj: наступна порція навантаження (HOG n) */
    HK_TICK_SIG,             /* Hk: 100 мс - службове читання шини */
    MAX_SIG
};

extern QActive * const AO_Btn;
extern QActive * const AO_Imu;
extern QActive * const AO_Console;
extern QActive * const AO_Traj;
extern QActive * const AO_Hk;

#endif /* APP_QP_H */
