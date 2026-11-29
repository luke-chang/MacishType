# Generate the TSF profile icon: a rounded outlined tile filled with translucent
# white, carrying the black MT mark of the brand icon -- an M with a bar across
# its cap line, overhanging to the right.
#
# The translucent fill is what lets one asset serve both themes: over the light
# flyout it reads as near-white, over the dark one as light gray, and the black
# glyph keeps its contrast either way. A profile icon cannot adapt to the theme
# -- TSF only takes a static file plus index, stored under HKLM.
#
# Usage:
#   .\GenerateProfileIcon.ps1                 # writes MacishTypeTip\Resources\ProfileIcon.ico
#   .\GenerateProfileIcon.ps1 -Preview out.png

param(
    [string]$Output,
    # Optional light/dark size-ladder sheet for eyeballing a parameter change.
    [string]$Preview,
    [string]$FontFamily = "Microsoft JhengHei UI",
    [string]$FontStyle = "Regular",
    # M's height as a fraction of the canvas.
    [double]$InkScale = 0.70,
    # The bar's left end, as a fraction of M's width from M's left edge.
    # Extending leftward is free: only the right overhang limits M's size.
    [double]$BarLeftAt = 0.65,
    # How far the bar passes M's right edge, as a fraction of M's width.
    [double]$BarOverhang = 0.18,
    # The bar's thickness, relative to the measured width of M's right leg.
    [double]$BarThickness = 1.0,
    # Corner radius as a fraction of the canvas. 3.5/16 is the ratio the macOS
    # badge (GenerateIcon.swift) and the app icon's body both use.
    [double]$CornerFraction = 0.21875,
    # Border width is canvas / this. 24 keeps 16-32px at a single pixel.
    [double]$StrokeDivisor = 24,
    # Clearance between border and glyph, as a fraction of the canvas.
    [double]$Gap = 0.04,
    # Sizes below this are rendered oversized and reduced, then contrast-curved.
    # Antialiasing spreads a one-pixel stroke over two gray pixels, and
    # GraphicsPath filling does no hinting, so small sizes come out smeared;
    # the curve gives the strokes a solid core back. Larger sizes have pixels to
    # spare and only look harsh when curved.
    [int]$SharpenBelow = 32,
    [int]$Supersample = 4,
    [double]$Sharpen = 3.0,
    # The curve's pivot. Grays below it go darker, above it lighter, so lowering
    # this thins the strokes and raising it fattens them. Below 0.4 the thinner
    # parts of M start dropping out at 16px.
    [double]$SharpenPivot = 0.42,
    # 191 is 75% white: near-white on the light flyout, light gray on the dark one.
    [int]$FillAlpha = 191,
    [int]$BorderAlpha = 128,
    # The glyph's gray level, and the floor the sharpening curve clamps to.
    # Pure black reads heavier than the stroke weight suggests, because the
    # curve turns soft gray edges into solid black cores; the floor is what
    # keeps the curve from undoing this.
    [int]$GlyphLevel = 40
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

$windowsRoot = Split-Path $PSScriptRoot -Parent
if (-not $Output) {
    $Output = Join-Path $windowsRoot "MacishTypeTip\Resources\ProfileIcon.ico"
}

# The ladder every built-in IME ships, minus the 8bpp half that only mattered
# before Vista.
$sizes = @(16, 20, 24, 32, 40, 48)

# M's right leg, probed along a scanline below the vertex. The bar matches this
# thickness, so the mark keeps one stroke weight throughout.
function Get-RightLeg($path, $bounds) {
    $y = $bounds.Top + $bounds.Height * 0.55
    $step = $bounds.Width / 2000.0
    $rightEdge = $null
    for ($x = $bounds.Right - $step; $x -gt $bounds.Left; $x -= $step) {
        if ($path.IsVisible([single]$x, [single]$y)) {
            if ($null -eq $rightEdge) { $rightEdge = $x }
        } elseif ($null -ne $rightEdge) {
            $leftEdge = $x + $step
            return @{ Left = $leftEdge; Right = $rightEdge; Width = ($rightEdge - $leftEdge) }
        }
    }
    return @{ Left = $bounds.Right; Right = $bounds.Right; Width = ($bounds.Width * 0.11) }
}

function New-MarkPath([single]$emSize) {
    $family = New-Object System.Drawing.FontFamily $FontFamily
    $style = [int][System.Drawing.FontStyle]::$FontStyle
    $format = [System.Drawing.StringFormat]::GenericTypographic

    $letterM = New-Object System.Drawing.Drawing2D.GraphicsPath
    $letterM.AddString("M", $family, $style, $emSize, [System.Drawing.PointF]::new(0, 0), $format)
    $boundsM = $letterM.GetBounds()
    $leg = Get-RightLeg $letterM $boundsM

    # T is reduced to its bar. Drawing a rectangle instead of the glyph keeps the
    # right leg exactly as wide as the left one -- a real T's stem lands beside
    # the leg and the two read as one thick stroke -- and frees the bar's length
    # from the font's symmetric T.
    $barLeft = $boundsM.Left + $boundsM.Width * $BarLeftAt
    $barRight = $boundsM.Right + $boundsM.Width * $BarOverhang
    $bar = [System.Drawing.RectangleF]::new(
        $barLeft, $boundsM.Top, ($barRight - $barLeft), ($leg.Width * $BarThickness))

    # Winding fill makes the overlap solid, so bar and M read as one glyph.
    $combined = New-Object System.Drawing.Drawing2D.GraphicsPath
    $combined.FillMode = [System.Drawing.Drawing2D.FillMode]::Winding
    $combined.AddPath($letterM, $false)
    $combined.AddRectangle($bar)

    $letterM.Dispose()
    $family.Dispose()
    # M's box travels with the path: the caller centers on M alone and lets the
    # bar overhang.
    return @{ Path = $combined; BoundsM = $boundsM }
}

function New-RoundedRect([single]$left, [single]$top, [single]$side, [single]$radius) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    # Past half the side the corner arcs would overlap and the outline breaks.
    if ($radius -gt $side / 2) { $radius = $side / 2 }
    $diameter = $radius * 2
    $path.AddArc($left, $top, $diameter, $diameter, 180, 90)
    $path.AddArc(($left + $side - $diameter), $top, $diameter, $diameter, 270, 90)
    $path.AddArc(($left + $side - $diameter), ($top + $side - $diameter), $diameter, $diameter, 0, 90)
    $path.AddArc($left, ($top + $side - $diameter), $diameter, $diameter, 90, 90)
    $path.CloseFigure()
    return $path
}

