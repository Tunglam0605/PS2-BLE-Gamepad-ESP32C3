param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^COM[0-9]+$')]
    [string]$Port
)
$ErrorActionPreference = 'Stop'
$python = 'C:\Espressif\tools\python\v6.1-dev\venv\Scripts\python.exe'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$files = @('bootloader.bin', 'partition-table.bin', 'tla_ps2_ble_gamepad.bin')
foreach ($file in $files) {
    if (-not (Test-Path (Join-Path $dir $file))) { throw "Missing firmware file: $file" }
}
Write-Host "ESP32-C3 target: $Port" -ForegroundColor Yellow
Write-Host "This operation replaces the existing firmware on the selected ESP32-C3."
$confirm = Read-Host "Type FLASH $Port to authorize programming"
if ($confirm -ne "FLASH $Port") { throw "Flash cancelled" }
& $python -m esptool --chip esp32c3 --port $Port --baud 460800 write-flash 0x0 (Join-Path $dir 'bootloader.bin') 0x8000 (Join-Path $dir 'partition-table.bin') 0x10000 (Join-Path $dir 'tla_ps2_ble_gamepad.bin')
if ($LASTEXITCODE -ne 0) { throw "esptool flash failed ($LASTEXITCODE)" }
Write-Host "Firmware written successfully. Pair 'TLA PS2 Gamepad' in Android Bluetooth settings."
