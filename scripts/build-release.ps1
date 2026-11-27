param(
    [string]$Version = "1.0.0"
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$buildDir = Join-Path $root "build"

function Find-ISCC {
    $cmd = Get-Command "ISCC.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $paths = @(
        "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
    )
    foreach ($p in $paths) {
        if (Test-Path $p) { return $p }
    }
    throw "Inno Setup 6 (ISCC.exe) not found. Install with: winget install JRSoftware.InnoSetup"
}

$iscc = Find-ISCC
$iss  = Join-Path $root "installer\PureGlass.iss"

$artifacts = @()

foreach ($arch in @("x64", "x86")) {
    Write-Host "`n=== Building PureGlass ($arch) ===" -ForegroundColor Cyan
    & (Join-Path $root "build.ps1") -Arch $arch

    # Portable zip (brief retry in case Windows Defender is scanning the freshly linked exe)
    $stage = Join-Path $buildDir "_stage_$arch"
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
    New-Item -ItemType Directory -Force -Path "$stage\scripts" | Out-Null
    $exePath = Join-Path $buildDir "$arch\PureGlass.exe"
    for ($try = 1; $try -le 6; $try++) {
        try {
            Copy-Item $exePath $stage -ErrorAction Stop
            break
        } catch {
            if ($try -eq 6) { throw }
            Start-Sleep -Milliseconds 500
        }
    }
    Copy-Item (Join-Path $root "README.md"), (Join-Path $root "LICENSE") $stage
    Copy-Item (Join-Path $root "scripts\register-file-associations.ps1"), (Join-Path $root "scripts\unregister-file-associations.ps1") "$stage\scripts"

    $zipOut = Join-Path $buildDir "PureGlass-Portable-$Version-$arch.zip"
    if (Test-Path $zipOut) { Remove-Item $zipOut -Force }
    Compress-Archive -Path "$stage\*" -DestinationPath $zipOut -Force
    Remove-Item $stage -Recurse -Force
    $artifacts += $zipOut

    # Inno Setup installer
    Write-Host "[$arch] Compiling Inno Setup installer..." -ForegroundColor Cyan
    & $iscc "/DAppVersion=$Version" "/DArch=$arch" $iss
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed for $arch with exit code $LASTEXITCODE" }
    $artifacts += (Join-Path $buildDir "PureGlass-Setup-$Version-$arch.exe")
}

Write-Host "`n=== Release Artifacts & SHA-256 Checksums ===" -ForegroundColor Green
foreach ($f in $artifacts) {
    $fi = Get-Item $f
    $hash = (Get-FileHash $f -Algorithm SHA256).Hash
    $kb = [math]::Round($fi.Length / 1KB, 1)
    Write-Host ("{0,-38} {1,8} KB  {2}" -f $fi.Name, $kb, $hash)
}