function New-Frame([int]$size) {
    $frame = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($frame)
    $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    # Coordinates address pixel corners, not pixel centers. Without this a
    # one-pixel border straddles two columns on the top and left, which reads as
    # a heavier edge there than on the bottom and right.
    $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
    $graphics.Clear([System.Drawing.Color]::Transparent)

    $stroke = [Math]::Max(1.0, [Math]::Round($size / $StrokeDivisor))
    $inset = $stroke / 2.0
    $side = $size - $inset * 2
    $tile = New-RoundedRect $inset $inset $side ($size * $CornerFraction)

    $fill = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb($FillAlpha, 255, 255, 255))
    $graphics.FillPath($fill, $tile)
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb($BorderAlpha, 0, 0, 0)), $stroke
    $graphics.DrawPath($pen, $tile)
    $fill.Dispose()
    $pen.Dispose()
    $tile.Dispose()

    # Build the mark large, size it by M's height, then center M. The bar's
    # overhang only constrains the scale when it would reach the border.
    $mark = New-MarkPath 100
    $glyph = $mark.Path
    $boundsM = $mark.BoundsM
    $union = $glyph.GetBounds()
    if ($boundsM.Height -gt 0) {
        $center = $size / 2.0
        $room = $center - ($inset + $stroke + $size * $Gap)
        $centerM = @{
            X = $boundsM.Left + $boundsM.Width / 2
            Y = $boundsM.Top + $boundsM.Height / 2
        }
        $scale = ($size * $InkScale) / $boundsM.Height
        $reaches = @(($centerM.X - $union.Left), ($union.Right - $centerM.X),
                     ($centerM.Y - $union.Top), ($union.Bottom - $centerM.Y))
        foreach ($reach in $reaches) {
            if ($reach -gt 0) { $scale = [Math]::Min($scale, $room / $reach) }
        }

        $resize = New-Object System.Drawing.Drawing2D.Matrix
        $resize.Scale([single]$scale, [single]$scale)
        $glyph.Transform($resize)
        $recenter = New-Object System.Drawing.Drawing2D.Matrix
        $recenter.Translate([single]($center - $centerM.X * $scale),
                            [single]($center - $centerM.Y * $scale))
        $glyph.Transform($recenter)
        $ink = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, $GlyphLevel, $GlyphLevel, $GlyphLevel))
        $graphics.FillPath($ink, $glyph)
        $ink.Dispose()
    }
    $glyph.Dispose()
    $graphics.Dispose()
    return $frame
}

