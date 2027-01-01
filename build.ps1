# Builds build\TopClock.exe with Zig (https://ziglang.org). Only Windows' own DLLs are linked.
param([string]$Zig = 'zig')
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force build | Out-Null

& $Zig rc /:target x86_64 res\topclock.rc build\topclock.res
if ($LASTEXITCODE) { exit $LASTEXITCODE }

& $Zig c++ -target x86_64-windows-gnu -std=c++17 -Os -s -municode "-Wl,--subsystem,windows" `
    -DUNICODE -D_UNICODE `
    src\topclock.cpp build\topclock.res -o build\TopClock.exe `
    -ld2d1 -ldwrite -lwindowscodecs -ldwmapi -lole32 -lshell32 -luser32 -lgdi32 -luuid
exit $LASTEXITCODE
