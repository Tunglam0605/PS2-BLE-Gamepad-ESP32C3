# Local build workaround for this workstation's ESP-IDF 6.1-dev installation.
# Intended to be run in PowerShell. Does not flash hardware.
$ErrorActionPreference = "Stop"
$env:PROCESSOR_ARCHITECTURE = "AMD64"
$env:PYTHONUTF8 = "1"
$env:IDF_SKIP_LOCALE_CHECK = "1"
$env:IDF_PATH = "C:\Espressif\v6.1-dev\esp-idf"
$env:IDF_TOOLS_PATH = "C:\Espressif\tools"
$env:IDF_PYTHON_ENV_PATH = "C:\Espressif\tools\python\v6.1-dev\venv"
$env:ESP_IDF_VERSION = "6.1"
$env:PATH = ("C:\Espressif\tools\python\v6.1-dev\venv\Scripts;" +
  "C:\Espressif\tools\cmake\4.0.3\bin;" +
  "C:\Espressif\tools\ninja\1.12.1;" +
  "C:\Espressif\tools\riscv32-esp-elf\esp-15.2.0_20250929\riscv32-esp-elf\bin;" + $env:PATH)
$project = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $project "build.log"
& "C:\Espressif\tools\ninja\1.12.1\ninja.exe" -C (Join-Path $project "build") -j 4 *>&1 |
  Out-File -LiteralPath $log -Encoding utf8
$code = $LASTEXITCODE
Write-Output "Build finished with exit=$code, log=$log"
exit $code
