/**
 * @file cmd.h
 * @brief Командний інтерфейс UART: збирання рядка з байтів і розбір команди.
 *
 * Команди (регістр не важливий, закінчуються '\n', '\r' ігнорується):
 *   STATS        - вивести всі метрики (рядки STAT/LAT/JIT/LOAD/RX/BTN/MEM)
 *   RESET        - обнулити метрики
 *   VER          - версія прошивки (git-хеш)
 *   MEM          - стек, heap, розміри буферів
 *   LOG n        - періодичний лог [LOG]: 1 увімкнути, 0 вимкнути
 *   PERIOD n     - період опитування IMU, мс (1...100)
 *   BURN n       - додати n мкс штучної роботи в задачу IMU (пошук точки зламу)
 *   FAULT n      - відмова I2C: 0 немає, 1 NACK, 2 timeout
 *   REC / PLAY / STOP - запис, відтворення, зупинка траєкторії
 *   DUMP         - вивантажити весь буфер траєкторії в UART (довга операція)
 *   PING         - відповідь PONG із затримкою «команда -> відповідь»
 *   HELP         - перелік команд
 * Окремий байт '!' (без '\n') - маркер події для вимірювання FR-10; його ловить переривання.
 */
#ifndef CMD_H
#define CMD_H

#include <stdint.h>

#define CMD_LINE_MAX 24U

typedef enum {
    CMD_NONE = 0,
    CMD_UNKNOWN,
    CMD_STATS,
    CMD_RESET,
    CMD_VER,
    CMD_MEM,
    CMD_LOG,
    CMD_PERIOD,
    CMD_BURN,
    CMD_FAULT,
    CMD_REC,
    CMD_PLAY,
    CMD_STOP,
    CMD_DUMP,
    CMD_PING,
    CMD_HELP,
    /* ЛР4: команди варіанта FreeRTOS (у super loop відповідають ERR rtos) */
    CMD_TASKS,
    CMD_STACK,
    CMD_HEAP,
    CMD_HOLD,
    CMD_HOG,
    CMD_LOCK,
    CMD_STARVE,
    CMD_QFLOOD,
    CMD_ALLOC,
    CMD_OVF,
    CMD_CSW,
    /* ЛР5: черги і пули подій QP/C */
    CMD_QSTAT
} cmd_id_t;

typedef struct {
    char    buf[CMD_LINE_MAX];
    uint8_t len;
    uint8_t too_long; /* рядок довший за буфер: буде відкинутий */
} cmd_line_t;

typedef struct {
    cmd_id_t id;
    int      has_arg;
    int32_t  arg;
} cmd_t;

void cmd_line_init(cmd_line_t *l);
/** Додати байт. Повертає 1, коли рядок завершено ('\n') і він у l->buf (з '\0'). */
int cmd_feed(cmd_line_t *l, char c);
cmd_t cmd_parse(const char *line);

#endif /* CMD_H */