function Get-Reduced($source, [int]$size) {
    $target = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $graphics = [System.Drawing.Graphics]::FromImage($target)
    $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $graphics.DrawImage($source, (New-Object System.Drawing.Rectangle 0, 0, $size, $size))
    $graphics.Dispose()
    return $target
}

# Push mid grays toward black or white. Alpha is left alone so the tile keeps
# its translucency and its antialiased corners.
function Get-Contrasted($source, [double]$strength) {
    $result = New-Object System.Drawing.Bitmap $source.Width, $source.Height, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    for ($y = 0; $y -lt $source.Height; $y++) {
        for ($x = 0; $x -lt $source.Width; $x++) {
            $pixel = $source.GetPixel($x, $y)
            $luma = (0.299 * $pixel.R + 0.587 * $pixel.G + 0.114 * $pixel.B) / 255.0
            $curved = 0.5 + ($luma - $SharpenPivot) * $strength
            $floor = $GlyphLevel / 255.0
            if ($curved -lt $floor) { $curved = $floor }
            if ($curved -gt 1) { $curved = 1 }
            $value = [int][Math]::Round($curved * 255)
            $result.SetPixel($x, $y, [System.Drawing.Color]::FromArgb($pixel.A, $value, $value, $value))
        }
    }
    return $result
}

function New-Icon([int]$size) {
    if ($size -ge $SharpenBelow) { return New-Frame $size }
    $oversized = New-Frame ($size * $Supersample)
    $reduced = Get-Reduced $oversized $size
    $sharpened = Get-Contrasted $reduced $Sharpen
    $oversized.Dispose()
    $reduced.Dispose()
    return $sharpened
}

