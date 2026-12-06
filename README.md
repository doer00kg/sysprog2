# sysprog2

Лабораторні з системного програмування. STM32C031C6 (NUCLEO-C031C6), симуляція у Wokwi.

Проєкт: Motion-Mirror. MPU-6050 міряє нахил, мікроконтролер рахує кут і повертає серво. Потенціометр задає підсилення, кнопка вмикає HOLD.

## Збірка

Потрібен Docker Desktop.

```
powershell -ExecutionPolicy Bypass -File scripts/dev.ps1 image
powershell -ExecutionPolicy Bypass -File scripts/dev.ps1 all
```

`image` робить образ (один раз), `all` перевіряє залежності, ганяє тести й збирає прошивку. На Linux те саме через `make image` і `make all`.

## Запуск

Після збірки: VS Code, розширення Wokwi, F1, Wokwi: Start Simulator. У терміналі буде `[SELFTEST]` і далі `[LOG]` раз на секунду.

Команди в Serial Monitor (ЛР3): `HELP`, `STATS`, `RESET`, `DUMP`, `REC`/`PLAY`/`STOP`, `PING`, `MEM`, `FAULT n`, `PERIOD n`, `LOG n`.

## Вимірювання (ЛР3)

Сценарії проганяються автоматично через Wokwi CLI (потрібен токен з wokwi.com/dashboard/ci):

```
$env:WOKWI_CLI_TOKEN="wok_..."
powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1
```

Логи - `docs/metrics/logs/`, таблиці - `docs/metrics/results.md`, звіт - `docs/lab3-report.md`,
реєстр обмежень - `docs/limitations.md`, базова лінія для ЛР4 - `docs/baseline-lab4.md`.

## ЛР5: QP/C

Три моделі виконання збираються з одного дерева: `make VARIANT=superloop` (ЛР3), `make VARIANT=freertos`
(ЛР4) і `make VARIANT=qpc` - активні об'єкти QP/C 8.1.6 поверх тієї самої FreeRTOS. Сценарії для
варіанта:

```
powershell -ExecutionPolicy Bypass -File scripts/dev.ps1 build VARIANT=qpc
powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant qpc
```

Логи - `docs/metrics/lab5/qpc/`, схема AO - `docs/qp-design.md`, діаграми - `docs/statecharts/`,
порівняння трьох підходів - `docs/comparison.md`, журнал проблем - `docs/problems-lab5.md`.
Нова команда `QSTAT` - заповненість черг AO і пулу подій.

## Ліцензії

QP/C (`firmware/Middlewares/qpc/`) поширюється за подвійною ліцензією: GPLv3 або комерційною ліцензією
Quantum Leaps. Ця навчальна робота використовує QP/C на умовах GPLv3 (`firmware/Middlewares/qpc/LICENSE.txt`);
продукт із закритим кодом потребував би комерційної ліцензії. FreeRTOS-Kernel - MIT.

## Папки

- `firmware/`: Core, Drivers, Platform, Devices, App
- `tests/`: тести на хості
- `scripts/`: допоміжні скрипти
- `tools/`: сценарії Wokwi CLI, запуск і аналіз логів/VCD (ЛР3-ЛР5)
- `docs/`: PRD, pinout, architecture, звіт
- `diagram.json`: схема Wokwi

Основа проєкту (HAL, startup, linker) з шаблону wokwi/stm32-hello-wokwi та ST HAL для STM32C0.