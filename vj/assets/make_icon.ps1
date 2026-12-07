# Draws the Recompful Joe 2 icon (comic burst + "RJ2") into recompful.ico (PNG frames 16..256).
Add-Type -AssemblyName System.Drawing
$out = Join-Path $PSScriptRoot 'recompful.ico'
function Frame([int]$n) {
    $bmp = New-Object System.Drawing.Bitmap $n, $n
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAlias'
    $g.Clear([System.Drawing.Color]::Transparent)
    $c = $n / 2.0
    $pts = New-Object 'System.Collections.Generic.List[System.Drawing.PointF]'
    for ($i = 0; $i -lt 24; $i++) {
        $r = if ($i % 2 -eq 0) { $n * 0.49 } else { $n * 0.33 }
        $a = [math]::PI * 2 * $i / 24 - [math]::PI / 2
        $pts.Add((New-Object System.Drawing.PointF ($c + $r * [math]::Cos($a)), ($c + $r * [math]::Sin($a))))
    }
    $g.FillPolygon((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 20, 90, 255))), $pts.ToArray())
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 4, 6, 28)), ([math]::Max(1, $n / 28))
    $pen.LineJoin = 'Round'
    $g.DrawPolygon($pen, $pts.ToArray())
    $f = New-Object System.Drawing.Font 'Impact', ($n * 0.30), 'Regular', 'Pixel'
    $sf = New-Object System.Drawing.StringFormat; $sf.Alignment = 'Center'; $sf.LineAlignment = 'Center'
    $rect = New-Object System.Drawing.RectangleF 0, ($n * 0.02), $n, $n
    $gp = New-Object System.Drawing.Drawing2D.GraphicsPath
    $gp.AddString('RJ2', $f.FontFamily, 0, $n * 0.36, $rect, $sf)
    $g.DrawPath((New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 4, 6, 28)), ([math]::Max(2, $n / 14))), $gp)
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 255, 90, 175))), $gp)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return ,$ms.ToArray()
}
$sizes = 16, 24, 32, 48, 64, 128, 256
$frames = $sizes | ForEach-Object { , (Frame $_) }
$fs = [System.IO.File]::Create($out)
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count)
$off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $d = $frames[$i]
    $bw.Write([byte]($s % 256)); $bw.Write([byte]($s % 256)); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([uint16]1); $bw.Write([uint16]32); $bw.Write([uint32]$d.Length); $bw.Write([uint32]$off)
    $off += $d.Length
}
foreach ($d in $frames) { $bw.Write($d) }
$bw.Close()
Write-Host "wrote $out"
