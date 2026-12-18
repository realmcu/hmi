@echo off
rem UART download + LOG loop on this Windows host (mpcli + wb_loop.py).
rem
rem   tools\mpcli\flash_local.cmd
rem   tools\mpcli\flash_local.cmd log
rem   tools\mpcli\flash_local.cmd probe
rem   tools\mpcli\flash_local.cmd C:\path\wristband_MP.bin 0x0082C000
rem
rem Environment overrides: COM8/COM9 ports, STRAP (rts/dtr/break/tx0/none),
rem RESET_LINE (tx/rts), BAUD, DURATION, RESET_HOLD, ISP_DELAY.
setlocal EnableExtensions

set "ROOT=%~dp0..\.."
set "PY=python"
if not "%PYTHON%"=="" set "PY=%PYTHON%"
if "%DURATION%"=="" set "DURATION=10"
if "%STRAP%"=="" set "STRAP=rts"
if "%RESET_LINE%"=="" set "RESET_LINE=tx"
if "%RESET_HOLD%"=="" set "RESET_HOLD=0.1"
if "%ISP_DELAY%"=="" set "ISP_DELAY=0.5"
if "%TRACE%"=="" set "TRACE=%ROOT%\build\bin\wristband.trace"

if not exist "%~dp0wb_loop.py" (
    echo [wb] wb_loop.py not found next to this script
    exit /b 1
)
if not exist "%TRACE%" (
    echo [wb] wristband trace not found: %TRACE%
    echo [wb] run tools\build.cmd first
    exit /b 1
)

if /i "%~1"=="log" goto :do_log
if /i "%~1"=="probe" goto :do_probe

set "FW=%~1"
if "%FW%"=="" set "FW=%ROOT%\build\bin\wristband_MP.bin"
set "ADDR=%~2"
if "%ADDR%"=="" set "ADDR=0x0082C000"
if not exist "%FW%" (
    echo [wb] image not found: %FW%
    echo [wb] run tools\build.cmd first
    exit /b 1
)
"%PY%" "%~dp0wb_loop.py" flash --trace "%TRACE%" --duration %DURATION% --image "%FW%" --address %ADDR% --strap %STRAP% --reset-line %RESET_LINE% --reset-hold %RESET_HOLD% --isp-delay %ISP_DELAY%
exit /b %ERRORLEVEL%

:do_log
"%PY%" "%~dp0wb_loop.py" log --trace "%TRACE%" --duration %DURATION% --strap %STRAP% --reset-line %RESET_LINE% --reset-hold %RESET_HOLD% --isp-delay %ISP_DELAY%
exit /b %ERRORLEVEL%

:do_probe
"%PY%" "%~dp0wb_loop.py" probe --trace "%TRACE%" --duration %DURATION% --strap %STRAP% --reset-line %RESET_LINE% --reset-hold %RESET_HOLD% --isp-delay %ISP_DELAY%
exit /b %ERRORLEVEL%
