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

## Папки

- `firmware/`: Core, Drivers, Platform, Devices, App
- `tests/`: тести на хості
- `scripts/`: допоміжні скрипти
- `tools/`: сценарії Wokwi CLI, запуск і аналіз логів/VCD (ЛР3)
- `docs/`: PRD, pinout, architecture, звіт
- `diagram.json`: схема Wokwi

Основа проєкту (HAL, startup, linker) з шаблону wokwi/stm32-hello-wokwi та ST HAL для STM32C0.