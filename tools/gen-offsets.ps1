param(
    [string]$Header = "C:\Aether\module\RBX\client_offsets.hpp",
    [string]$OutFile = "C:\Aether\offsets.seed"
)

$ErrorActionPreference = "Stop"
$text = Get-Content -LiteralPath $Header -Raw

$pattern = 'const uintptr_t\s+(\w+)\s*=\s*REBASE\(\s*0x([0-9A-Fa-f]+)\s*\)'
$matches = [regex]::Matches($text, $pattern)

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add("# generated from client_offsets.hpp - do not edit by hand")
$lines.Add("# name=hex-rva")

$seen = @{}
foreach ($m in $matches) {
    $name = $m.Groups[1].Value
    $value = [Convert]::ToUInt64($m.Groups[2].Value, 16)
    if ($value -eq 0) { continue }
    if ($seen.ContainsKey($name)) { continue }
    $seen[$name] = $true
    $lines.Add(("{0}={1:X}" -f $name, $value))
}

Set-Content -LiteralPath $OutFile -Value $lines -Encoding ASCII
Write-Output "wrote $($lines.Count - 2) offsets to $OutFile"
