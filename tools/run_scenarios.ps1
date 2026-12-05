# LR3/LR4/LR5: build one firmware variant and run Wokwi CLI scenarios on it (form B).
# Run from the project root:
#   $env:WOKWI_CLI_TOKEN = "wok_..."        # never store the token in the repository
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant superloop
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant freertos
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant freertos -Make "TICK_HZ=100" S3_worst
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant freertos T_long
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 -Variant qpc   (LR5: docs/metrics/lab5/)
#
# Steps: build firmware in Docker (make VARIANT=... plus -Make options), run every scenario with
# wokwi-cli, write UART output to docs/metrics/lab4/<variant><options>/<name>.log, then parse
# the logs with tools/analyze_logs.py into results.md in the same folder.
# The file is ASCII only on purpose: Windows PowerShell 5.1 reads BOM-less UTF-8 as ANSI.
# PositionalBinding off: a bare scenario name must go to $Names, not to -Make.
[CmdletBinding(PositionalBinding = $false)]
param(
    [string]$Variant = "freertos",
    [string]$Make = "",
    [switch]$NoBuild,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Names
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not $env:WOKWI_CLI_TOKEN) {
    Write-Host 'WOKWI_CLI_TOKEN is not set. Run: $env:WOKWI_CLI_TOKEN = "wok_..."' -ForegroundColor Red
    exit 1
}
if (-not (Get-Command wokwi-cli -ErrorAction SilentlyContinue)) {
    Write-Host "wokwi-cli not found. Install: iwr https://wokwi.com/ci/install.ps1 -useb | iex" -ForegroundColor Red
    exit 1
}

# Folder name: variant + options, e.g. freertos_TICK_HZ=100 -> freertos_tick100
$tag = $Variant
if ($Make) { $tag += "_" + (($Make -replace "TICK_HZ=", "tick" -replace "RTOS_HEAP=", "heap" -replace "STACK_CHECK=0", "nostackcheck" -replace "\s+", "_").ToLower()) }
$lab = if ($Variant -eq "qpc") { "lab5" } else { "lab4" }
$logDir = "docs/metrics/$lab/$tag"

if (-not $NoBuild) {
    Write-Host "== Build: make VARIANT=$Variant $Make" -ForegroundColor Cyan
    & docker run --rm -v "${root}:/workspace" -w /workspace stm32-build sh -c "make -C firmware all VARIANT=$Variant $Make"
    if ($LASTEXITCODE -ne 0) { Write-Host "Build FAILED" -ForegroundColor Red; exit 1 }
}
if (-not (Test-Path "firmware/build/firmware.elf")) {
    Write-Host "No firmware/build/firmware.elf" -ForegroundColor Red
    exit 1
}

$manifest = Get-Content "tools/scenarios/manifest.json" -Raw | ConvertFrom-Json
if (-not $Names -or $Names.Count -eq 0) {
    $Names = @("S1_idle", "S2_nominal", "S3_worst", "L_longop", "E_events", "U_flood", "F_fault", "B_break", "V_capture")
    if ($Variant -eq "freertos" -and -not $Make) {
        $Names += @("O_inversion", "O_starve", "O_qflood", "O_csw", "O_alloc", "O_ovf")
    }
    if ($Variant -eq "qpc" -and -not $Make) {
        $Names += @("O_inversion", "O_pool", "O_ovf")
    }
}

New-Item -ItemType Directory -Force -Path $logDir | Out-Null
Copy-Item "firmware/build/variant.txt" "$logDir/variant.txt" -ErrorAction SilentlyContinue

foreach ($n in $Names) {
    $m = $manifest.$n
    if (-not $m) { Write-Host "Unknown scenario: $n" -ForegroundColor Red; continue }
    $log = "$logDir/$n.log"
    $cliArgs = @(".", "--scenario", "tools/scenarios/$n.yaml", "--serial-log-file", $log,
                 "--timeout", [string]$m.timeout_ms)
    if ($n -eq "V_capture") { $cliArgs += @("--vcd-file", "$logDir/V_capture.vcd") }
    Write-Host ("== {0} [{1}] (~{2:N0} s of simulation)" -f $n, $tag, ($m.est_ms / 1000)) -ForegroundColor Cyan
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $ErrorActionPreference = "Continue"
    for ($try = 1; $try -le 3; $try++) {
        & wokwi-cli @cliArgs *> "$logDir/$n.cli.txt"
        $code = $LASTEXITCODE
        # Wokwi server sometimes answers 503: the log stays empty. Retry after a pause.
        $logSize = if (Test-Path $log) { (Get-Item $log).Length } else { 0 }
        if ($code -eq 0 -or $logSize -gt 0) { break }
        Write-Host "   server/connection error, retry $try of 3 in 20 s" -ForegroundColor Yellow
        Start-Sleep -Seconds 20
    }
    $ErrorActionPreference = "Stop"
    $sw.Stop()
    $status = if ($code -eq 0) { "OK" } else { "exit code $code" }
    Write-Host ("   {0}, {1:N0} s real time, log: {2}" -f $status, $sw.Elapsed.TotalSeconds, $log)
    if ($code -ne 0) { Get-Content "$logDir/$n.cli.txt" -Tail 8 | Write-Host }
}

Write-Host "== Log analysis" -ForegroundColor Cyan
& docker run --rm -v "${root}:/workspace" -w /workspace stm32-build python3 tools/analyze_logs.py $logDir "$logDir/results.md"
if (Test-Path "$logDir/V_capture.vcd") {
    & docker run --rm -v "${root}:/workspace" -w /workspace stm32-build python3 tools/analyze_vcd.py "$logDir/V_capture.vcd" "$logDir/V_capture.log"
}
Write-Host "Done: $logDir/results.md" -ForegroundColor Green
