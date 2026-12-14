#requires -version 5.1
<#
.SYNOPSIS
    Removes the WebView2Loader proxy and restores the stock client DLL.
#>
[CmdletBinding()]
param(
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'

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

if (-not (Test-Path $backup)) {
    Write-Host "[.] no backup present - nothing to revert"
    return
}

Remove-Item -LiteralPath $target -Force -ErrorAction SilentlyContinue
Move-Item -LiteralPath $backup -Destination $target -Force
Write-Host "[+] stock DLL restored: $target"
Write-Host ''
Write-Host "[V] filed. client reverted"
