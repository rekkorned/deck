@echo off
setlocal enabledelayedexpansion
chcp 65001 >nul
cd /d "%~dp0"
set LOG=%~dp0build.log
echo Deck build > "%LOG%"
taskkill /im deck.exe /f >nul 2>&1

set PIO=%USERPROFILE%\.platformio\penv\Scripts\pio.exe
if not exist "%PIO%" (
  echo [x] PlatformIO sa nenaslo v %PIO%
  echo PlatformIO missing >> "%LOG%"
  goto :fail
)

echo [1/3] Firmver pre dosku...
pushd firmware
"%PIO%" run >> "%LOG%" 2>&1
if errorlevel 1 ( popd & goto :fail )
popd

set FWDIR=app\src-tauri\resources\firmware
if not exist "%FWDIR%" mkdir "%FWDIR%"
copy /y firmware\.pio\build\deck\deck-full.bin "%FWDIR%\deck-full.bin" >nul || goto :fail
copy /y firmware\.pio\build\deck\firmware.bin "%FWDIR%\deck-app.bin" >nul || goto :fail
for /f "tokens=3" %%v in ('findstr /c:"define FW_VERSION" firmware\src\state.h') do set FWV=%%~v
>"%FWDIR%\version.txt" echo !FWV!
echo       firmver !FWV! hotovy

echo [2/3] Instalujem zavislosti appky...
pushd app
if not exist node_modules (
  call npm install >> "%LOG%" 2>&1
  if errorlevel 1 ( popd & goto :fail )
)

if /i "%1"=="dev" (
  echo [3/3] Spustam Deck v rezime vyvoja...
  call npm run tauri dev
  popd
  goto :eof
)

echo [3/3] Buildujem Deck.exe ^(prvy build trva aj 5-10 minut^)...
call npm run tauri build >> "%LOG%" 2>&1
if errorlevel 1 ( popd & goto :fail )
popd

echo.
echo Hotovo! Installer: app\src-tauri\target\release\bundle\nsis
echo BUILD OK >> "%LOG%"
explorer "app\src-tauri\target\release\bundle\nsis"
goto :eof

:fail
echo.
echo [x] Build zlyhal. Detaily su v build.log
echo BUILD FAILED >> "%LOG%"
pause
exit /b 1
