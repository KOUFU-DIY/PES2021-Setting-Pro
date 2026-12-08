# Draws the application icon and writes src\app.ico with the usual sizes.
# The look follows the official Settings.exe icon - a dark indigo field framed by mint and red sweeps, white
# symbols on it - with a gamepad and a small gear instead of the two gears and a "PRO" tag instead of the game logo.
# Run it again after changing the drawing; build.bat then picks the file up.
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1 [-Preview <png>]
param([string]$Preview = '')
Add-Type -AssemblyName System.Drawing

function New-RoundRect([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

# An ellipse turned by $angle degrees around its centre.
function New-TiltedEllipse([single]$cx, [single]$cy, [single]$rx, [single]$ry, [single]$angle) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $p.AddEllipse($cx - $rx, $cy - $ry, 2 * $rx, 2 * $ry)
    $m = New-Object Drawing.Drawing2D.Matrix
    $m.RotateAt($angle, (New-Object Drawing.PointF $cx, $cy))
    $p.Transform($m)
    return $p
}

function New-Gear([single]$cx, [single]$cy, [single]$r, [int]$teeth) {
    $pts = New-Object 'System.Collections.Generic.List[System.Drawing.PointF]'
    $step = 2 * [Math]::PI / $teeth
    $root = $r * 0.74
    for ($k = 0; $k -lt $teeth; $k++) {
        $a = $k * $step - [Math]::PI / 2
        foreach ($pair in @(@($root, -0.31), @($r, -0.18), @($r, 0.18), @($root, 0.31))) {
            $b = $a + $pair[1] * $step
            $pts.Add((New-Object Drawing.PointF ([single]($cx + $pair[0] * [Math]::Cos($b))), ([single]($cy + $pair[0] * [Math]::Sin($b)))))
        }
    }
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $p.AddPolygon($pts.ToArray())
    return $p
}

function New-IconBitmap([int]$size) {
    $bmp = New-Object Drawing.Bitmap $size, $size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.TextRenderingHint = 'AntiAliasGridFit'
    $g.Clear([Drawing.Color]::Transparent)
    $s = [single]$size

    $indigo = [Drawing.Color]::FromArgb(255, 29, 17, 72)
    $mint = [Drawing.Color]::FromArgb(255, 40, 232, 166)
    $teal = [Drawing.Color]::FromArgb(255, 10, 176, 190)
    $red = [Drawing.Color]::FromArgb(255, 234, 52, 82)
    $blue = [Drawing.Color]::FromArgb(255, 44, 104, 230)

    # the tile: mint to teal, everything else is drawn inside it
    $tile = New-RoundRect ([single]($s * 0.02)) ([single]($s * 0.02)) ([single]($s * 0.96)) ([single]($s * 0.96)) ([single]($s * 0.14))
    $grad = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.PointF 0, 0), (New-Object Drawing.PointF $s, $s), $mint, $teal
    $g.FillPath($grad, $tile)
    $g.SetClip($tile)

    # sweeps around the field: a red one and a thin blue one, each a tilted ellipse peeking out from under the next
    $cx = [single]($s * 0.52); $cy = [single]($s * 0.52)
    if ($size -ge 32) { $g.FillPath((New-Object Drawing.SolidBrush $blue), (New-TiltedEllipse $cx $cy ([single]($s * 0.66)) ([single]($s * 0.468)) -37)) }
    $g.FillPath((New-Object Drawing.SolidBrush $red), (New-TiltedEllipse $cx $cy ([single]($s * 0.635)) ([single]($s * 0.452)) -30))
    # the dark field
    $g.FillPath((New-Object Drawing.SolidBrush $indigo), (New-TiltedEllipse $cx $cy ([single]($s * 0.60)) ([single]($s * 0.412)) -22))
    $g.ResetClip()

    # which details fit at this size
    $withGear = $size -ge 40
    $withTag = $size -ge 64
    $white = [Drawing.Brushes]::White
    $ink = New-Object Drawing.SolidBrush $indigo

    # gamepad, drawn in a unit square and placed by a transform
    $k = [single]0.94; $px = [single]0.50; $py = [single]0.55
    if ($withGear) { $k = [single]0.74; $px = [single]0.46; $py = [single]0.635 }
    if ($withTag) { $k = [single]0.70; $px = [single]0.45; $py = [single]0.66 }
    $state = $g.Save()
    $g.TranslateTransform([single]($s * $px), [single]($s * $py))
    $g.ScaleTransform([single]($s * $k), [single]($s * $k))
    $g.TranslateTransform(-0.5, -0.54)
    $pad = New-Object Drawing.Drawing2D.GraphicsPath
    $pad.FillMode = 'Winding'
    $pad.AddPath((New-RoundRect 0.15 0.33 0.70 0.30 0.13), $false)
    $pad.AddEllipse(0.11, 0.42, 0.31, 0.33)
    $pad.AddEllipse(0.58, 0.42, 0.31, 0.33)
    $g.FillPath($white, $pad)
    $half = [single]([Math]::Max(0.030, 0.8 / ($s * $k)))
    $g.FillRectangle($ink, [single](0.325 - 0.088), [single](0.49 - $half), [single]0.176, [single](2 * $half))
    $g.FillRectangle($ink, [single](0.325 - $half), [single](0.49 - 0.088), [single](2 * $half), [single]0.176)
    $r = [single]([Math]::Max(0.044, 1.0 / ($s * $k)))
    $g.FillEllipse($ink, [single](0.635 - $r), [single](0.535 - $r), [single](2 * $r), [single](2 * $r))
    $g.FillEllipse($ink, [single](0.735 - $r), [single](0.445 - $r), [single](2 * $r), [single](2 * $r))
    $g.Restore($state)

    if ($withGear) {
        $gx = [single]($s * 0.745); $gy = [single]($s * 0.365); $gr = [single]($s * 0.125)
        if ($withTag) { $gx = [single]($s * 0.755); $gy = [single]($s * 0.40); $gr = [single]($s * 0.118) }
        $g.FillPath($white, (New-Gear $gx $gy $gr 8))
        $hole = [single]($gr * 0.36)
        $g.FillEllipse($ink, $gx - $hole, $gy - $hole, 2 * $hole, 2 * $hole)
    }

    if ($withTag) {
        # "PRO" tag where the official icon carries the game logo
        $tw = [single]($s * 0.40); $th = [single]($s * 0.135)
        $tx = [single]($s * 0.20); $ty = [single]($s * 0.205)
        $g.FillPath($white, (New-RoundRect $tx $ty $tw $th ([single]($th / 2))))
        $font = New-Object Drawing.Font 'Segoe UI', ([single]($th * 0.70)), ([Drawing.FontStyle]::Bold), ([Drawing.GraphicsUnit]::Pixel)
        $fmt = New-Object Drawing.StringFormat
        $fmt.Alignment = 'Center'; $fmt.LineAlignment = 'Center'
        $g.DrawString('PRO', $font, $ink, (New-Object Drawing.RectangleF $tx, ([single]($ty + $th * 0.02)), $tw, $th), $fmt)
        $font.Dispose()
    }

    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$images = @()
foreach ($size in $sizes) {
    $bmp = New-IconBitmap $size
    $ms = New-Object IO.MemoryStream
    $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
    $images += , @($size, $ms.ToArray())
    $bmp.Dispose()
}

# .ico: a directory followed by the PNG images
$out = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
    $size = $img[0]; $data = $img[1]
    $w.Write([byte]($size % 256)); $w.Write([byte]($size % 256)); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$data.Length); $w.Write([uint32]$offset)
    $offset += $data.Length
}
foreach ($img in $images) { $w.Write($img[1]) }
$w.Flush()
$target = Join-Path (Split-Path $PSScriptRoot -Parent) 'src\app.ico'
[IO.File]::WriteAllBytes($target, $out.ToArray())
"written $target ($($out.Length) bytes, sizes: $($sizes -join ', '))"

if ($Preview) {
    # the icon at several sizes side by side, on light and dark, to judge it by eye
    $show = 256, 64, 48, 40, 32, 24, 16
    $width = 40; foreach ($x in $show) { $width += $x + 24 }
    $sheet = New-Object Drawing.Bitmap $width, 620
    $g = [Drawing.Graphics]::FromImage($sheet)
    $g.Clear([Drawing.Color]::FromArgb(255, 243, 243, 243))
    $g.FillRectangle((New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 32, 32, 32))), 0, 310, $width, 310)
    $x = 20
    foreach ($size in $show) {
        $bmp = New-IconBitmap $size
        $g.DrawImageUnscaled($bmp, $x, 20 + (256 - $size) / 2)
        $g.DrawImageUnscaled($bmp, $x, 330 + (256 - $size) / 2)
        $bmp.Dispose()
        $x += $size + 24
    }
    $g.Dispose()
    $sheet.Save($Preview, [Drawing.Imaging.ImageFormat]::Png)
    $sheet.Dispose()
    "preview $Preview"
}
