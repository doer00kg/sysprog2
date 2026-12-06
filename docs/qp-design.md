# ЛР5: активні об'єкти QP/C поверх FreeRTOS

QP/C 8.1.6 (GPLv3), копія в `firmware/Middlewares/qpc/` (QEP, QF і порт `ports/freertos`; версія в
`VERSION.txt`). Ядро - те саме FreeRTOS V11.1.0 з ЛР4 (порт GCC/ARM_CM0, тік 1000 Гц), вбудовані ядра
QP (QV, QK, QXK) не використовуються. Збірка: `make VARIANT=qpc`; `superloop` і `freertos` збираються з
того самого дерева без змін, тож усі три прошивки мають однакову логіку продукту і вимірювальний код.

| Файл | Що в ньому |
|---|---|
| `App/app_qp.c` | п'ять AO і їхні машини станів, команди ЛР5, старт |
| `App/app_qp.h` | сигнали, вказівники на AO |
| `App/bsp.c`, `bsp.h` | єдиний прикладний файл з API FreeRTOS: колбеки QP, `Q_onError`, хук тіку, переривання, метрики ОС (TASKS, STACK, QSTAT) |
| `App/qp_config.h` | `QF_MAX_ACTIVE 7`, `QF_MAX_EPOOL 1`, `QF_MAX_TICK_RATE 1`, лічильники 1-2 байти |
| `App/app.c` | логіка продукту і вимірювання - спільні для трьох прошивок; IMU і DUMP розбито на кроки (`app_imu_begin/read/finish`, `app_dump_begin/step/end`) |
| `Rtos/FreeRTOSConfig.h` | під `APP_QP`: статичне виділення, без heap, без м'ютексів, хук IDLE, trace-макрос черги |

## Активні об'єкти і пріоритети

Пріоритет AO дорівнює пріоритету його задачі FreeRTOS. Призначено, як у ЛР4: найкоротший дедлайн -
найвищий пріоритет; довга і некритична робота (DUMP) іде у фоні.

| AO | Пріор. | Задачі ЛР4 | Стани | Запуск | Вимоги | Стек, слів | Черга |
|---|---|---|---|---|---|---|---|
| Btn | 7 | btn | active{idle, settling} | BUTTON з EXTI, SETTLE (4 мс) | FR-08, NFR-02 | 112 | 6 |
| Imu | 6 | imu + м'ютекс шини | active{serving, fault} | TICK (одноразова, 5 мс за номіналом), RETRY 100 мс, BUS_REQ | FR-02...06, FR-10, NFR-01 | 160 | 6 |
| Console | 4 | cmd, log, dump + м'ютекс UART | active{idle, dumping} | LINE з ISR USART2, LOG_TICK 100 мс, PRINT, DUMP_STEP (1 тік) | FR-09, FR-13, FR-14, NFR-03 | 224 | 16 |
| Traj | 3 | traj, hog | running | TRAJ_TICK 20 мс, CFG і HOG_TICK (сценарій інверсії) | FR-07, FR-11, FR-12 | 112 | 32 |
| Hk | 1 | hk | active{idle, waiting} | HK_TICK 100 мс (лише HOLD n), BUS_DONE | - | 80 | 8 |

Об'єднання задач ЛР4 (методичка, п. 3, «з обґрунтуванням»):

* **cmd, log і dump → Console.** Усі три друкують в UART, а у передавача UART має бути один власник
  (правило 5). Розділ між ними тепер - стани і кроки RTC: DUMP виводиться по рядку за крок з паузою в
  1 тік (часова подія DUMP_STEP), команди і [LOG] обробляються між рядками.
* **м'ютекс шини → Imu.** Шиною I2C користуються лише датчик (кожні 5 мс) і Hk (сценарій інверсії).
  Окремий AO Bus давав на кожен відлік два перемикання і дві динамічні події, ~1 мс накладних витрат, і
  при періоді 5 мс Imu встигав лише ~97 відліків/с (журнал, № 4). Власник шини - сам Imu, клієнт - Hk.
* **hog → Traj.** Навантаження середнього пріоритету потрібне лише в сценарії інверсії (HOG n); окремий
  AO не вмістився у flash (журнал, № 2).

## Події

