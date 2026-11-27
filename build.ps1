param(
    [ValidateSet("x64", "x86")]
    [string]$Arch = "x64",
    [switch]$DebugBuild
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$buildDir = Join-Path $root "build"
$archDir = Join-Path $buildDir $Arch
New-Item -ItemType Directory -Force -Path $archDir | Out-Null

function Find-Toolchain([string]$targetArch) {
    if ($targetArch -eq "x86") {
        # Prefer LLVM-MinGW UCRT i686 cross-compiler
        $cmd = Get-Command "i686-w64-mingw32-clang++" -ErrorAction SilentlyContinue
        if ($cmd) {
            $dir = Split-Path $cmd.Source -Parent
            return @{ Cxx = $cmd.Source; Windres = (Join-Path $dir "i686-w64-mingw32-windres.exe"); BinDir = $dir; IsClang = $true }
        }
        $pkg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\MartinStorsjo.LLVM-MinGW*" -Recurse -Filter "i686-w64-mingw32-clang++.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($pkg) {
            $dir = Split-Path $pkg.FullName -Parent
            return @{ Cxx = $pkg.FullName; Windres = (Join-Path $dir "i686-w64-mingw32-windres.exe"); BinDir = $dir; IsClang = $true }
        }
        throw "Could not find 32-bit compiler (i686-w64-mingw32-clang++). Install with: winget install MartinStorsjo.LLVM-MinGW.UCRT"
    }

    # x64: use WinLibs GCC or LLVM-MinGW x86_64
    $cmd = Get-Command "g++" -ErrorAction SilentlyContinue
    if ($cmd) {
        $dir = Split-Path $cmd.Source -Parent
        return @{ Cxx = $cmd.Source; Windres = (Join-Path $dir "windres.exe"); BinDir = $dir; IsClang = $false }
    }
    $pkg = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*" -Recurse -Filter "g++.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($pkg) {
        $dir = Split-Path $pkg.FullName -Parent
        return @{ Cxx = $pkg.FullName; Windres = (Join-Path $dir "windres.exe"); BinDir = $dir; IsClang = $false }
    }
    $llvm = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\MartinStorsjo.LLVM-MinGW*" -Recurse -Filter "x86_64-w64-mingw32-clang++.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($llvm) {
        $dir = Split-Path $llvm.FullName -Parent
        return @{ Cxx = $llvm.FullName; Windres = (Join-Path $dir "x86_64-w64-mingw32-windres.exe"); BinDir = $dir; IsClang = $true }
    }
    throw "Could not find x64 MinGW compiler. Install WinLibs with: winget install BrechtSanders.WinLibs.POSIX.UCRT"
}

$tc = Find-Toolchain $Arch
$env:PATH = "$($tc.BinDir);$env:PATH"

$icoPath = Join-Path $root "resources\pureglass.ico"
if (-not (Test-Path $icoPath)) {
    & (Join-Path $root "scripts\generate-icon.ps1") -OutPath $icoPath
}

Write-Host "[$Arch] Compiling resources..." -ForegroundColor Cyan
$resObj = Join-Path $archDir "app.res"
& $tc.Windres (Join-Path $root "resources\app.rc") -O coff -o $resObj
if ($LASTEXITCODE -ne 0) { throw "windres failed with exit code $LASTEXITCODE" }

Write-Host "[$Arch] Compiling PureGlass.exe..." -ForegroundColor Cyan
$exeOut = Join-Path $archDir "PureGlass.exe"

$flags = @(
    "-std=c++20",
    "-Wall", "-Wextra", "-Wno-unknown-pragmas",
    "-municode", "-mwindows",
    "-DUNICODE", "-D_UNICODE",
    "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-DNTDDI_VERSION=0x0A000400"
)

if ($DebugBuild) {
    $flags += @("-O0", "-g")
} elseif ($Arch -eq "x86") {
    # Avoid stripping (-s) on 32-bit lld builds to prevent Windows Defender heuristic false positives
    $flags += @("-O2", "-DNDEBUG", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections")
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
& $tc.Cxx @args
if ($LASTEXITCODE -ne 0) { throw "Compiler failed with exit code $LASTEXITCODE" }

if ($Arch -eq "x64") {
    Copy-Item $exeOut (Join-Path $buildDir "PureGlass.exe") -Force
}

$sizeKB = [math]::Round((Get-Item $exeOut).Length / 1KB, 1)
Write-Host "[$Arch] Build succeeded: $exeOut ($sizeKB KB)" -ForegroundColor Green
