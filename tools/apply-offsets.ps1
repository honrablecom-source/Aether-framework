param(
    [string]$Root     = "C:\Aether",
    [string]$Offsets  = "",
    [switch]$NoBuild
)

# Folds a scan result back into the module's compiled offset table.
#
# client_offsets.hpp keeps constant expressions because update.hpp uses several
# entries as constexpr (signal_offsets, BytecodeOffset). A scan therefore lands in
# that header and the module is rebuilt, rather than being overridden at runtime.

$ErrorActionPreference = "Stop"
if (-not $Offsets) { $Offsets = Join-Path $Root "offsets.json" }
if (-not (Test-Path $Offsets)) { Write-Output "missing $Offsets"; exit 1 }

$header = Join-Path $Root "module\RBX\client_offsets.hpp"
$text = Get-Content -LiteralPath $header -Raw

$json = Get-Content -LiteralPath $Offsets -Raw | ConvertFrom-Json
$entries = @{}
foreach ($entry in $json.offsets) { $entries[$entry.name] = $entry }

$applied = 0
$skipped = 0
$unmatched = New-Object System.Collections.Generic.List[string]

$result = [regex]::Replace($text, '(const uintptr_t\s+(\w+)\s*=\s*)(REBASE\(\s*0x([0-9A-Fa-f]+)\s*\)|0x([0-9A-Fa-f]+))(\s*;)', {
    param($m)
    $prefix = $m.Groups[1].Value
    $name = $m.Groups[2].Value
    $expr = $m.Groups[3].Value
    $suffix = $m.Groups[6].Value

    if (-not $entries.ContainsKey($name)) { $script:unmatched.Add($name); return $m.Value }
    $entry = $entries[$name]
    if ($entry.state -eq "missing" -or $entry.state -eq "ambiguous" -or $entry.rva -eq 0) { $script:skipped++; return $m.Value }

    $newRva = [uint32]$entry.rva
    $oldRva = if ($m.Groups[4].Success) { [Convert]::ToUInt32($m.Groups[4].Value, 16) } else { [Convert]::ToUInt32($m.Groups[5].Value, 16) }
    if ($newRva -eq $oldRva) { return $m.Value }

    $script:applied++
    if ($m.Groups[4].Success) { return ('{0}REBASE(0x{1:X}){2}' -f $prefix, $newRva, $suffix) }
    return ('{0}0x{1:X}{2}' -f $prefix, $newRva, $suffix)
})

Set-Content -LiteralPath $header -Value $result -Encoding ASCII

Write-Output "applied: $applied"
Write-Output "kept (unresolved): $skipped"
if ($unmatched.Count -gt 0) { Write-Output "not in header: $($unmatched.Count)" }

if ($applied -gt 0 -and -not $NoBuild) {
    Write-Output "rebuilding module..."
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $Root "tools\build-module.ps1")
}