| Сигнал | Тип | Від | До | Параметри |
|---|---|---|---|---|
| BUTTON | статична, з ISR | EXTI | Btn | - |
| SETTLE | часова | тік | Btn | - |
| TICK, RETRY | часові | тік | Imu | - |
| BUS_REQ | динамічна | Hk | Imu | client, t_req (такти), hold_us |
| BUS_DONE | динамічна | Imu | клієнт | wait_cyc, ok (1, 0, -1 у fault) |
| LINE | статична, з ISR | USART2 | Console | - (байти - у кільцевому буфері платформи) |
| START | статична | Console | Console | - (READY після старту планувальника) |
| LOG_TICK | часова | тік | Console | - |
| PRINT | динамічна | Btn, Traj | Console | app_event_t (кнопка, rec_full, play_done) |
| DUMP_STEP | часова (1 тік) | тік | Console | - |
| CFG | динамічна | Console | Traj, Hk | us (HOG n, HOLD n) |
| TRAJ_TICK, HOG_TICK, HK_TICK | часові | тік | Traj, Hk | - |

Один пул динамічних подій: 16 блоків по 24 Б (найбільша подія - BUS_REQ). Публікація-підписка не
потрібна: у кожної події один одержувач.

## Заміна механізмів ЛР4

| ЛР4 | ЛР5 | Де |
|---|---|---|
| задачі з нескінченним циклом | AO: обробники станів, цикл - у порті QP | `app_qp.c` |
| `vTaskDelayUntil` у imu | одноразова TICK на номінальний момент `nom += період` (як DelayUntil) | `imu_schedule` |
| `vTaskDelayUntil` у traj, `vTaskDelay` у hk, тайм-аут черги 100 мс у log | одноразові часові події, перезапуск у кожному кроці | TRAJ_TICK, HK_TICK, LOG_TICK |
| `vTaskDelay(4)` антидребезгу в btn | стан `settling` і SETTLE | `Btn_settling` |
| м'ютекс шини I2C | AO-власник Imu: BUS_REQ → BUS_DONE | `Imu_active` |
| м'ютекс UART TX | AO-власник Console; інші надсилають PRINT | `app_sched_event` |
| черга s_logq (btn, traj → log) | динамічна подія PRINT | `PrintEvt` |
| сповіщення з EXTI → btn | `QACTIVE_POST_X_FROM_ISR` статичної BUTTON | `bsp.c` |
| сповіщення з ISR UART → cmd | статична LINE з ISR (одна на кілька рядків) | `bsp.c` |
| сповіщення cmd → dump | перехід `Console_idle → Console_dumping` | `Console_active` |
| прапорець «DUMP триває» в cmd | стан `Console_dumping` | - |
| змінна стану відмови шини | стан `Imu_fault` і RETRY | `Imu_fault` |
| двійковий семафор (LOCK 1) | не потрібен: команда відповідає `ERR rtos-only` | - |

## AO-власники ресурсів

| Ресурс | Власник (пріор.) | Клієнти | Протокол | Збій |
|---|---|---|---|---|
| шина I2C і MPU-6050 | Imu (6) | Hk (1) | BUS_REQ(client, t_req, hold_us) → BUS_DONE(wait, ok); запит виконується між відліками, по одному | 3 помилки читання поспіль → `Imu_fault`: відлік без обміну (серво в нейтралі), BUS_REQ одразу отримує BUS_DONE(-1), RETRY кожні 100 мс |
| UART TX | Console (4) | Btn, Traj (PRINT), усі команди | PRINT з `Q_NEW_X` (запас 1 блок) і `QACTIVE_POST_X` (запас 3); при нестачі - лічильник `LOST print` | - |
| буфер траєкторії, серво | Traj і Imu | Console (REC, PLAY, STOP, DUMP) | дані продукту в `app.c`, спільні для трьох прошивок (див. винятки) | - |

Власник має вищий пріоритет за клієнта, тому інверсії пріоритетів немає: запит Hk виконується одразу,
як тільки Imu закінчить поточний крок. Очікування клієнта обмежене найдовшим кроком Imu (~2,7 мс; у
сценарії інверсії - 3,6 мс).

## Переривання і хуки

