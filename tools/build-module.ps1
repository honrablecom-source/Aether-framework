param(
    [string]$ModuleDir = "C:\Aether\module",
    [string]$OutDll    = "C:\Aether\AetherModule.dll"
)

$ErrorActionPreference = "Stop"
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
$buildDir = Join-Path $ModuleDir "build"
$objDir = Join-Path $buildDir "obj"
New-Item -ItemType Directory -Force -Path $objDir | Out-Null
Get-ChildItem $objDir -File -ErrorAction SilentlyContinue | Remove-Item -Force

$dep = Join-Path $ModuleDir "Dependencies"
$luau = Join-Path $dep "Luau2"

$sources = @()
$sources += Get-ChildItem $ModuleDir -File -Filter *.cpp | ForEach-Object { $_.FullName }
$sources += Get-ChildItem $ModuleDir -Recurse -File -Filter *.cpp |
    Where-Object { $_.FullName -notmatch '\\Dependencies\\|\\build\\' } | ForEach-Object { $_.FullName }
$sources += Get-ChildItem $luau -Recurse -File -Filter *.cpp | ForEach-Object { $_.FullName }
$sources += Get-ChildItem (Join-Path $dep "imgui") -Recurse -File -Filter *.cpp |
    Where-Object { $_.Name -ne "imgui_demo.cpp" } | ForEach-Object { $_.FullName }
$sources = $sources | Sort-Object -Unique

$includes = @(
    $ModuleDir,
    $dep,
    (Join-Path $dep "imgui"),
    (Join-Path $dep "cpp-httplib"),
    (Join-Path $dep "Zstd\include"),
    (Join-Path $dep "mbedtls\include"),
    (Join-Path $dep "nlohmann"),
    $luau,
    (Join-Path $luau "Common\include"),
    (Join-Path $luau "VM\include"),
    (Join-Path $luau "VM\src"),
    (Join-Path $luau "Ast\src"),
    (Join-Path $luau "Compiler\include"),
    (Join-Path $luau "Compiler\src"),
    (Join-Path $luau "Bytecode\include"),
    (Join-Path $luau "Bytecode\src"),
    (Join-Path $dep "psa")
)

$incLine = ($includes | ForEach-Object { '/I"{0}"' -f $_.TrimEnd('\') }) -join " "

($sources | ForEach-Object { '"{0}"' -f $_ }) | Set-Content -LiteralPath (Join-Path $buildDir "sources.rsp") -Encoding ASCII
Write-Output "sources: $($sources.Count)"

$cmd = @"
@echo off
setlocal
call "$vcvars" >nul
if errorlevel 1 (echo vcvars failed & exit /b 1)
cd /d "$buildDir"
echo [compile] %DATE% %TIME%
cl /nologo /c /MP /std:c++20 /EHsc /O2 /MD /W3 /wd4996 /bigobj /wd4267 /wd4244 /DNDEBUG /DUNICODE /D_UNICODE /DYUBXMODULE_EXPORTS /D_WINDOWS /D_USRDLL /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS $incLine /Foobj\ @sources.rsp > compile.log 2>&1
if errorlevel 1 (
  echo [compile failed]
  exit /b 1
)
echo [link]
link /nologo /DLL /INCREMENTAL:NO /OPT:REF /OPT:ICF /MAP:"$ModuleDir\build\AetherModule.map" /OUT:"$OutDll" /LIBPATH:"$(Join-Path $dep 'Zstd\lib')" /LIBPATH:"$(Join-Path $dep 'mbedtls\lib')" obj\*.obj zstd_static.lib mbedtls.lib Ws2_32.lib Wldap32.lib Normaliz.lib Crypt32.lib d3d11.lib dxgi.lib d3dcompiler.lib Winhttp.lib user32.lib gdi32.lib shell32.lib comdlg32.lib ole32.lib advapi32.lib dwmapi.lib imm32.lib bcrypt.lib psapi.lib > link.log 2>&1
if errorlevel 1 (
  echo [link failed]
  exit /b 1
)
echo [ok] $OutDll
"@

$cmdPath = Join-Path $buildDir "build.cmd"
Set-Content -LiteralPath $cmdPath -Value $cmd -Encoding ASCII
Write-Output "running $cmdPath"
& cmd /c $cmdPath
$code = $LASTEXITCODE
Write-Output "exit=$code"

if (Test-Path (Join-Path $buildDir "compile.log")) {
    $errs = Select-String -LiteralPath (Join-Path $buildDir "compile.log") -Pattern ' error ' -ErrorAction SilentlyContinue
    if ($errs) {
        Write-Output "=== first 25 compile errors ==="
        $errs | Select-Object -First 25 | ForEach-Object { $_.Line.Trim() }
    }
}
if (Test-Path (Join-Path $buildDir "link.log")) {
    $lerrs = Select-String -LiteralPath (Join-Path $buildDir "link.log") -Pattern 'error|unresolved' -ErrorAction SilentlyContinue
    if ($lerrs) {
        Write-Output "=== first 25 link errors ==="
        $lerrs | Select-Object -First 25 | ForEach-Object { $_.Line.Trim() }
    }
}
if (Test-Path $OutDll) {
    Get-Item $OutDll | Select-Object FullName, Length, LastWriteTime | Format-Table -AutoSize
}





