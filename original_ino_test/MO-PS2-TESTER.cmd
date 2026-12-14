@echo off
setlocal
set "APPDIR=%~dp0"
powershell.exe -NoProfile -Command "try { (Invoke-WebRequest -UseBasicParsing -Uri 'http://127.0.0.1:8765/api/status' -TimeoutSec 2) | Out-Null; exit 0 } catch { exit 1 }" >nul 2>&1
if errorlevel 1 (
  start "TLA PS2 Monitor" /min "C:\Espressif\tools\python\v6.1-dev\venv\Scripts\python.exe" "%APPDIR%ps2_button_monitor.py"
  timeout /t 3 /nobreak >nul
)
start "" "http://127.0.0.1:8765"
endlocal