# ICONDIR + one ICONDIRENTRY per image + BITMAPINFOHEADER, BGRA rows bottom-up,
# and an all-zero AND mask (the alpha channel carries transparency).
function Write-Ico($frames, [string]$path) {
    $header = New-Object System.Collections.Generic.List[byte]
    $header.AddRange([byte[]][BitConverter]::GetBytes([uint16]0))
    $header.AddRange([byte[]][BitConverter]::GetBytes([uint16]1))
    $header.AddRange([byte[]][BitConverter]::GetBytes([uint16]$frames.Count))

    $images = @()
    foreach ($frame in $frames) {
        $width = $frame.Width
        $height = $frame.Height
        $dib = New-Object System.Collections.Generic.List[byte]
        $dib.AddRange([byte[]][BitConverter]::GetBytes([uint32]40))
        $dib.AddRange([byte[]][BitConverter]::GetBytes([int32]$width))
        $dib.AddRange([byte[]][BitConverter]::GetBytes([int32]($height * 2)))
        $dib.AddRange([byte[]][BitConverter]::GetBytes([uint16]1))
        $dib.AddRange([byte[]][BitConverter]::GetBytes([uint16]32))
        $dib.AddRange([byte[]](New-Object byte[] 24))
        for ($y = $height - 1; $y -ge 0; $y--) {
            for ($x = 0; $x -lt $width; $x++) {
                $pixel = $frame.GetPixel($x, $y)
                $dib.Add($pixel.B)
                $dib.Add($pixel.G)
                $dib.Add($pixel.R)
                $dib.Add($pixel.A)
            }
        }
        $maskStride = [int]([Math]::Floor(($width + 31) / 32) * 4)
        $dib.AddRange([byte[]](New-Object byte[] ($maskStride * $height)))
        $images += ,$dib.ToArray()
    }

    $offset = 6 + $frames.Count * 16
    for ($i = 0; $i -lt $frames.Count; $i++) {
        $header.Add([byte]($frames[$i].Width % 256))
        $header.Add([byte]($frames[$i].Height % 256))
        $header.Add([byte]0)
        $header.Add([byte]0)
        $header.AddRange([byte[]][BitConverter]::GetBytes([uint16]1))
        $header.AddRange([byte[]][BitConverter]::GetBytes([uint16]32))
        $header.AddRange([byte[]][BitConverter]::GetBytes([uint32]$images[$i].Length))
        $header.AddRange([byte[]][BitConverter]::GetBytes([uint32]$offset))
        $offset += $images[$i].Length
    }
    foreach ($image in $images) { $header.AddRange($image) }

    $directory = Split-Path $path -Parent
    if (-not (Test-Path $directory)) { New-Item -ItemType Directory -Force $directory | Out-Null }
    [System.IO.File]::WriteAllBytes($path, $header.ToArray())
}

# The ladder over both flyout colors, so a parameter change can be judged
# against the themes it has to survive.
function Write-Preview($frames, [string]$path) {
    $scale = 5
    $pad = 12
    $bandHeight = ($sizes | Measure-Object -Maximum).Maximum * $scale + $pad + 6
    $totalWidth = $pad
    foreach ($size in $sizes) { $totalWidth += $size * $scale + $pad }

    $sheet = New-Object System.Drawing.Bitmap $totalWidth, ($bandHeight * 2)
    $graphics = [System.Drawing.Graphics]::FromImage($sheet)
    $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
    $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
    $bands = @(
        @{ Color = [System.Drawing.Color]::FromArgb(255, 243, 243, 243); Top = 0 },
        @{ Color = [System.Drawing.Color]::FromArgb(255, 44, 44, 44); Top = $bandHeight }
    )
    foreach ($band in $bands) {
        $brush = New-Object System.Drawing.SolidBrush $band.Color
        $graphics.FillRectangle($brush, 0, $band.Top, $totalWidth, $bandHeight)
        $brush.Dispose()
        $left = $pad
        for ($i = 0; $i -lt $sizes.Count; $i++) {
            $size = $sizes[$i]
            $top = $band.Top + [int](($bandHeight - $size * $scale) / 2)
            $graphics.DrawImage($frames[$i], $left, $top, ($size * $scale), ($size * $scale))
            $left += $size * $scale + $pad
        }
    }
    $graphics.Dispose()
    $sheet.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $sheet.Dispose()
}

$frames = @()
foreach ($size in $sizes) { $frames += New-Icon $size }

Write-Ico $frames $Output
Write-Output ("wrote {0} ({1} images, {2} bytes)" -f $Output, $frames.Count, (Get-Item $Output).Length)
if ($Preview) {
    Write-Preview $frames $Preview
    Write-Output "wrote $Preview"
}
foreach ($frame in $frames) { $frame.Dispose() }
