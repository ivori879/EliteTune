# Genere assets/elitetune.ico (16, 24, 32, 48, 64, 256 px, images PNG dans un conteneur ICO).
# Outil de developpement : l'icone generee est versionnee, ce script n'est a relancer que pour la modifier.
#   powershell -ExecutionPolicy Bypass -File tools\make_icon.ps1
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root "assets\elitetune.ico"
New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null

function New-IconPng([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)
    $s = $size / 256.0
    # Fond : carre arrondi #161922, bord #252A36
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $r = 56 * $s; $x = 8 * $s; $w = 240 * $s
    $path.AddArc($x, $x, $r, $r, 180, 90); $path.AddArc($x + $w - $r, $x, $r, $r, 270, 90)
    $path.AddArc($x + $w - $r, $x + $w - $r, $r, $r, 0, 90); $path.AddArc($x, $x + $w - $r, $r, $r, 90, 90)
    $path.CloseFigure()
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 0x16, 0x19, 0x22))), $path)
    $g.DrawPath((New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 0x25, 0x2A, 0x36)), ([Math]::Max(1, 6 * $s))), $path)
    # Radar : anneau cyan (brut) et point vert (traite)
    $c = 128 * $s; $rr = 78 * $s
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 0x38, 0xBD, 0xF8)), ([Math]::Max(1.5, 14 * $s))
    $g.DrawEllipse($pen, $c - $rr, $c - $rr, 2 * $rr, 2 * $rr)
    if ($size -ge 32) {
        $thin = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(110, 0x8B, 0x93, 0xA7)), ([Math]::Max(1, 4 * $s))
        $g.DrawLine($thin, $c - $rr, $c, $c + $rr, $c); $g.DrawLine($thin, $c, $c - $rr, $c, $c + $rr)
    }
    $d = 30 * $s; $px = $c + 34 * $s; $py = $c - 34 * $s
    $g.FillEllipse((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 0x10, 0xB9, 0x81))), $px - $d, $py - $d, 2 * $d, 2 * $d)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return , $ms.ToArray()
}

$sizes = 16, 24, 32, 48, 64, 256
$pngs = foreach ($sz in $sizes) { , (New-IconPng $sz) }
$fs = [System.IO.File]::Create($out)
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $sz = $sizes[$i]; $len = $pngs[$i].Length
    $bw.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz }))); $bw.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $bw.Write([byte]0); $bw.Write([byte]0); $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$len); $bw.Write([UInt32]$offset)
    $offset += $len
}
foreach ($p in $pngs) { $bw.Write($p) }
$bw.Close()
Write-Host "Icone ecrite : $out"
