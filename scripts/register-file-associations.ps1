# Registers PureGlass in Windows "Open With" and Default Apps for the current user (no Admin required)
param(
    [string]$ExePath = "$PSScriptRoot\..\build\PureGlass.exe"
)

$ErrorActionPreference = "Stop"
$resolved = (Resolve-Path $ExePath).Path
if (-not (Test-Path $resolved)) {
    throw "PureGlass.exe not found at $resolved. Run build.ps1 first."
}

$progId = "PureGlass.Image"
$appKey = "HKCU:\Software\Classes\Applications\PureGlass.exe"
$progKey = "HKCU:\Software\Classes\$progId"
$capKey  = "HKCU:\Software\PureGlass\Capabilities"

$extensions = @(
    ".jpg", ".jpeg", ".jpe", ".jfif",
    ".png", ".gif", ".bmp", ".dib",
    ".ico", ".tif", ".tiff",
    ".webp", ".heic", ".heif", ".avif",
    ".svg",
    ".jxr", ".wdp", ".hdp", ".dds", ".dng"
)

# Register ProgID
New-Item -Path "$progKey\DefaultIcon" -Force | Out-Null
New-Item -Path "$progKey\shell\open\command" -Force | Out-Null
Set-ItemProperty -Path $progKey -Name "(Default)" -Value "PureGlass Image"
Set-ItemProperty -Path "$progKey\DefaultIcon" -Name "(Default)" -Value "`"$resolved`",0"
Set-ItemProperty -Path "$progKey\shell\open\command" -Name "(Default)" -Value "`"$resolved`" `"%1`""

# Register Applications\PureGlass.exe for Open With menu
New-Item -Path "$appKey\DefaultIcon" -Force | Out-Null
New-Item -Path "$appKey\shell\open\command" -Force | Out-Null
New-Item -Path "$appKey\SupportedTypes" -Force | Out-Null
Set-ItemProperty -Path $appKey -Name "FriendlyAppName" -Value "PureGlass"
Set-ItemProperty -Path "$appKey\DefaultIcon" -Name "(Default)" -Value "`"$resolved`",0"
Set-ItemProperty -Path "$appKey\shell\open\command" -Name "(Default)" -Value "`"$resolved`" `"%1`""

# Register Capabilities for Windows Settings -> Default Apps
New-Item -Path "$capKey\FileAssociations" -Force | Out-Null
Set-ItemProperty -Path $capKey -Name "ApplicationName" -Value "PureGlass"
Set-ItemProperty -Path $capKey -Name "ApplicationDescription" -Value "Minimal native GPU-accelerated image viewer"
New-Item -Path "HKCU:\Software\RegisteredApplications" -Force | Out-Null
Set-ItemProperty -Path "HKCU:\Software\RegisteredApplications" -Name "PureGlass" -Value "Software\PureGlass\Capabilities"

foreach ($ext in $extensions) {
    Set-ItemProperty -Path "$appKey\SupportedTypes" -Name $ext -Value ""
    Set-ItemProperty -Path "$capKey\FileAssociations" -Name $ext -Value $progId
    $openWithKey = "HKCU:\Software\Classes\$ext\OpenWithProgids"
    New-Item -Path $openWithKey -Force | Out-Null
    New-ItemProperty -Path $openWithKey -Name $progId -Value ([byte[]]@()) -PropertyType Binary -Force | Out-Null
}

Write-Host "Registered PureGlass for $($extensions.Count) image formats." -ForegroundColor Green
Write-Host "You can now right-click any image -> Open with -> PureGlass, or set it as default in Windows Settings -> Apps -> Default apps -> PureGlass." -ForegroundColor Cyan
