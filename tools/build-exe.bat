@echo off
setlocal
cd /d "%~dp0"

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [!] vcvars64.bat not found. Install Visual Studio Build Tools with C++ workload.
    exit /b 1
)

set IMGUI=vendor\imgui
set TED=vendor\texteditor

cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /wd4996 ^
    /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS ^
    /I"%IMGUI%" /I"%IMGUI%\backends" /I"%TED%" /Ivendor\nlohmann /Isrc ^
    src\main.cpp src\app.cpp src\ui.cpp src\inject.cpp src\executor.cpp src\offsets.cpp ^
    "%TED%\TextEditor.cpp" ^
    "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" ^
    "%IMGUI%\backends\imgui_impl_win32.cpp" "%IMGUI%\backends\imgui_impl_dx11.cpp" ^
    /Fe:Aether.exe ^
    /link /SUBSYSTEM:WINDOWS ^
    user32.lib gdi32.lib d3d11.lib d3dcompiler.lib dxgi.lib ws2_32.lib psapi.lib ^
    shell32.lib comdlg32.lib ole32.lib dwmapi.lib shcore.lib imm32.lib advapi32.lib version.lib

if errorlevel 1 (
    echo.
    echo [!] BUILD FAILED
    exit /b 1
)

echo.
echo [+] BUILD OK: Aether.exe

