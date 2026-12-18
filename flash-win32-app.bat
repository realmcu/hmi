@echo off
setlocal EnableExtensions EnableDelayedExpansion

rem Flash the RTL87X3G application from native Windows cmd.exe.
rem Usage: flash-win32-app.bat <firmware.bin> [COM13]
rem        flash-win32-app.bat COM13   (with FW=<firmware.bin> set)
rem Firmware may be a relative path (from the current directory) or an absolute path.
rem Optional environment variables: BAUD, FW, ADDR, MPCLI_EXE, DRY, NOPAUSE.

if not defined MPCLI_EXE set "MPCLI_EXE=%~dp0tool\mpcli\mpcli.exe"

rem Positional arguments: COMx is the serial port, anything else is the firmware
rem path; both orders are accepted. A positional firmware path wins over FW=.
set "ARG1=%~1"
if /I "!ARG1:~0,3!"=="COM" (
  set "PORT=%~1"
  if not "%~2"=="" (
    for %%I in ("%~2") do set "FW=%%~fI"
  )
) else (
  if not "%~1"=="" (
    for %%I in ("%~1") do set "FW=%%~fI"
  )
  if not "%~2"=="" set "PORT=%~2"
)

if not defined FW (
  echo [flash] Missing firmware path. Usage: scripts\flash-win32-app.bat firmware.bin [COMx] 1>&2
  echo [flash] You can also set FW=... 1>&2
  goto :fail
)

if not defined ADDR set "ADDR=0x7009E000"
if not defined BAUD set "BAUD=2000000"

if not defined PORT (
  echo [flash] Missing COM port. Usage: scripts\flash-win32-app.bat firmware.bin [COMx] 1>&2
  goto :fail
)
if not exist "%MPCLI_EXE%" (
  echo [flash] mpcli.exe not found: %MPCLI_EXE% 1>&2
  goto :fail
)
if not exist "%FW%" (
  echo [flash] Firmware not found: %FW% 1>&2
  goto :fail
)

echo [flash] exe  = %MPCLI_EXE%
echo [flash] port = %PORT%   addr = %ADDR%   baud = %BAUD%
echo [flash] fw   = %FW%

pushd "%~dp0tool\mpcli" >nul || goto :fail

if /I "%DRY%"=="1" (
  echo [flash][dry-run] "%MPCLI_EXE%" -c %PORT% -T RTL87X3G -M 5 -p -A %ADDR% -F "%FW%" -b %BAUD% -r -u -d
  set "RC=0"
) else (
  "%MPCLI_EXE%" -c %PORT% -T RTL87X3G -M 5 -p -A %ADDR% -F "%FW%" -b %BAUD% -r -u -d
  set "RC=!ERRORLEVEL!"
)

popd >nul
goto :done

:fail
set "RC=1"

:done
if /I not "%NOPAUSE%"=="1" (
  echo.
  pause
)
endlocal & exit /b %RC%
