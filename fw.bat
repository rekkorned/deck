@echo off
rem Builds the firmware and copies it into the app, so the app offers it as an update.
setlocal enabledelayedexpansion
cd /d "%~dp0"
set PIO=%USERPROFILE%\.platformio\penv\Scripts\pio.exe
pushd firmware
"%PIO%" run || (popd & exit /b 1)
popd
set FWDIR=app\src-tauri\resources\firmware
if not exist "%FWDIR%" mkdir "%FWDIR%"
copy /y firmware\.pio\build\deck\deck-full.bin "%FWDIR%\deck-full.bin" >nul
copy /y firmware\.pio\build\deck\firmware.bin "%FWDIR%\deck-app.bin" >nul
for /f "tokens=3" %%v in ('findstr /c:"define FW_VERSION" firmware\src\state.h') do set FWV=%%~v
>"%FWDIR%\version.txt" echo !FWV!
echo Firmware !FWV! ready.
