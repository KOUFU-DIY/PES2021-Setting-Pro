# Draws a picture of the planned self-drawn window, dark and light, to agree on the look before it is built.
# It uses the same drawing primitives (GDI+) the program will use, so what is shown can be built as shown.
#   powershell -ExecutionPolicy Bypass -File tools\make-ui-mockup.ps1 -Out doc\ui-mockup.png
param([string]$Out = (Join-Path (Split-Path $PSScriptRoot -Parent) 'doc\ui-mockup.png'))
Add-Type -AssemblyName System.Drawing

$scale = [single]1.5
$family = [Drawing.SystemFonts]::MessageBoxFont.FontFamily

$themes = @{
    dark  = @{ desk = '#0B0A10'; win = '#15131F'; card = '#1E1B2C'; line = '#2D2942'; text = '#ECEAF4'; sub = '#A29EB8'; mute = '#6F6B87'
               primary = '#2FE0A2'; onPrimary = '#062B20'; sel = '#2A2541'; liveBg = '#143A30'; liveText = '#62F0BF'; live = '#2FE0A2'
               btn = '#262238'; badge = '#2A2640'; badgeText = '#C3BFD8'; trackOff = '#3A3552'; knobOff = '#8E8AA6'; glyph = '#C9C6DA' }
    light = @{ desk = '#D5D6DE'; win = '#F4F4F8'; card = '#FFFFFF'; line = '#E2E1EC'; text = '#1B1830'; sub = '#5F5C74'; mute = '#9D9AB0'
               primary = '#2B1E6B'; onPrimary = '#FFFFFF'; sel = '#EEECF9'; liveBg = '#E1F8EE'; liveText = '#0A7A56'; live = '#12B886'
               btn = '#FFFFFF'; badge = '#EFEEF6'; badgeText = '#5F5C74'; trackOff = '#D3D1E0'; knobOff = '#FFFFFF'; glyph = '#3A3650' }
}

function Col([string]$hex) { [Drawing.ColorTranslator]::FromHtml($hex) }
function Px([single]$v) { [single]($v * $scale) }

function New-Round([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90); $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90); $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure(); return $p
}

