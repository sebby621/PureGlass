# Removes PureGlass user-level file association entries from HKCU
$ErrorActionPreference = "SilentlyContinue"

$progId = "PureGlass.Image"
$extensions = @(
    ".jpg", ".jpeg", ".jpe", ".jfif",
    ".png", ".gif", ".bmp", ".dib",
    ".ico", ".tif", ".tiff",
    ".webp", ".heic", ".heif", ".avif",
    ".svg",
    ".jxr", ".wdp", ".hdp", ".dds", ".dng"
)

Remove-Item -Path "HKCU:\Software\Classes\$progId" -Recurse -Force
Remove-Item -Path "HKCU:\Software\Classes\Applications\PureGlass.exe" -Recurse -Force
Remove-Item -Path "HKCU:\Software\PureGlass" -Recurse -Force
Remove-ItemProperty -Path "HKCU:\Software\RegisteredApplications" -Name "PureGlass" -Force

foreach ($ext in $extensions) {
    Remove-ItemProperty -Path "HKCU:\Software\Classes\$ext\OpenWithProgids" -Name $progId -Force
}

Write-Host "Removed PureGlass file associations." -ForegroundColor Green
