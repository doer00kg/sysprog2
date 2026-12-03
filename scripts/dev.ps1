# Команди розробки для Windows (там немає make). Запуск з кореня проєкту:
#   powershell -ExecutionPolicy Bypass -File scripts/dev.ps1 build
# Завдання: image | patch | build | test | coverage | check | mem | scenarios | all
param([Parameter(Position = 0)][string]$Task = "build",
      [Parameter(ValueFromRemainingArguments = $true)][string[]]$MakeArgs)

$root = Split-Path -Parent $PSScriptRoot
$img = "stm32-build"

function Run-In-Docker([string]$cmd) {
    & docker run --rm -v "${root}:/workspace" -w /workspace $img sh -c $cmd
    if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: $cmd" -ForegroundColor Red; exit 1 }
}

switch ($Task) {
    "image"    { & docker build -t $img "$root/docker"; if ($LASTEXITCODE -ne 0) { exit 1 } }
    "patch"    { Run-In-Docker "python3 scripts/patch_main.py" }
    "build"    { Run-In-Docker ("make -C firmware all " + ($MakeArgs -join " ")) }
    "test"     { Run-In-Docker "make -C tests test" }
    "coverage" { Run-In-Docker "make -C tests coverage" }
    "check"    { Run-In-Docker "python3 scripts/check_deps.py" }
    "mem"      { Run-In-Docker "sh tools/mem_report.sh" }
    "scenarios"{ Run-In-Docker "python3 tools/gen_scenarios.py" }
    "all"      { Run-In-Docker "python3 scripts/check_deps.py && make -C tests test && make -C firmware all VARIANT=superloop && sh tools/mem_report.sh superloop && make -C firmware all VARIANT=freertos && sh tools/mem_report.sh freertos" }
    default    { Write-Host "Невідоме завдання: $Task (image|patch|build|test|coverage|check|mem|scenarios|all)"; exit 1 }
}
