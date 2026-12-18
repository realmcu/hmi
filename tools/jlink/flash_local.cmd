@echo off
rem Flash build\bin\wristband.bin through J-Link (SWD + RTL876x_SPI_FLASH.FLM).
rem
rem   tools\jlink\flash_local.cmd
rem   tools\jlink\flash_local.cmd C:\path\wristband.bin 0x0082C000
rem   set FW=... & set ADDR=... & tools\jlink\flash_local.cmd
setlocal EnableExtensions

set "ROOT=%~dp0..\.."
if "%FW%"=="" set "FW=%~1"
if "%FW%"=="" set "FW=%ROOT%\build\bin\wristband.bin"
if "%ADDR%"=="" set "ADDR=%~2"
if "%ADDR%"=="" set "ADDR=0x0082C000"
if "%NORESET%"=="" set "NORESET=0"

if not exist "%FW%" (
    echo [flash] firmware not found: %FW%
    echo [flash] run tools\build.cmd first
    exit /b 1
)

set "JL="
if not "%JLINK_EXE%"=="" set "JL=%JLINK_EXE%"
if "%JL%"=="" if exist "%USERPROFILE%\SEGGER\JLink\JLink.exe" set "JL=%USERPROFILE%\SEGGER\JLink\JLink.exe"
if "%JL%"=="" if exist "%ProgramFiles(x86)%\SEGGER\JLink\JLink.exe" set "JL=%ProgramFiles(x86)%\SEGGER\JLink\JLink.exe"
if "%JL%"=="" if exist "%ProgramFiles%\SEGGER\JLink\JLink.exe" set "JL=%ProgramFiles%\SEGGER\JLink\JLink.exe"
if "%JL%"=="" (
    echo [flash] JLink.exe not found; set JLINK_EXE
    exit /b 1
)

copy /y "%FW%" "%TEMP%\wristband_app.bin" >nul

set "JLSCRIPT=%TEMP%\wristband_flash.jlink"
> "%JLSCRIPT%" echo si SWD
>>"%JLSCRIPT%" echo speed 4000
>>"%JLSCRIPT%" echo device RTL8762D
>>"%JLSCRIPT%" echo connect
>>"%JLSCRIPT%" echo loadbin %TEMP%\wristband_app.bin,%ADDR%
>>"%JLSCRIPT%" echo verifybin %TEMP%\wristband_app.bin,%ADDR%
if "%NORESET%"=="0" (
    >>"%JLSCRIPT%" echo r
    >>"%JLSCRIPT%" echo g
)
>>"%JLSCRIPT%" echo exit

echo [flash] jlink = %JL%
echo [flash] bin   = %FW%
echo [flash] addr  = %ADDR%

"%JL%" -nogui -CommanderScript "%JLSCRIPT%" < nul > "%TEMP%\wristband_flash.out" 2>&1
set "RC=%ERRORLEVEL%"

findstr /i /c:"Device" /c:"Erasing flash" /c:"Programming flash" /c:"Flash download" /c:"Verify successful" /c:"O.K." /c:"error" "%TEMP%\wristband_flash.out"

if not "%RC%"=="0" (
    echo [flash] J-Link exited with %RC%
    echo [flash] full output: %TEMP%\wristband_flash.out
    exit /b %RC%
)
findstr /c:"Verify successful" "%TEMP%\wristband_flash.out" >nul
if errorlevel 1 (
    echo [flash] verification did not report success
    exit /b 1
)
echo [flash] done
exit /b 0
