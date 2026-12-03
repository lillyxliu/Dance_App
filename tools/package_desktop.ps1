<#
Builds the desktop app in Release and packages it as a portable ZIP that runs on any 64-bit Windows 10/11
PC without MSYS2: the exe, every DLL it needs, and the pose models, in one folder.

Usage (from the repository folder):
    powershell -ExecutionPolicy Bypass -File tools\package_desktop.ps1
    powershell -ExecutionPolicy Bypass -File tools\package_desktop.ps1 -SkipBuild   # reuse the last Release build

Output: dist\ChoreoExport-desktop-win64-<date>.zip (and the unzipped folder beside it).
#>
param(
    [switch]$SkipBuild,
    [string]$Msys = "C:\msys64\ucrt64"
)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent

# MSYS2's DLLs first: Git for Windows ships older copies of some (libgmp, libgcc_s) that stop the compiler.
$env:PATH = "$Msys\bin;" + $env:PATH

Push-Location $root
try {
    if (-not $SkipBuild) {
        cmake --preset ucrt64-release
        if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
        cmake --build --preset ucrt64-release --target Dance_App -j 6
        if ($LASTEXITCODE -ne 0) { throw "Build failed" }
    }
    $exe = Join-Path $root "build\ucrt64-release\Dance_App.exe"
    if (-not (Test-Path $exe)) { throw "No Release build at $exe (run without -SkipBuild)" }

    $name = "ChoreoExport-desktop-win64-" + (Get-Date -Format "yyyy.MM.dd")
    $dist = Join-Path $root "dist"
    $stage = Join-Path $dist $name
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force $stage | Out-Null

    # The app, and the pose models it looks for in a "models" folder beside it.
    Copy-Item $exe $stage
    New-Item -ItemType Directory (Join-Path $stage "models") | Out-Null
    Copy-Item (Join-Path $root "models\*.onnx") (Join-Path $stage "models")
    Copy-Item (Join-Path $root "models\README.md") (Join-Path $stage "models") -ErrorAction SilentlyContinue

    # ONNX Runtime goes in explicitly: Windows has its own, older onnxruntime.dll in System32 (Windows ML),
    # which would load instead and crash the app if this one were missing. Then every other DLL the app
    # needs (OpenCV, FFmpeg, the GCC runtime...), found by scanning it, copied from MSYS2.
    Copy-Item (Join-Path $Msys "bin\onnxruntime*.dll") $stage
    $stagedExe = (Join-Path $stage "Dance_App.exe") -replace '\\', '/'
    $searchDir = (Join-Path $Msys "bin") -replace '\\', '/'
    cmake "-DEXE=$stagedExe" "-DSEARCH_DIR=$searchDir" -P (Join-Path $root "cmake\CopyRuntimeDlls.cmake")
    if ($LASTEXITCODE -ne 0) { throw "Collecting the DLLs failed" }

    $readme = @"
ChoreoExport (desktop)
======================

Turn dance choreography footage into a resource for learning the poses: beat grid and BPM detection,
pose detection and dancer tracking, the colored mask or a cutout of the dancer, a Just Dance-style pose
lane, and MP4 / PNG exports.

Running it
- Unzip this folder anywhere and run Dance_App.exe. Nothing is installed; delete the folder to remove it.
- Keep the "models" folder and the .dll files next to Dance_App.exe: the app needs them.
- Windows 10 or 11, 64-bit. (It's an x64 app; it also runs on Windows on ARM through emulation.)
- The app isn't signed yet, so Windows SmartScreen may warn the first time: click "More info", then
  "Run anyway".

Getting started
- Open Video... to load a dance video.
- Detect BPM (B) sets the beat grid from the music; x2 and /2 halve or double it.
- Detect poses (P) finds the dancer on every beat; Track dancer follows one dancer through every frame
  (click them in the video to pick who; click again after people cross to put tracking back).
- Split view (M), Hold mask (H), Cutout, and Pose lane (L) choose what's shown; Export video... renders it.
- Right-click a beat marker on the timeline for its options, including hiding it from the pose lane.
"@
    Set-Content -Encoding UTF8 -Path (Join-Path $stage "README.txt") -Value $readme

    $zip = Join-Path $dist "$name.zip"
    if (Test-Path $zip) { Remove-Item -Force $zip }
    Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal

    $dlls = (Get-ChildItem $stage -Filter *.dll).Count
    $mb = [math]::Round((Get-Item $zip).Length / 1MB, 1)
    Write-Host "Packaged $name : Dance_App.exe, $dlls DLLs, models -> $zip ($mb MB)"
}
finally {
    Pop-Location
}