function Draw-Window($g, [single]$ox, [single]$oy, $t) {
    $W = 560; $H = 468; $cap = 32
    function Fill($x, $y, $w, $h, $r, $hex) { $g.FillPath((New-Object Drawing.SolidBrush (Col $hex)), (New-Round ($ox + (Px $x)) ($oy + (Px $y)) (Px $w) (Px $h) (Px $r))) }
    function Stroke($x, $y, $w, $h, $r, $hex) { $g.DrawPath((New-Object Drawing.Pen (Col $hex), ([single]1)), (New-Round ($ox + (Px $x)) ($oy + (Px $y)) (Px $w) (Px $h) (Px $r))) }
    function Text($s, $x, $y, $w, $h, $hex, $align = 'Near', $bold = $false, $size = 9) {
        $style = [Drawing.FontStyle]::Regular; if ($bold) { $style = [Drawing.FontStyle]::Bold }
        $font = New-Object Drawing.Font $family, ([single]($size * $scale)), $style, ([Drawing.GraphicsUnit]::Point)
        $fmt = New-Object Drawing.StringFormat; $fmt.Alignment = $align; $fmt.LineAlignment = 'Center'; $fmt.FormatFlags = 'NoWrap'
        $g.DrawString($s, $font, (New-Object Drawing.SolidBrush (Col $hex)), (New-Object Drawing.RectangleF ($ox + (Px $x)), ($oy + (Px $y)), (Px $w), (Px $h)), $fmt)
        $font.Dispose()
    }
    function Dot($cx, $cy, $r, $hex, $hollow = $false) {
        $rect = New-Object Drawing.RectangleF ($ox + (Px ($cx - $r))), ($oy + (Px ($cy - $r))), (Px (2 * $r)), (Px (2 * $r))
        if ($hollow) { $g.DrawEllipse((New-Object Drawing.Pen (Col $hex), ([single](1.4 * $scale))), $rect) } else { $g.FillEllipse((New-Object Drawing.SolidBrush (Col $hex)), $rect) }
    }
    function Toggle($x, $y, $on) {
        if ($on) { Fill $x $y 36 20 10 $t.live; Dot ($x + 26) ($y + 10) 7 '#FFFFFF' }
        else { Fill $x $y 36 20 10 $t.trackOff; Dot ($x + 10) ($y + 10) 7 $t.knobOff }
    }
    function Chevron($cx, $cy, $up) {
        $pen = New-Object Drawing.Pen (Col $t.glyph), ([single](1.6 * $scale)); $pen.StartCap = 'Round'; $pen.EndCap = 'Round'; $pen.LineJoin = 'Round'
        $d = 5; $dy = 3; if (-not $up) { $dy = -3 }
        $pts = @((New-Object Drawing.PointF ($ox + (Px ($cx - $d))), ($oy + (Px ($cy + $dy)))), (New-Object Drawing.PointF ($ox + (Px $cx)), ($oy + (Px ($cy - $dy)))), (New-Object Drawing.PointF ($ox + (Px ($cx + $d))), ($oy + (Px ($cy + $dy)))))
        $g.DrawLines($pen, [Drawing.PointF[]]$pts)
    }

    # window and caption
    Fill 0 0 $W $H 8 $t.win
    $icon = New-Object Drawing.Icon (Join-Path (Split-Path $PSScriptRoot -Parent) 'src\app.ico'), 32, 32
    $g.DrawImage($icon.ToBitmap(), ($ox + (Px 10)), ($oy + (Px 8)), (Px 16), (Px 16))
    Text 'PES2021 Settings Pro' 34 0 300 $cap $t.text 'Near' $false 9
    $pen = New-Object Drawing.Pen (Col $t.sub), ([single]1.2)
    $g.DrawLine($pen, ($ox + (Px 476)), ($oy + (Px 16)), ($ox + (Px 486)), ($oy + (Px 16)))
    $g.DrawLine($pen, ($ox + (Px 526)), ($oy + (Px 11)), ($ox + (Px 536)), ($oy + (Px 21)))
    $g.DrawLine($pen, ($ox + (Px 536)), ($oy + (Px 11)), ($ox + (Px 526)), ($oy + (Px 21)))

    # the eight controllers
    Fill 12 ($cap + 8) 536 252 10 $t.card
    Stroke 12 ($cap + 8) 536 252 10 $t.line
    $rows = @(
        @{ name = '留空 · 键盘玩家'; state = ''; kind = 'keyboard' },
        @{ name = 'Xbox One #1'; state = '有输入'; kind = 'live' },
        @{ name = 'XBOX 360 #1'; state = '已连接'; kind = 'selected' },
        @{ name = 'XBOX 360 #2'; state = '已连接'; kind = 'on' },
        @{ name = 'Xbox One #2'; state = '已断开，位置保留'; kind = 'away' },
        @{ name = ''; state = '空'; kind = 'empty' },
        @{ name = ''; state = '空'; kind = 'empty' },
        @{ name = ''; state = '空'; kind = 'empty' })
    for ($i = 0; $i -lt 8; $i++) {
        $r = $rows[$i]; $y = $cap + 14 + $i * 30
        if ($r.kind -eq 'live') { Fill 18 $y 524 28 7 $t.liveBg }
        if ($r.kind -eq 'selected') { Fill 18 $y 524 28 7 $t.sel; Fill 18 ($y + 6) 3 16 1.5 $t.primary }
        $badge = $t.badge; $badgeText = $t.badgeText; $name = $t.text; $state = $t.sub
        if ($r.kind -eq 'live') { $badge = $t.live; $badgeText = '#062B20'; $name = $t.liveText; $state = $t.liveText }
        if ($r.kind -in 'empty', 'keyboard') { $name = $t.mute; $state = $t.mute }
        if ($r.kind -eq 'away') { $name = $t.sub; $state = $t.mute }
        if ($r.kind -in 'empty', 'keyboard', 'away') { Stroke 28 ($y + 3) 22 22 6 $t.line; Text ([string]($i + 1)) 28 ($y + 3) 22 22 $t.mute 'Center' $false 8.5 }
        else { Fill 28 ($y + 3) 22 22 6 $badge; Text ([string]($i + 1)) 28 ($y + 3) 22 22 $badgeText 'Center' $true 8.5 }
        Text $r.name 62 $y 300 28 $name
        if ($r.kind -eq 'live') { Dot 398 ($y + 14) 4 $t.live }
        if ($r.kind -in 'on', 'selected') { Dot 398 ($y + 14) 4 $t.sub }
        if ($r.kind -eq 'away') { Dot 398 ($y + 14) 3.6 $t.mute $true }
        Text $r.state 410 $y 130 28 $state
    }

    # actions
    $y = $cap + 272
    Fill 12 $y 150 34 8 $t.primary
    Text '更新所有手柄' 12 $y 150 34 $t.onPrimary 'Center' $true
    foreach ($bx in 170, 210) { Fill $bx $y 34 34 8 $t.btn; Stroke $bx $y 34 34 8 $t.line }
    Chevron 187 ($y + 17) $true
    Chevron 227 ($y + 17) $false

    # options
    $y = $cap + 320
    Toggle 12 $y $true;  Text '插入手柄时自动更新' 56 ($y - 4) 180 28 $t.text
    Toggle 262 $y $true; Text '1 号控制器留空（键盘玩家占位）' 306 ($y - 4) 240 28 $t.text

    # the game
    $y = $cap + 356
    Fill 12 $y 536 50 10 $t.card
    Stroke 12 $y 536 50 10 $t.line
    Dot 32 ($y + 25) 5 $t.live
    Text '游戏运行中' 46 $y 90 50 $t.text 'Near' $true
    Text '已同步' 122 $y 120 50 $t.sub
    Fill 330 ($y + 8) 72 34 8 $t.btn; Stroke 330 ($y + 8) 72 34 8 $t.line
    Text '应用' 330 ($y + 8) 72 34 $t.text 'Center'
    Toggle 418 ($y + 15) $true
    Text '自动应用' 462 $y 80 50 $t.text

    Text '已安排 3 个手柄（1 号控制器留空）。' 14 ($cap + 412) 520 24 $t.sub
}

$winW = Px 560; $winH = Px 468; $pad = Px 28
$bmp = New-Object Drawing.Bitmap ([int](2 * $winW + 4 * $pad)), ([int]($winH + 2 * $pad))
$g = [Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'; $g.TextRenderingHint = 'ClearTypeGridFit'
$half = $winW + 2 * $pad
$g.FillRectangle((New-Object Drawing.SolidBrush (Col $themes.dark.desk)), 0, 0, $half, $bmp.Height)
$g.FillRectangle((New-Object Drawing.SolidBrush (Col $themes.light.desk)), $half, 0, $half, $bmp.Height)
Draw-Window $g $pad $pad $themes.dark
Draw-Window $g ($half + $pad) $pad $themes.light
$g.Dispose()
$bmp.Save($Out, [Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
"saved $Out"
