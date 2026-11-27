param(
    [switch]$DebugBuild
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$buildDir = Join-Path $root "build"
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

# Locate WinLibs / MinGW-w64 toolchain
function Find-Tool([string]$name) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $pkg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*" -Recurse -Filter "$name.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($pkg) { return $pkg.FullName }
    throw "Could not find $name.exe. Install WinLibs with: winget install BrechtSanders.WinLibs.POSIX.UCRT"
}

$gpp = Find-Tool "g++"
$windres = Find-Tool "windres"
$binDir = Split-Path $gpp -Parent
$env:PATH = "$binDir;$env:PATH"

# Generate icon if missing
$icoPath = Join-Path $root "resources\pureglass.ico"
if (-not (Test-Path $icoPath)) {
    & (Join-Path $root "scripts\generate-icon.ps1") -OutPath $icoPath
}

Write-Host "Compiling resources..." -ForegroundColor Cyan
$resObj = Join-Path $buildDir "app.res"
& $windres (Join-Path $root "resources\app.rc") -O coff -o $resObj
if ($LASTEXITCODE -ne 0) { throw "windres failed with exit code $LASTEXITCODE" }

Write-Host "Compiling PureGlass.exe..." -ForegroundColor Cyan
$exeOut = Join-Path $buildDir "PureGlass.exe"

$flags = @(
    "-std=c++20",
    "-Wall", "-Wextra", "-Wno-unknown-pragmas",
    "-municode", "-mwindows",
    "-DUNICODE", "-D_UNICODE",
    "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-DNTDDI_VERSION=0x0A000400"
)

if ($DebugBuild) {
    $flags += @("-O0", "-g")
} else {
    $flags += @("-O3", "-DNDEBUG", "-s", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections")
}

$sources = @(
    (Join-Path $root "src\main.cpp"),
    (Join-Path $root "src\image_loader.cpp"),
    (Join-Path $root "src\svg_decoder.cpp"),
    (Join-Path $root "src\crop_controller.cpp"),
    (Join-Path $root "src\renderer.cpp"),
    $resObj
)

$libs = @(
    "-static",
    "-ld2d1", "-ldwrite", "-lwindowscodecs",
    "-lole32", "-loleaut32", "-luuid",
    "-lshlwapi", "-lshell32", "-lcomdlg32",
    "-ldwmapi", "-lgdi32", "-luser32", "-lcomctl32"
)

$args = $flags + $sources + @("-o", $exeOut) + $libs
& $gpp @args
if ($LASTEXITCODE -ne 0) { throw "g++ failed with exit code $LASTEXITCODE" }

$sizeKB = [math]::Round((Get-Item $exeOut).Length / 1KB, 1)
Write-Host "Build succeeded: $exeOut ($sizeKB KB)" -ForegroundColor Green