| Джерело | Що викликає | Запас |
|---|---|---|
| EXTI кнопки | `QACTIVE_POST_X_FROM_ISR(AO_Btn, BUTTON)` | 2 місця для SETTLE; при нестачі - лічильник `LOST isr` |
| ISR USART2, кінець рядка | `QACTIVE_POST_X_FROM_ISR(AO_Console, LINE)`, лише якщо попередня LINE вже взята | 2 місця для часових подій |
| хук тіку | `QTIMEEVT_TICK_FROM_ISR` | часові події без запасу (переповнення - `Q_onError qf_port 630`) |
| хук IDLE | перевірка задач AO, що застрягли (`wakefix`, `lostfix` у STATS) | - |

Задачні варіанти API QP з переривань не викликаються. Пріоритети NVIC такі самі, як у ЛР4: TIM14 = 0,
EXTI = 1, USART2 = 2, SysTick і PendSV = 3; ARMv6-M маскує всі переривання через PRIMASK.

## Пам'ять

Уся пам'ять статична: AO, їхні черги (`QEvtPtr[]`), стеки (`uint32_t[]`), пул подій, задача IDLE
(`vApplicationGetIdleTaskMemory`). `configSUPPORT_DYNAMIC_ALLOCATION 0`, heap FreeRTOS не підключено.
Пам'ять продукту (буфер траєкторії 2000 Б, кільцевий буфер UART) та сама, що в ЛР3-ЛР4.

## Перевірка принципів (методичка, п. 4.4)

```
grep -rnE 'xSemaphore|xQueue|vTaskDelay|TaskNotify|EventGroup|xTimer' firmware/App --include='*.c' \
    --exclude=bsp.c --exclude=main.c --exclude=app_rtos.c
grep -rn 'HAL_Delay' firmware/App
```

Обидві команди порожні. `app_rtos.c` - прошивка ЛР4 (`make VARIANT=freertos`) у тому самому дереві, у
збірку `qpc` не входить; без `--exclude=app_rtos.c` перша команда знаходить саме її рядки.

Винятки:

* **Вимірювальні лічильники** (`perf_stat_t`, `g_qp_isr_lost`, `s_print_lost` тощо) - дозволений виняток
  п. 4.1.
* **Стан продукту в `app.c`** (`s_hold`, `s_gain`, `s_period_ms`, `s_burn_us`, `s_log_on`, `s_traj`,
  `s_servo_us`, `s_sensor_ok`, `s_motion_pending`) - спільний для трьох прошивок: його читає Imu, а
  змінюють Btn (HOLD), Traj (АЦП, відтворення) і Console (команди). Кожну змінну пише один AO, усі вони
  розміром у слово (атомарний запис на Cortex-M0+); найбільша, буфер траєкторії, пишеться лише в REC і
  читається в DUMP. Перенести їх у події означало б змінити спільний код і вимірювання ЛР3-ЛР4, тому
  вони лишились, і в порівняльній таблиці пораховані чесно.
* **Обхід аномалії планувальника** (`Rtos/freertos_tasks_c_additions.h`): `rtos_ready_check` з ЛР4 і
  `rtos_wake_check` з хука IDLE - код ядра, не прикладний (журнал, № 9-12).

## Команди ЛР5

Командний інтерфейс ЛР3-ЛР4 не змінено. `TASKS`, `STACK`, `HEAP`, `HOLD n`, `HOG n`, `ALLOC n`, `OVF n`
працюють, як у ЛР4 (`ALLOC n` тепер забирає n блоків з пулу подій). Нова команда `QSTAT`: найбільша
заповненість черги кожного AO (trace-макрос `traceQUEUE_RECEIVE`), мінімальний запас пулу, втрати подій.
`CSW`, `QFLOOD`, `STARVE`, `LOCK` відповідають `ERR rtos-only`: перемикання, черги і семафори FreeRTOS
у прикладному коді ЛР5 відсутні.

## Діаграми

Джерела Mermaid і PNG - `docs/statecharts/`: `btn`, `imu`, `console`, `traj`, `hk` (машини станів),
`interaction` (взаємодія), `s3_sequence` (фрагмент S3). Імена станів (`Imu_serving`) і сигналів (`TICK`)
ті самі, що в коді.
