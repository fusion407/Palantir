# Draws Palantir's icon (a glowing seeing-stone orb) at each Windows icon size and packs
# them into resources/palantir.ico (PNG entries), plus resources/palantir.png (256 px).
# Run from the repository root:  powershell -ExecutionPolicy Bypass -File tools\make_icon.ps1
param([string]$OutDir = "resources")
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force $OutDir | Out-Null

function New-OrbBitmap([int]$size) {
  $bm = New-Object Drawing.Bitmap $size, $size, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [Drawing.Graphics]::FromImage($bm)
  $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g.Clear([Drawing.Color]::Transparent)
  $s = [single]$size
  $m = [Math]::Max(0.5, $s * 0.04)            # margin
  $d = $s - 2 * $m                             # orb diameter
  $orb = New-Object Drawing.RectangleF $m, $m, $d, $d

  # Glass sphere: deep blue edge to a lit centre, light coming from the top left.
  $path = New-Object Drawing.Drawing2D.GraphicsPath
  $path.AddEllipse($orb)
  $pg = New-Object Drawing.Drawing2D.PathGradientBrush $path
  $pg.CenterPoint = New-Object Drawing.PointF ($m + $d * 0.42), ($m + $d * 0.40)
  $pg.CenterColor = [Drawing.Color]::FromArgb(255, 60, 150, 245)
  $pg.SurroundColors = @([Drawing.Color]::FromArgb(255, 6, 14, 34))
  $g.FillEllipse($pg, $orb)

  # The vision inside: a bright swirl (two arcs) and a hot core.
  if ($size -ge 24) {
    $w = [Math]::Max(1.0, $s * 0.055)
    $pen1 = New-Object Drawing.Pen ([Drawing.Color]::FromArgb(235, 255, 170, 70)), $w
    $pen1.StartCap = [Drawing.Drawing2D.LineCap]::Round; $pen1.EndCap = [Drawing.Drawing2D.LineCap]::Round
    $pen2 = New-Object Drawing.Pen ([Drawing.Color]::FromArgb(200, 120, 210, 255)), ($w * 0.8)
    $pen2.StartCap = [Drawing.Drawing2D.LineCap]::Round; $pen2.EndCap = [Drawing.Drawing2D.LineCap]::Round
    $r1 = New-Object Drawing.RectangleF ($m + $d * 0.22), ($m + $d * 0.24), ($d * 0.56), ($d * 0.52)
    $r2 = New-Object Drawing.RectangleF ($m + $d * 0.32), ($m + $d * 0.34), ($d * 0.36), ($d * 0.32)
    # Glow first (wide, faint strokes), then the bright line.
    foreach ($k in @(@(3.2, 28), @(2.0, 60))) {
      $gp1 = New-Object Drawing.Pen ([Drawing.Color]::FromArgb($k[1], 255, 150, 50)), ($w * $k[0])
      $gp1.StartCap = [Drawing.Drawing2D.LineCap]::Round; $gp1.EndCap = [Drawing.Drawing2D.LineCap]::Round
      $g.DrawArc($gp1, $r1, 200, 250)
      $gp2 = New-Object Drawing.Pen ([Drawing.Color]::FromArgb($k[1], 90, 190, 255)), ($w * 0.8 * $k[0])
      $gp2.StartCap = [Drawing.Drawing2D.LineCap]::Round; $gp2.EndCap = [Drawing.Drawing2D.LineCap]::Round
      $g.DrawArc($gp2, $r2, 20, 250)
    }
    $g.DrawArc($pen1, $r1, 200, 250)
    $g.DrawArc($pen2, $r2, 20, 250)
  }
  $coreD = $d * 0.22
  $core = New-Object Drawing.RectangleF ($m + $d * 0.5 - $coreD / 2), ($m + $d * 0.5 - $coreD / 2), $coreD, $coreD
  $cp = New-Object Drawing.Drawing2D.GraphicsPath
  $cp.AddEllipse($core)
  $cb = New-Object Drawing.Drawing2D.PathGradientBrush $cp
  $cb.CenterColor = [Drawing.Color]::FromArgb(255, 255, 245, 220)
  $cb.SurroundColors = @([Drawing.Color]::FromArgb(0, 255, 150, 60))
  $g.FillEllipse($cb, $core)

  # Rim and highlight: the glass catching the light.
  $rimW = [Math]::Max(1.0, $s * 0.025)
  $rim = New-Object Drawing.Pen ([Drawing.Color]::FromArgb(170, 140, 200, 255)), $rimW
  $g.DrawEllipse($rim, ($m + $rimW / 2), ($m + $rimW / 2), ($d - $rimW), ($d - $rimW))
  if ($size -ge 32) {
    $hl = New-Object Drawing.RectangleF ($m + $d * 0.20), ($m + $d * 0.10), ($d * 0.38), ($d * 0.20)
    $hp = New-Object Drawing.Drawing2D.GraphicsPath
    $hp.AddEllipse($hl)
    $hb = New-Object Drawing.Drawing2D.PathGradientBrush $hp
    $hb.CenterColor = [Drawing.Color]::FromArgb(150, 255, 255, 255)
    $hb.SurroundColors = @([Drawing.Color]::FromArgb(0, 255, 255, 255))
    $g.FillEllipse($hb, $hl)
  }
  $g.Dispose()
  return $bm
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$pngs = @()
foreach ($sz in $sizes) {
  $bm = New-OrbBitmap $sz
  $ms = New-Object IO.MemoryStream
  $bm.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
  $pngs += , $ms.ToArray()
  if ($sz -eq 256) { $bm.Save((Join-Path $OutDir "palantir.png"), [Drawing.Imaging.ImageFormat]::Png) }
  $bm.Dispose()
}

# ICO: header, one directory entry per size, then the PNG data.
$out = New-Object IO.MemoryStream
$bw = New-Object IO.BinaryWriter $out
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
  $sz = $sizes[$i]
  $dim = if ($sz -ge 256) { 0 } else { $sz }
  $bw.Write([byte]$dim); $bw.Write([byte]$dim); $bw.Write([byte]0); $bw.Write([byte]0)
  $bw.Write([UInt16]1); $bw.Write([UInt16]32)
  $bw.Write([UInt32]$pngs[$i].Length); $bw.Write([UInt32]$offset)
  $offset += $pngs[$i].Length
}
foreach ($p in $pngs) { $bw.Write($p) }
$bw.Flush()
[IO.File]::WriteAllBytes((Join-Path $OutDir "palantir.ico"), $out.ToArray())
"wrote $OutDir\palantir.ico ($($sizes -join ', ') px) and palantir.png"
