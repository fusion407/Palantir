# Downloads what the ML graph nodes (Depth, Segment) need into deps/ml:
#   - ONNX Runtime with the DirectML execution provider (NuGet package, MIT licence)
#   - MiDaS v2.1 small, monocular depth (MIT, github.com/isl-org/MiDaS)
#   - U^2-Net-p, foreground segmentation (Apache 2.0, github.com/xuebinqin/U-2-Net;
#     ONNX export hosted by github.com/danielgatis/rembg, MIT)
# Files are checked against SHA-256 hashes; re-running skips what is already there.
# Then re-run CMake: the build picks deps/ml up automatically.
#
#   powershell -ExecutionPolicy Bypass -File tools\fetch-ml.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $root 'deps\ml'
New-Item -ItemType Directory -Force $dest | Out-Null

$items = @(
  @{ Name = 'onnxruntime.nupkg'; Url = 'https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg'; Sha = '57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681' },
  @{ Name = 'midas-small.onnx'; Url = 'https://github.com/isl-org/MiDaS/releases/download/v2_1/model-small.onnx'; Sha = '2d8c6cb8f415229daf1eb041024208e2608c9f98e17c81cc7c6ecb449c56fd58' },
  @{ Name = 'u2netp.onnx'; Url = 'https://github.com/danielgatis/rembg/releases/download/v0.0.0/u2netp.onnx'; Sha = '309c8469258dda742793dce0ebea8e6dd393174f89934733ecc8b14c76f4ddd8' }
)

foreach ($it in $items) {
  $file = Join-Path $dest $it.Name
  if (-not (Test-Path $file)) {
    Write-Host "Downloading $($it.Name) ..."
    Invoke-WebRequest -Uri $it.Url -OutFile "$file.part" -UseBasicParsing
    Move-Item -Force "$file.part" $file
  }
  $hash = (Get-FileHash -Algorithm SHA256 $file).Hash.ToLower()
  if ($it.Sha -and $hash -ne $it.Sha) { Remove-Item $file; throw "$($it.Name): SHA-256 mismatch (got $hash)" }
  Write-Host "$($it.Name)  $hash"
}

# Unpack the runtime: headers, import library and DLL.
$ort = Join-Path $dest 'onnxruntime'
if (-not (Test-Path (Join-Path $ort 'include'))) {
  $tmp = Join-Path $dest 'ort-unpack'
  if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
  Copy-Item (Join-Path $dest 'onnxruntime.nupkg') (Join-Path $dest 'onnxruntime.zip')
  Expand-Archive -Force (Join-Path $dest 'onnxruntime.zip') $tmp
  Remove-Item (Join-Path $dest 'onnxruntime.zip')
  New-Item -ItemType Directory -Force (Join-Path $ort 'include'), (Join-Path $ort 'lib') | Out-Null
  Copy-Item (Join-Path $tmp 'build\native\include\*') (Join-Path $ort 'include')
  Copy-Item (Join-Path $tmp 'runtimes\win-x64\native\*') (Join-Path $ort 'lib')
  Copy-Item (Join-Path $tmp 'LICENSE*') $ort -ErrorAction SilentlyContinue
  Copy-Item (Join-Path $tmp 'ThirdPartyNotices*') $ort -ErrorAction SilentlyContinue
  Remove-Item -Recurse -Force $tmp
}
Write-Host "ML dependencies are in $dest"
