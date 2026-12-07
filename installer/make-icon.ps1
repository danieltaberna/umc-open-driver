# Renders the UMC22 Control icon (same design as assets/umc22.svg) with GDI+ at every Windows icon
# size and packs them into assets/umc22.ico (PNG-compressed entries). Also writes assets/umc22-256.png.
# Usage: powershell -File installer\make-icon.ps1
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$assets = Join-Path $root 'assets'
New-Item -ItemType Directory -Force $assets | Out-Null

function Rounded([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90); $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90); $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure(); return $p
}
function C([string]$hex, [int]$a = 255) {
    $c = [System.Drawing.ColorTranslator]::FromHtml($hex); return [System.Drawing.Color]::FromArgb($a, $c)
}
function VGrad([float]$y0, [float]$y1, $c0, $c1) {
    New-Object System.Drawing.Drawing2D.LinearGradientBrush ([System.Drawing.PointF]::new(0, $y0)), ([System.Drawing.PointF]::new(0, $y1)), $c0, $c1
}

function Render([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'; $g.Clear([System.Drawing.Color]::Transparent)
    $s = $size / 256.0
    $g.ScaleTransform($s, $s)
    $small = $size -le 24   # at 16/24 px keep only the essentials so it stays crisp

    $g.FillPath((VGrad 8 248 (C '#D9DDE2') (C '#7C828A')), (Rounded 8 8 240 240 56))
    $g.FillPath((VGrad 14 242 (C '#2E333B') (C '#111316')), (Rounded 14 14 228 228 51))

    $w = if ($small) { 24 } else { 16 }
    $track = New-Object System.Drawing.Pen (C '#2A2E35'), $w; $track.StartCap = 'Round'; $track.EndCap = 'Round'
    $g.DrawArc($track, 44, 44, 168, 168, 135, 270)
    # level arc in three colour bands: green -> yellow -> orange
    foreach ($band in @(@('#2ECC71', 135, 170), @('#F1C40F', 305, 60), @('#FF6B35', 365, 40))) {
        $pen = New-Object System.Drawing.Pen (C $band[0]), $w; $pen.StartCap = 'Round'; $pen.EndCap = 'Round'
        $g.DrawArc($pen, 44, 44, 168, 168, $band[1], $band[2])
    }
    $g.FillEllipse((New-Object System.Drawing.SolidBrush (C '#0B0C0E')), 68, 68, 120, 120)
    $g.FillEllipse((VGrad 74 182 (C '#4A4F57') (C '#16181C')), 74, 74, 108, 108)
    if (-not $small) { $g.DrawEllipse((New-Object System.Drawing.Pen (C '#5E646C'), 2), 74, 74, 108, 108) }
    $ptr = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), ($(if ($small) { 16 } else { 10 }))
    $ptr.StartCap = 'Round'; $ptr.EndCap = 'Round'
    $g.DrawLine($ptr, 128, 128, 157, 99)
    if (-not $small) {
        $g.FillEllipse((New-Object System.Drawing.SolidBrush (C '#1C1F23')), 119, 119, 18, 18)
        $g.FillEllipse((New-Object System.Drawing.SolidBrush (C '#2ECC71' 64)), 108, 194, 40, 40)
    }
    $g.FillEllipse((New-Object System.Drawing.SolidBrush (C '#2ECC71')), 116, 202, 24, 24)
    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$pngs = foreach ($sz in $sizes) {
    $bmp = Render $sz
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    if ($sz -eq 256) { $bmp.Save((Join-Path $assets 'umc22-256.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
    if ($sz -eq 64) { $bmp.Save((Join-Path $assets 'umc22-64.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
    $bmp.Dispose()
    , $ms.ToArray()
}

# ICO container: ICONDIR + ICONDIRENTRY[] + PNG payloads.
$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $sz = $sizes[$i]; $len = $pngs[$i].Length
    $bw.Write([byte]($sz % 256)); $bw.Write([byte]($sz % 256)); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]$len); $bw.Write([UInt32]$offset)
    $offset += $len
}
foreach ($p in $pngs) { $bw.Write($p) }
[System.IO.File]::WriteAllBytes((Join-Path $assets 'umc22.ico'), $out.ToArray())
Write-Host "Wrote $(Join-Path $assets 'umc22.ico') ($($sizes -join ', ') px)"
