#!/bin/sh
# Звіт про пам'ять прошивки (ЛР3, п. 5.4). Запуск у Docker-образі після збірки:
#   sh tools/mem_report.sh [варіант]       (варіант: freertos або superloop, ЛР4)
# Результат: docs/metrics/lab4/memory_<варіант>.md
set -e
V=${1:-freertos}
B=firmware/build/$V
OUT=docs/metrics/lab4/memory_$V.md
mkdir -p docs/metrics/lab4
{
  echo "# Пам'ять прошивки, варіант $V (збірка $(cat $B/version.c 2>/dev/null | sed 's/.*= "\(.*\)";/\1/'))"
  echo
  echo "STM32C031C6: flash 32 КБ, RAM 12 КБ. Згенеровано tools/mem_report.sh."
  echo
  echo "## Заповнення регіонів (--print-memory-usage)"
  echo '```'
  grep -A3 "Memory region" $B/link.txt 2>/dev/null || echo "(див. вивід make build: рядки FLASH / RAM)"
  echo '```'
  echo
  echo "## Секції (arm-none-eabi-size)"
  echo '```'
  arm-none-eabi-size $B/firmware.elf
  echo
  arm-none-eabi-size -A $B/firmware.elf | grep -E "^\.(isr_vector|text|rodata|data|bss|_user_heap_stack)|^section"
  echo '```'
  echo
  echo "text + data лежать у flash; data + bss - у RAM. Стек і heap size показує лише як резерв (_user_heap_stack)."
  echo
  echo "## Модулі (верхня оцінка до --gc-sections)"
  echo '```'
  arm-none-eabi-size $B/*.o | sort -n -k4 | tail -15
  echo '```'
  echo
  echo "## Найбільші символи (flash і RAM)"
  echo '```'
  arm-none-eabi-nm --size-sort -S --radix=d $B/firmware.elf | tail -20
  echo '```'
  echo
  echo "## Змінні в RAM (b/B = .bss, d/D = .data)"
  echo '```'
  arm-none-eabi-nm --size-sort -S --radix=d $B/firmware.elf | grep -E ' [bBdD] ' | tail -12
  echo '```'
  echo
  echo "## Статична оцінка стека (-fstack-usage), найбільші кадри"
  echo '```'
  cat $B/*.su | sort -t"$(printf '\t')" -k2 -n | tail -15
  echo '```'
  echo
  echo "## Чи підтягнуто stdio / malloc"
  echo '```'
  for s in printf vfprintf _vfprintf_r malloc _malloc_r free _sbrk; do
    if arm-none-eabi-nm $B/firmware.elf | grep -qE " [Tt] $s$"; then echo "$s: є"; else echo "$s: немає"; fi
  done
  echo '```'
} > $OUT
echo "Записано $OUT"
