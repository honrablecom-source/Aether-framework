#requires -version 5.1
<#
.SYNOPSIS
    Installs the WebView2Loader proxy into the newest Roblox client.

.DESCRIPTION
    The client loads WebView2Loader.dll from its own version folder through the
    normal loader. Replacing that file with a forwarder makes the module load as
    an ordinary dependency: no remote thread, no executable allocation, no
    injected image. The original is renamed, not overwritten, so the change is
    reversible with revert-proxy.ps1.

    Re-run after every Roblox update: the updater drops a fresh version folder
    with the stock DLL in it.
#>
[CmdletBinding()]
param(
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'
# This script lives in tools\; the built artifacts sit one level up.
$here = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$proxy = Join-Path $here 'AetherProxy.dll'
$module = Join-Path $here 'AetherModule.dll'

if (-not (Test-Path $proxy)) { throw "missing $proxy - run build-proxy.bat first" }
if (-not (Test-Path $module)) { throw "missing $module - run tools\build-module.ps1 first" }

$root = Join-Path $env:LOCALAPPDATA 'Roblox\Versions'
if ($Version) {
    $folder = Join-Path $root $Version
} else {
    $folder = Get-ChildItem $root -Directory |
        Where-Object { Test-Path (Join-Path $_.FullName 'RobloxPlayerBeta.exe') } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1 -ExpandProperty FullName
}
if (-not $folder) { throw 'no client version folder found' }

$target = Join-Path $folder 'WebView2Loader.dll'
$backup = Join-Path $folder 'WebView2Loader_orig.dll'
if (-not (Test-Path $target)) { throw "missing $target" }

# First install only: preserve the original under its renamed name.
if (-not (Test-Path $backup)) {
    Move-Item -LiteralPath $target -Destination $backup
    Write-Host "[.] original preserved as WebView2Loader_orig.dll"
} elseif ((Get-Item $target).Length -eq (Get-Item $backup).Length -and
          (Get-FileHash $target).Hash -eq (Get-FileHash $backup).Hash) {
    Write-Host "[.] stock DLL present again (update ran) - replacing it"
    Move-Item -LiteralPath $target -Destination $backup -Force
}

Copy-Item -LiteralPath $proxy -Destination $target -Force
Write-Host "[+] proxy installed: $target"

$local = Join-Path $env:LOCALAPPDATA 'Aether'
New-Item -ItemType Directory -Force -Path $local | Out-Null
Copy-Item -LiteralPath $module -Destination (Join-Path $local 'AetherModule.dll') -Force
Write-Host "[+] module staged: $local\AetherModule.dll"

Write-Host ''
Write-Host "[V] filed. proxy deployed to $folder"
