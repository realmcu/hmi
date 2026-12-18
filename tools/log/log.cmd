@echo off
rem Capture and decode the RTL8762D log with DebugAnalyzer.
rem
rem   tools\log\log.cmd
rem   set PORT=COM10 & set BAUD=115200 & set DURATION=15 & tools\log\log.cmd
rem   set NORESET=1 & tools\log\log.cmd
setlocal EnableExtensions

set "ROOT=%~dp0..\.."
if "%PORT%"=="" set "PORT=COM10"
if "%BAUD%"=="" set "BAUD=115200"
if "%DURATION%"=="" set "DURATION=10"
if "%NORESET%"=="" set "NORESET=0"
if "%TRACE%"=="" set "TRACE=%ROOT%\build\bin\wristband.trace"

if not exist "%TRACE%" (
    echo [log] wristband trace not found: %TRACE%
    echo [log] run tools\build.cmd first
    exit /b 1
)

set "AN="
if not "%ANALYZER%"=="" set "AN=%ANALYZER%"
if not defined AN if exist "%ROOT%\tools\log\log-tool\DebugAnalyzer.exe" set "AN=%ROOT%\tools\log\log-tool\DebugAnalyzer.exe"
if not defined AN if exist "%USERPROFILE%\.wristband-log\tool\DebugAnalyzer.exe" set "AN=%USERPROFILE%\.wristband-log\tool\DebugAnalyzer.exe"
if not defined AN (
    echo [log] DebugAnalyzer.exe not found; set ANALYZER
    exit /b 1
)

set "JL="
if not "%JLINK_EXE%"=="" set "JL=%JLINK_EXE%"
if not defined JL if exist "%USERPROFILE%\SEGGER\JLink\JLink.exe" set "JL=%USERPROFILE%\SEGGER\JLink\JLink.exe"
if not defined JL if exist "%ProgramFiles(x86)%\SEGGER\JLink\JLink.exe" set "JL=%ProgramFiles(x86)%\SEGGER\JLink\JLink.exe"
if not defined JL if exist "%ProgramFiles%\SEGGER\JLink\JLink.exe" set "JL=%ProgramFiles%\SEGGER\JLink\JLink.exe"

if "%OUTDIR%"=="" set "OUTDIR=%USERPROFILE%\.wristband-log\run"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"

start "" "%AN%" -j0 -fs -sp %PORT% -br %BAUD% -aa "%TRACE%" -fp "%OUTDIR%" -sl true
echo [log] analyzer = %AN%
echo [log] port %PORT% @ %BAUD%, output %OUTDIR%

ping -n 3 127.0.0.1 >nul

if "%NORESET%"=="0" goto :reset
goto :capture

:reset
if not defined JL (
    echo [log] JLink.exe not found, capturing without reset
    goto :capture
)
set "JLSCRIPT=%TEMP%\wristband_reset.jlink"
> "%JLSCRIPT%" echo si SWD
>>"%JLSCRIPT%" echo speed 4000
>>"%JLSCRIPT%" echo device RTL8762D
>>"%JLSCRIPT%" echo connect
>>"%JLSCRIPT%" echo r
>>"%JLSCRIPT%" echo g
>>"%JLSCRIPT%" echo exit
"%JL%" -nogui -CommanderScript "%JLSCRIPT%" < nul > "%TEMP%\wristband_reset.out" 2>&1
if errorlevel 1 (
    echo [log] board reset failed, see %TEMP%\wristband_reset.out
) else (
    echo [log] board reset
)

:capture
ping -n %DURATION% 127.0.0.1 >nul
taskkill /IM DebugAnalyzer.exe /F >nul 2>&1
ping -n 3 127.0.0.1 >nul

set "LOG="
for /f "delims=" %%f in ('dir /b /o-d "%OUTDIR%\*.log" 2^>nul') do if not defined LOG set "LOG=%OUTDIR%\%%f"
if not defined LOG (
    echo [log] no decoded log written to %OUTDIR%
    exit /b 1
)

echo [log] file = %LOG%
findstr /i /c:"wristband" /c:"In SoC Mode" /c:"Upperstack" /c:"[BOOT]" /c:"[DFU]" /c:"[OS]" /c:"[app]" /c:"[ble_adv]" /c:"Error" "%LOG%"
if errorlevel 1 type "%LOG%"
exit /b 0
