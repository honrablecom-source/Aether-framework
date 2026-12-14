@echo off
setlocal
cd /d "%~dp0"

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [!] vcvars64.bat not found.
    exit /b 1
)

set EXTRA=
set NAME=AetherProxy.dll
if /I "%~1"=="inert" (
    set EXTRA=/DPROXY_INERT
    set NAME=AetherProxyInert.dll
)

cl /nologo /std:c++20 /EHsc /O2 /MT /W3 %EXTRA% ^
    /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
    proxy\proxy.cpp ^
    /LD /Fe:%NAME% ^
    /link /SUBSYSTEM:WINDOWS kernel32.lib

if errorlevel 1 (
    echo.
    echo [!] BUILD FAILED
    exit /b 1
)

echo.
echo [+] BUILD OK: %NAME%
