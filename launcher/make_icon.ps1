# Draws the GT emblem (blue "G", red "T", same shapes as draw_logo in launcher.cpp) and writes
# launcher/gt1.ico with 16, 32, 48 and 256 px PNG images.
param([string]$Out = (Join-Path $PSScriptRoot "gt1.ico"))
Add-Type -AssemblyName System.Drawing

function Draw-Emblem([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = "AntiAlias"
    $g.Clear([System.Drawing.Color]::Transparent)
    # emblem is 196 x 96 units; fit it with a margin, centred vertically
    $s = ($size * 0.96) / 196.0
    $ox = $size * 0.02; $oy = ($size - 96 * $s) / 2
    $blue = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 20, 40, 210))
    $red = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 200, 10, 20))
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $p.AddArc([single]($ox), [single]($oy), [single](120 * $s), [single](100 * $s), 120, 160)
    $p.AddArc([single]($ox + 34 * $s), [single]($oy + 26 * $s), [single](64 * $s), [single](50 * $s), 280, -160)
    $p.CloseFigure()
    $g.FillPath($blue, $p)
    $pt = { param($x, $y) New-Object System.Drawing.PointF ([single]($ox + $x * $s)), ([single]($oy + $y * $s)) }
    $g.FillPolygon($blue, [System.Drawing.PointF[]]@((& $pt 60 52), (& $pt 96 52), (& $pt 88 96), (& $pt 52 96)))
    $g.FillPolygon($red, [System.Drawing.PointF[]]@((& $pt 108 0), (& $pt 196 0), (& $pt 190 24), (& $pt 102 24)))
    $g.FillPolygon($red, [System.Drawing.PointF[]]@((& $pt 122 24), (& $pt 154 24), (& $pt 136 96), (& $pt 104 96)))
    $g.Dispose()
    return $bmp
}

$sizes = @(16, 32, 48, 256)
$pngs = @()
foreach ($sz in $sizes) {
    $b = Draw-Emblem $sz
    $ms = New-Object System.IO.MemoryStream
    $b.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += , $ms.ToArray()
    $b.Dispose()
}
# ICO: header, directory entries, PNG data
$fs = [System.IO.File]::Create($Out)
$w = New-Object System.IO.BinaryWriter $fs
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $sz = $sizes[$i]
    $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz }))); $w.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $w.Write([byte]0); $w.Write([byte]0); $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$pngs[$i].Length); $w.Write([uint32]$offset)
    $offset += $pngs[$i].Length
}
foreach ($d in $pngs) { $w.Write($d) }
$w.Close()
"icon: $Out"
