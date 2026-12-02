param([string]$Src = "$PSScriptRoot\..\data\branding\source", [string]$Out = "$PSScriptRoot\..\data\branding")
# The program's icon (icon.png, icon_small.png) and splash art (splash.png) from the user's images in data/branding/source
# (icon_source.webp, splash_reference.webp). Run it when they change, then "tlender_tests branding data/branding" (icon.ico)
# and build. The webp files are decoded by Windows' imaging (WIC, through WPF).
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore
$work = Join-Path ([IO.Path]::GetTempPath()) ("tlender_branding_" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
function ToPng($in, $out) {
    $fs = [IO.File]::OpenRead($in)
    try {
        $dec = [Windows.Media.Imaging.BitmapDecoder]::Create($fs, 'PreservePixelFormat', 'OnLoad')
        $enc = New-Object Windows.Media.Imaging.PngBitmapEncoder
        $enc.Frames.Add($dec.Frames[0])
        $os = [IO.File]::Create($out); try { $enc.Save($os) } finally { $os.Close() }
    } finally { $fs.Close() }
}
ToPng "$Src\icon_source.webp" "$work\icon_source.png"
ToPng "$Src\splash_reference.webp" "$work\splash_reference.png"
$Src = $work
Add-Type -AssemblyName System.Drawing
function RoundRect($x, $y, $w, $h, $r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $p.AddArc($x, $y, 2 * $r, 2 * $r, 180, 90); $p.AddArc($x + $w - 2 * $r, $y, 2 * $r, 2 * $r, 270, 90)
    $p.AddArc($x + $w - 2 * $r, $y + $h - 2 * $r, 2 * $r, 2 * $r, 0, 90); $p.AddArc($x, $y + $h - 2 * $r, 2 * $r, 2 * $r, 90, 90)
    $p.CloseFigure(); $p
}
function HQ($g) { $g.SmoothingMode = 'AntiAlias'; $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'; $g.CompositingQuality = 'HighQuality' }
$icon = [Drawing.Image]::FromFile("$Src\icon_source.png")

# icon.png (512): the rounded square of the source, transparent around it
$n = 512; $b = New-Object Drawing.Bitmap $n, $n; $g = [Drawing.Graphics]::FromImage($b); HQ $g; $g.Clear([Drawing.Color]::Transparent)
$crop = New-Object Drawing.Rectangle 112, 102, 1030, 1030
$tmp = New-Object Drawing.Bitmap $n, $n; $tg = [Drawing.Graphics]::FromImage($tmp); HQ $tg
$tg.DrawImage($icon, (New-Object Drawing.Rectangle 0, 0, $n, $n), $crop, [Drawing.GraphicsUnit]::Pixel); $tg.Dispose()
$brush = New-Object Drawing.TextureBrush $tmp
$g.FillPath($brush, (RoundRect 2 2 ($n - 4) ($n - 4) 96)); $g.Dispose(); $b.Save("$Out\icon.png", [Drawing.Imaging.ImageFormat]::Png)

# icon_small.png (256): only the "T" with its ring (16 to 48 px read better without the name)
$n = 256; $b = New-Object Drawing.Bitmap $n, $n; $g = [Drawing.Graphics]::FromImage($b); HQ $g; $g.Clear([Drawing.Color]::Transparent)
$g.FillPath((New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(255, 6, 7, 10))), (RoundRect 1 1 ($n - 2) ($n - 2) 48))
$t = New-Object Drawing.Rectangle 296, 296, 694, 520 # the T and the ring
$w = $n - 28; $h = [int]($w * $t.Height / $t.Width); $y0 = [int](($n - $h) / 2)
$g.DrawImage($icon, (New-Object Drawing.Rectangle 14, $y0, $w, $h), $t, [Drawing.GraphicsUnit]::Pixel)
$g.Dispose(); $b.Save("$Out\icon_small.png", [Drawing.Imaging.ImageFormat]::Png)

# splash.png: the reference with its texts and other products' marks taken out (the program draws its own texts)
$ref = [Drawing.Image]::FromFile("$Src\splash_reference.png")
$s = New-Object Drawing.Bitmap 1536, 1024; $g = [Drawing.Graphics]::FromImage($s); HQ $g
$g.DrawImage($ref, 0, 0, 1536, 1024)
function Hide($x, $y, $w, $h, $a) { # a dark patch with a soft edge
    for ($k = 6; $k -ge 0; $k--) {
        $e = $k * 6; $alpha = $(if ($k -eq 0) { $a } else { 38 })
        $br = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb([Math]::Min(255, $alpha), 6, 9, 15))
        $g.FillPath($br, (RoundRect ($x - $e) ($y - $e) ($w + 2 * $e) ($h + 2 * $e) ([Math]::Max(4, 10 + $e))))
    }
}
Hide 30 18 300 56 255       # version and subtitle (top left)
Hide 1236 28 268 58 255     # the tagline (top right)
Hide 48 388 228 64 255      # real-time label and another engine's logo
Hide 48 692 258 56 255      # camera tracking label
Hide 1242 242 162 66 255    # animation label
Hide 1262 398 248 56 255    # simulations label (other products' names)
Hide 1312 532 172 52 255    # integration label (another product)
Hide 1058 686 426 108 255   # the box with other renderers' and NVIDIA's logos
Hide 506 664 520 38 255     # create / animate / render / explore (drawn translated)
# the bottom strip: the areas' icons, the progress bar and the tagline are drawn by the program
$rect = New-Object Drawing.Rectangle 0, 816, 1536, 208
$grad = New-Object Drawing.Drawing2D.LinearGradientBrush $rect, ([Drawing.Color]::FromArgb(255, 10, 14, 22)), ([Drawing.Color]::FromArgb(255, 5, 7, 12)), 90
$g.FillRectangle($grad, $rect)
$g.Dispose(); $s.Save("$Out\splash.png", [Drawing.Imaging.ImageFormat]::Png)
"ok"
$icon.Dispose(); $ref.Dispose()
Remove-Item -Recurse -Force $work
