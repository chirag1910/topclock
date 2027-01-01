# Draws res/topclock.ico (PNG frames): a colour tile with the notch hanging from its top edge and a clock below.
# Run after changing the design; the .ico is kept in the repo.
param([string]$Preview)
Add-Type -AssemblyName System.Drawing

function Color($a, $hex) { [System.Drawing.Color]::FromArgb($a, ($hex -shr 16) -band 255, ($hex -shr 8) -band 255, $hex -band 255) }

# rounded square in a 256-unit design
function Tile([single]$x, [single]$y, [single]$size, [single]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $size - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $size - $d, $y + $size - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $size - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    $p
}

function Draw($s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.ScaleTransform($s / 256.0, $s / 256.0)
    $small = $s -le 32

    $tile = Tile 8 8 240 56
    $fill = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF 8, 8), (New-Object System.Drawing.PointF 248, 248), (Color 255 0x38bdf8), (Color 255 0x6d28d9)
    $g.FillPath($fill, $tile)

    # the notch: flared into the top edge, rounded below
    $depth = if ($small) { 74 } else { 66 }
    $n = New-Object System.Drawing.Drawing2D.GraphicsPath
    $b = 8 + $depth
    $n.AddBezier(52, 8, 63, 8, 72, 17, 72, 28)
    $n.AddLine(72, 28, 72, $b - 28)
    $n.AddArc(72, $b - 56, 56, 56, 180, -90)
    $n.AddLine(100, $b, 156, $b)
    $n.AddArc(128, $b - 56, 56, 56, 90, -90)
    $n.AddLine(184, $b - 28, 184, 28)
    $n.AddBezier(184, 28, 184, 17, 193, 8, 204, 8)
    $n.CloseFigure()
    $g.FillPath((New-Object System.Drawing.SolidBrush (Color 255 0x0a0a0c)), $n)

    # clock
    $cx = 128; $cy = 158; $r = if ($small) { 70 } else { 66 }
    $white = New-Object System.Drawing.SolidBrush (Color 255 0xffffff)
    $g.FillEllipse((New-Object System.Drawing.SolidBrush (Color 50 0x1e1b4b)), $cx - $r, $cy - $r + 7, 2 * $r, 2 * $r)
    $g.FillEllipse($white, $cx - $r, $cy - $r, 2 * $r, 2 * $r)
    $hand = New-Object System.Drawing.Pen (Color 255 0x1e1b4b), ([single]$(if ($small) { 20 } else { 14 }))
    $hand.StartCap = 'Round'; $hand.EndCap = 'Round'
    $g.DrawLine($hand, $cx, $cy, $cx, $cy - 40)
    $g.DrawLine($hand, $cx, $cy, $cx + 31, $cy + 17)

    $g.Dispose()
    $bmp
}

$frames = foreach ($s in 16, 20, 24, 32, 40, 48, 64, 256) {
    $bmp = Draw $s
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

if ($Preview) {
    $sheet = New-Object System.Drawing.Bitmap 520, 300
    $g = [System.Drawing.Graphics]::FromImage($sheet)
    $g.Clear((Color 255 0xf3f3f3))
    $g.DrawImage((Draw 256), 10, 20)
    $x = 290
    foreach ($s in 64, 48, 32, 24, 16) { $b = Draw $s; $g.DrawImage($b, $x, 60, $s, $s); $x += $s + 8 }
    $g.FillRectangle((New-Object System.Drawing.SolidBrush (Color 255 0x1f1f1f)), 280, 160, 240, 100)
    $x = 290
    foreach ($s in 64, 48, 32, 24, 16) { $b = Draw $s; $g.DrawImage($b, $x, 180, $s, $s); $x += $s + 8 }
    $sheet.Save($Preview)
}
