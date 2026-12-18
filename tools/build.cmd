@echo off
rem Build the RTL8762D wristband image on Windows (CMake + Ninja + arm-none-eabi-gcc).
rem
rem   tools\build.cmd
rem   tools\build.cmd rebuild
rem   set JOBS=8 & tools\build.cmd
setlocal EnableExtensions

set "ROOT=%~dp0.."
set "TC=%ARM_TOOLCHAIN_DIR%"
if "%TC%"=="" if exist "D:\Arm GNU Toolchain arm-none-eabi\13.2 Rel1\bin\arm-none-eabi-gcc.exe" set "TC=D:\Arm GNU Toolchain arm-none-eabi\13.2 Rel1\bin"
if "%TC%"=="" for /f "delims=" %%p in ('where arm-none-eabi-gcc 2^>nul') do if not defined TC set "TC=%%~dp"
if "%TC%"=="" (
    echo [build] arm-none-eabi-gcc not found; set ARM_TOOLCHAIN_DIR
    exit /b 1
)

if /i "%~1"=="rebuild" (
    if exist "%ROOT%\build" rd /s /q "%ROOT%\build"
    echo [build] removed %ROOT%\build
)

echo [build] toolchain = %TC%
cmake -S "%ROOT%" -B "%ROOT%\build" -G Ninja "-DCMAKE_TOOLCHAIN_FILE=%ROOT%\cmake\arm-none-eabi.cmake" "-DARM_TOOLCHAIN_DIR=%TC%"
if errorlevel 1 exit /b 1

if "%JOBS%"=="" (
    cmake --build "%ROOT%\build"
) else (
    cmake --build "%ROOT%\build" --parallel %JOBS%
)
if errorlevel 1 exit /b 1

set "IMG="
for /f "delims=" %%f in ('dir /b /o-d "%ROOT%\build\bin\wristband_MP_*.bin" 2^>nul') do if not defined IMG set "IMG=%ROOT%\build\bin\%%f"
if defined IMG echo [build] image = %IMG%
exit /b 0
