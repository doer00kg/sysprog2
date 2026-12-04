# LR3: run Wokwi CLI scenarios (form B). Run from the project root:
#   $env:WOKWI_CLI_TOKEN = "wok_..."        # never store the token in the repository
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1            # all except T_long
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 S1_idle S3_worst
#   powershell -ExecutionPolicy Bypass -File tools/run_scenarios.ps1 T_long     # 1 hour of simulation
#
# For every scenario: wokwi-cli with tools/scenarios/<name>.yaml, UART output goes to
# docs/metrics/logs/<name>.log (V_capture also writes a VCD to docs/captures/), then the logs
# are parsed by tools/analyze_logs.py inside the project Docker image.
# The file is ASCII only on purpose: Windows PowerShell 5.1 reads BOM-less UTF-8 as ANSI.
param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Names)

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
if (-not (Test-Path "firmware/build/firmware.elf")) {
    Write-Host "No firmware. Build first: powershell -ExecutionPolicy Bypass -File scripts/dev.ps1 all" -ForegroundColor Red
    exit 1
}

$manifest = Get-Content "tools/scenarios/manifest.json" -Raw | ConvertFrom-Json
if (-not $Names -or $Names.Count -eq 0) {
    $Names = @("S1_idle", "S2_nominal", "S3_worst", "L_longop", "E_events", "U_flood", "F_fault", "B_break", "V_capture")
}

New-Item -ItemType Directory -Force -Path "docs/metrics/logs" | Out-Null
New-Item -ItemType Directory -Force -Path "docs/captures" | Out-Null

foreach ($n in $Names) {
    $m = $manifest.$n
    if (-not $m) { Write-Host "Unknown scenario: $n" -ForegroundColor Red; continue }
    $log = "docs/metrics/logs/$n.log"
    $cliArgs = @(".", "--scenario", "tools/scenarios/$n.yaml", "--serial-log-file", $log,
                 "--timeout", [string]$m.timeout_ms)
    if ($n -eq "V_capture") { $cliArgs += @("--vcd-file", "docs/captures/V_capture.vcd") }
    Write-Host ("== {0} (~{1:N0} s of simulation)" -f $n, ($m.est_ms / 1000)) -ForegroundColor Cyan
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $ErrorActionPreference = "Continue"
    for ($try = 1; $try -le 3; $try++) {
        & wokwi-cli @cliArgs *> "docs/metrics/logs/$n.cli.txt"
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
    if ($code -ne 0) { Get-Content "docs/metrics/logs/$n.cli.txt" -Tail 8 | Write-Host }
}

Write-Host "== Log analysis" -ForegroundColor Cyan
& docker run --rm -v "${root}:/workspace" -w /workspace stm32-build python3 tools/analyze_logs.py
if (Test-Path "docs/captures/V_capture.vcd") {
    & docker run --rm -v "${root}:/workspace" -w /workspace stm32-build python3 tools/analyze_vcd.py docs/captures/V_capture.vcd docs/metrics/logs/V_capture.log
}
Write-Host "Done: docs/metrics/results.md" -ForegroundColor Green
