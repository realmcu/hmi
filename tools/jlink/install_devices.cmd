@echo off
rem Register RTL8762D (with the SDK SPI-flash loader) in a J-Link installation.
rem Needs write access to the J-Link directory, so run it as administrator.
rem
rem   tools\jlink\install_devices.cmd
rem   tools\jlink\install_devices.cmd "C:\Users\me\SEGGER\JLink"
setlocal EnableExtensions

set "ROOT=%~dp0..\.."
set "JL=%~1"
if "%JL%"=="" set "JL=%JLINK_DIR%"
if "%JL%"=="" if exist "%USERPROFILE%\SEGGER\JLink\JLinkARM.dll" set "JL=%USERPROFILE%\SEGGER\JLink"
if "%JL%"=="" if exist "%ProgramFiles(x86)%\SEGGER\JLink\JLinkARM.dll" set "JL=%ProgramFiles(x86)%\SEGGER\JLink"
if "%JL%"=="" if exist "%ProgramFiles%\SEGGER\JLink\JLinkARM.dll" set "JL=%ProgramFiles%\SEGGER\JLink"
if "%JL%"=="" (
    echo [jlink] installation not found; pass its directory as first argument
    exit /b 1
)

set "XML=%JL%\JLinkDevices.xml"
if not exist "%XML%" (
    echo [jlink] %XML% not found
    exit /b 1
)

findstr /c:"RTL8762D" "%XML%" >nul
if not errorlevel 1 (
    echo [jlink] device RTL8762D already present
) else (
    copy /y "%XML%" "%XML%.bak" >nul
    findstr /v /c:"</DataBase>" "%XML%" > "%TEMP%\jlinkdb_head.xml"
    type "%TEMP%\jlinkdb_head.xml" "%~dp0JLinkDevices.xml.fragment" > "%TEMP%\jlinkdb_new.xml"
    >>"%TEMP%\jlinkdb_new.xml" echo ^</DataBase^>
    copy /y "%TEMP%\jlinkdb_new.xml" "%XML%" >nul
    echo [jlink] device RTL8762D added to %XML%
)

set "FLM=%~2"
if "%FLM%"=="" set "FLM=%ROOT%\..\sdk\tool\flash\RTL876x_SPI_FLASH.FLM"
if not exist "%FLM%" (
    echo [jlink] FLM not found: %FLM%
    exit /b 1
)

if not exist "%JL%\Devices\Realtek\RTL8762D" mkdir "%JL%\Devices\Realtek\RTL8762D"
copy /y "%FLM%" "%JL%\Devices\Realtek\RTL8762D\" >nul
echo [jlink] loader installed: %JL%\Devices\Realtek\RTL8762D\RTL876x_SPI_FLASH.FLM
exit /b 0
