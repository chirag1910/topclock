# Fails if the exe needs any DLL that does not ship with Windows.
param([string]$Exe = "$PSScriptRoot\..\build\TopClock.exe")
$bytes = [System.IO.File]::ReadAllBytes((Resolve-Path $Exe))
function U16($o) { [BitConverter]::ToUInt16($bytes, $o) }
function U32($o) { [BitConverter]::ToUInt32($bytes, $o) }

$pe = U32 0x3C
$sectionCount = U16 ($pe + 6)
$optional = $pe + 24
$sections = $optional + (U16 ($pe + 20))
function Offset($rva) {
    for ($i = 0; $i -lt $sectionCount; $i++) {
        $s = $sections + 40 * $i
        $va = U32 ($s + 12); $size = U32 ($s + 16)
        if ($rva -ge $va -and $rva -lt $va + $size) { return $rva - $va + (U32 ($s + 20)) }
    }
    throw "address $rva is outside every section"
}

$names = @()
$entry = Offset (U32 ($optional + 120))   # import directory of a 64-bit image
while (($rva = U32 ($entry + 12)) -ne 0) {
    $start = Offset $rva; $end = $start
    while ($bytes[$end]) { $end++ }
    $names += [System.Text.Encoding]::ASCII.GetString($bytes, $start, $end - $start)
    $entry += 20
}

$names | Sort-Object
$missing = $names | Where-Object { $_ -notlike 'api-ms-win-*' -and -not (Test-Path "$env:SystemRoot\System32\$_") }
$extra = $names | Where-Object { $_ -match '^(vcruntime|msvcp|libc\+\+|libgcc|libstdc|libwinpthread)' }
if ($missing -or $extra) { Write-Error "Not part of Windows: $($missing + $extra)"; exit 1 }
"All imports ship with Windows."
