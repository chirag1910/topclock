# Draws res/topclock.ico (PNG frames). Run once; the .ico is kept in the repo.
Add-Type -AssemblyName System.Drawing
$frames = foreach ($s in 16, 24, 32, 48, 64, 256) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $u = $s / 32.0
    $g.FillEllipse([System.Drawing.Brushes]::Black, [single](1 * $u), [single](1 * $u), [single](30 * $u), [single](30 * $u))
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), ([single](2.6 * $u))
    $pen.StartCap = 'Round'; $pen.EndCap = 'Round'
    $g.DrawLine($pen, [single](16 * $u), [single](16 * $u), [single](16 * $u), [single](8 * $u))
    $g.DrawLine($pen, [single](16 * $u), [single](16 * $u), [single](22 * $u), [single](19 * $u))
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , @($s, $ms.ToArray())
}
$out = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$frames.Count)
$offset = 6 + 16 * $frames.Count
foreach ($f in $frames) {
    $dim = [byte]($f[0] % 256)
    $w.Write($dim); $w.Write($dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$f[1].Length); $w.Write([uint32]$offset)
    $offset += $f[1].Length
}
foreach ($f in $frames) { $w.Write([byte[]]$f[1]) }
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot '..\res\topclock.ico'), $out.ToArray())
