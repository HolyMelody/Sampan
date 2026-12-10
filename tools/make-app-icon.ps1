# Builds resources/app-lite.ico: one rounded-square search mark, drawn at each
# size Windows asks for (16..256). Bytes go through temp files rather than the
# pipeline: a byte[] returned from a function arrives unrolled, which silently
# produced a 159-byte "icon" the first time.
param(
    [string]$Ico = (Join-Path $PSScriptRoot '..\resources\app-lite.ico'),
    [string]$Preview = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function New-Mark([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap ($size), ($size), ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $inset = [single][math]::Max(0.5, $size * 0.028)
    $rect = New-Object System.Drawing.RectangleF ($inset), ($inset), ([single]($size - 2 * $inset)), ([single]($size - 2 * $inset))
    $r = [single]($size * 0.235)
    $d = [single](2 * $r)
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $path.AddArc($rect.X, $rect.Y, $d, $d, 180, 90)
    $path.AddArc(($rect.Right - $d), $rect.Y, $d, $d, 270, 90)
    $path.AddArc(($rect.Right - $d), ($rect.Bottom - $d), $d, $d, 0, 90)
    $path.AddArc($rect.X, ($rect.Bottom - $d), $d, $d, 90, 90)
    $path.CloseFigure()

    $c1 = [System.Drawing.Color]::FromArgb(255, 96, 156, 255)
    $c2 = [System.Drawing.Color]::FromArgb(255, 40, 86, 214)
    $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, $c1, $c2, ([single]60)
    $g.FillPath($brush, $path)
    $brush.Dispose()

    $gloss = New-Object System.Drawing.RectangleF $rect.X, $rect.Y, $rect.Width, ([single]($rect.Height * 0.52))
    $gt = [System.Drawing.Color]::FromArgb(64, 255, 255, 255)
    $gb2 = [System.Drawing.Color]::FromArgb(0, 255, 255, 255)
    $gb = New-Object System.Drawing.Drawing2D.LinearGradientBrush $gloss, $gt, $gb2, ([single]90)
    $old = $g.Clip
    $g.SetClip($path)
    $g.FillRectangle($gb, $gloss)
    $g.Clip = $old
    $gb.Dispose()

    $stroke = [single][math]::Max(1.7, $size * 0.102)
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), $stroke
    $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $cx = [single]($size * 0.443)
    $cy = [single]($size * 0.428)
    $rad = [single]($size * 0.218)
    $g.DrawEllipse($pen, ($cx - $rad), ($cy - $rad), ([single](2 * $rad)), ([single](2 * $rad)))
    $a = [math]::PI / 4.0
    $fx = [single]($cx + [math]::Cos($a) * $rad)
    $fy = [single]($cy + [math]::Sin($a) * $rad)
    $g.DrawLine($pen, $fx, $fy, ([single]($size * 0.775)), ([single]($size * 0.775)))
    $pen.Dispose()
    $g.Dispose()
    $path.Dispose()
    return $bmp
}

# DIB (header + BGRA rows bottom-up + AND mask) for the small sizes; PNG for
# 128 and 256, where the DIB would be 100 KB of nothing.
function Write-Entry($bmp, [string]$file, [bool]$png) {
    $fs = [System.IO.File]::Open($file, [System.IO.FileMode]::Create)
    if ($png) {
        $bmp.Save($fs, [System.Drawing.Imaging.ImageFormat]::Png)
        $fs.Dispose()
        return
    }
    $bw = New-Object System.IO.BinaryWriter $fs
    $w = $bmp.Width
    $h = $bmp.Height
    $maskRow = [int]([math]::Ceiling($w / 32.0) * 4)
    $bw.Write([int]40); $bw.Write([int]$w); $bw.Write([int]($h * 2))
    $bw.Write([int16]1); $bw.Write([int16]32); $bw.Write([int]0)
    $bw.Write([int]($w * $h * 4 + $maskRow * $h))
    $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0); $bw.Write([int]0)
    $row = New-Object byte[] ($w * 4)
    for ($y = $h - 1; $y -ge 0; $y--) {
        for ($x = 0; $x -lt $w; $x++) {
            $c = $bmp.GetPixel($x, $y)
            $row[$x * 4] = $c.B; $row[$x * 4 + 1] = $c.G; $row[$x * 4 + 2] = $c.R; $row[$x * 4 + 3] = $c.A
        }
        $bw.Write($row)
    }
    $bw.Write((New-Object byte[] ($maskRow * $h)))
    $bw.Flush()
    $fs.Dispose()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$parts = @()
foreach ($s in $sizes) {
    $bmp = New-Mark $s
    $file = Join-Path $env:TEMP "wmapp-$s.bin"
    Write-Entry $bmp $file ($s -ge 128)
    if ($s -eq 256 -and $Preview) { $bmp.Save($Preview, [System.Drawing.Imaging.ImageFormat]::Png) }
    $bmp.Dispose()
    $parts += [pscustomobject]@{ Size = $s; Path = $file; Len = (Get-Item $file).Length }
}

$out = [System.IO.File]::Open($Ico, [System.IO.FileMode]::Create)
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([int16]0); $bw.Write([int16]1); $bw.Write([int16]$parts.Count)
$offset = 6 + 16 * $parts.Count
foreach ($p in $parts) {
    $dim = if ($p.Size -ge 256) { 0 } else { $p.Size }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([int16]1); $bw.Write([int16]32)
    $bw.Write([int]$p.Len); $bw.Write([int]$offset)
    $offset += $p.Len
}
$bw.Flush()
foreach ($p in $parts) {
    $in = [System.IO.File]::OpenRead($p.Path)
    $in.CopyTo($out)
    $in.Dispose()
}
$out.Dispose()

"sizes: $($sizes -join ', ')"
"ico: $Ico  $((Get-Item $Ico).Length) bytes"



