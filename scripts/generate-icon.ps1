# Generates a clean multi-size PNG-encoded .ico file for PureGlass using built-in Windows .NET Drawing
param(
    [string]$OutPath = "$PSScriptRoot\..\resources\pureglass.ico"
)

Add-Type -AssemblyName System.Drawing

function New-IconPngBytes([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)

    $pad = [float]($size * 0.08)
    $box = [float]($size - 2 * $pad)
    $rad = [float]($size * 0.22)

    # Rounded dark slate square
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $rad * 2.0
    $path.AddArc($pad, $pad, $d, $d, 180, 90)
    $path.AddArc($pad + $box - $d, $pad, $d, $d, 270, 90)
    $path.AddArc($pad + $box - $d, $pad + $box - $d, $d, $d, 0, 90)
    $path.AddArc($pad, $pad + $box - $d, $d, $d, 90, 90)
    $path.CloseFigure()

    $p1 = New-Object System.Drawing.PointF($pad, $pad)
    $p2 = New-Object System.Drawing.PointF(($pad + $box), ($pad + $box))
    $c1 = [System.Drawing.Color]::FromArgb(255, 29, 41, 52)
    $c2 = [System.Drawing.Color]::FromArgb(255, 16, 22, 28)
    $grad = New-Object System.Drawing.Drawing2D.LinearGradientBrush($p1, $p2, $c1, $c2)
    $g.FillPath($grad, $path)

    $borderPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(255, 76, 194, 255), [float][Math]::Max(1.2, $size * 0.045))
    $g.DrawPath($borderPen, $path)

    # Sun circle
    $sunBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 76, 194, 255))
    $sunR = [float]($size * 0.085)
    $g.FillEllipse($sunBrush, [float]($size * 0.26), [float]($size * 0.26), [float]($sunR * 2), [float]($sunR * 2))

    # Minimal mountain peaks
    $peak1 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(230, 225, 236, 245))
    [System.Drawing.PointF[]]$pts1 = @(
        (New-Object System.Drawing.PointF([float]($size * 0.19), [float]($size * 0.74))),
        (New-Object System.Drawing.PointF([float]($size * 0.44), [float]($size * 0.44))),
        (New-Object System.Drawing.PointF([float]($size * 0.68), [float]($size * 0.74)))
    )
    $g.FillPolygon($peak1, $pts1)

    $peak2 = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(220, 76, 194, 255))
    [System.Drawing.PointF[]]$pts2 = @(
        (New-Object System.Drawing.PointF([float]($size * 0.48), [float]($size * 0.74))),
        (New-Object System.Drawing.PointF([float]($size * 0.67), [float]($size * 0.50))),
        (New-Object System.Drawing.PointF([float]($size * 0.82), [float]($size * 0.74)))
    )
    $g.FillPolygon($peak2, $pts2)

    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bytes = $ms.ToArray()

    $peak2.Dispose(); $peak1.Dispose(); $sunBrush.Dispose(); $borderPen.Dispose()
    $grad.Dispose(); $path.Dispose(); $g.Dispose(); $bmp.Dispose(); $ms.Dispose()
    return ,$bytes
}

$sizes = @(16, 32, 48, 256)
$images = @()
foreach ($sz in $sizes) {
    $images += ,@($sz, (New-IconPngBytes $sz))
}

$outMs = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($outMs)

# ICONDIR header
$bw.Write([UInt16]0)
$bw.Write([UInt16]1)
$bw.Write([UInt16]$images.Count)

$offset = 6 + 16 * $images.Count
foreach ($entry in $images) {
    $sz = $entry[0]
    $data = $entry[1]
    $bw.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $bw.Write([byte]($(if ($sz -ge 256) { 0 } else { $sz })))
    $bw.Write([byte]0)
    $bw.Write([byte]0)
    $bw.Write([UInt16]1)
    $bw.Write([UInt16]32)
    $bw.Write([UInt32]$data.Length)
    $bw.Write([UInt32]$offset)
    $offset += $data.Length
}

foreach ($entry in $images) {
    $bw.Write([byte[]]$entry[1])
}

[System.IO.File]::WriteAllBytes($OutPath, $outMs.ToArray())
$bw.Dispose(); $outMs.Dispose()
Write-Output "Generated icon: $OutPath ($((Get-Item $OutPath).Length) bytes)"
