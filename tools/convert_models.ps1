# One-off: converts MediaPipe's BlazePose TFLite models to ONNX (models/*.onnx).
# The .onnx files are committed, so this only needs re-running to change models.
# Needs the Python launcher (py) with an x64 Python 3.11: TensorFlow has no Windows ARM64 wheels,
# so on ARM machines the x64 build (run under emulation) is required. Temporary files go in build/model-convert.
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'build/model-convert'
$tflite = Join-Path $work 'tflite'
$venv = Join-Path $work 'venv'
$out = Join-Path $root 'models'
New-Item -ItemType Directory -Force $tflite, $out | Out-Null

$models = @('pose_detection', 'pose_landmark_full')
foreach ($m in $models) {
    $file = Join-Path $tflite "$m.tflite"
    if (-not (Test-Path $file)) {
        Write-Host "Downloading $m.tflite"
        # Download to a temp name so an interrupted download isn't mistaken for a finished one.
        curl.exe -fL --retry 5 --retry-all-errors -o "$file.part" "https://storage.googleapis.com/mediapipe-assets/$m.tflite"
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $m" }
        Move-Item "$file.part" $file
    }
}

if (-not (Test-Path $venv)) {
    Write-Host 'Creating Python venv'
    py -3.11 -m venv $venv
}
$python = Join-Path $venv 'Scripts/python.exe'
# onnx is pinned: newer releases need an ml_dtypes newer than TensorFlow 2.17 allows.
& $python -m pip install --quiet --disable-pip-version-check 'tensorflow-cpu==2.17.*' 'tf2onnx' 'onnx==1.17.0'
if ($LASTEXITCODE -ne 0) { throw 'pip install failed' }

foreach ($m in $models) {
    Write-Host "Converting $m"
    # Inputs stay NHWC (1 x H x W x 3), matching how OpenCV stores pixels. The wrapper works
    # around problems tf2onnx has with these models; see tflite_to_onnx.py.
    & $python -I (Join-Path $PSScriptRoot 'tflite_to_onnx.py') --tflite (Join-Path $tflite "$m.tflite") --output (Join-Path $out "$m.onnx") --opset 13
    if ($LASTEXITCODE -ne 0) { throw "Conversion failed: $m" }
}

Get-FileHash (Join-Path $out '*.onnx') -Algorithm SHA256 | Format-Table Hash, Path -AutoSize
