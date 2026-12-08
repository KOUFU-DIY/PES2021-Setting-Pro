# Draws the program icon and writes app.ico (next to this script) with the usual sizes: a white gamepad on
# an indigo tile with a mint "+" badge - "add a pad". The small sizes leave the badge out.
# Run it again after changing the drawing; the next build picks the file up.
#   powershell -ExecutionPolicy Bypass -File make-icon.ps1 [-Preview <png>]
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

function New-IconBitmap([int]$size) {
    $bmp = New-Object Drawing.Bitmap $size, $size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([Drawing.Color]::Transparent)
    $s = [single]$size

    $indigo = [Drawing.Color]::FromArgb(255, 29, 17, 72)
    $violet = [Drawing.Color]::FromArgb(255, 74, 52, 168)
    $mint = [Drawing.Color]::FromArgb(255, 40, 232, 166)

    $tile = New-RoundRect ([single]($s * 0.02)) ([single]($s * 0.02)) ([single]($s * 0.96)) ([single]($s * 0.96)) ([single]($s * 0.18))
    $grad = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.PointF 0, 0), (New-Object Drawing.PointF $s, $s), $violet, $indigo
    $g.FillPath($grad, $tile)

    $withBadge = $size -ge 32
    $white = [Drawing.Brushes]::White
    $ink = New-Object Drawing.SolidBrush $indigo

    # gamepad, drawn in a unit square and placed by a transform
    $k = [single]0.98; $px = [single]0.50; $py = [single]0.52
    if ($withBadge) { $k = [single]0.90; $px = [single]0.47; $py = [single]0.60 }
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

    if ($withBadge) {
        # the "+" badge in the upper right corner, with a dark ring that sets it off from the pad
        $bx = [single]($s * 0.75); $by = [single]($s * 0.26); $br = [single]($s * 0.175)
        $ring = [single]($br + $s * 0.035)
        $g.FillEllipse($ink, $bx - $ring, $by - $ring, 2 * $ring, 2 * $ring)
        $g.FillEllipse((New-Object Drawing.SolidBrush $mint), $bx - $br, $by - $br, 2 * $br, 2 * $br)
        $arm = [single]($br * 0.58); $thick = [single]([Math]::Max(1.0, $br * 0.17))
        $g.FillRectangle($ink, $bx - $arm, $by - $thick, 2 * $arm, 2 * $thick)
        $g.FillRectangle($ink, $bx - $thick, $by - $arm, 2 * $thick, 2 * $arm)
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
$target = Join-Path $PSScriptRoot 'app.ico'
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
