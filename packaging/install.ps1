# Per-user install for Windows: copies binaries and registers the native-messaging host
# for Chrome, Edge and Firefox (HKCU, no admin rights needed).
#   powershell -ExecutionPolicy Bypass -File packaging\install.ps1 [-BuildDir build\Release]
param(
  [string]$BuildDir = "$PSScriptRoot\..\build",
  [string]$InstallDir = "$env:LOCALAPPDATA\fdl",
  [string[]]$ChromeId = @()
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
foreach ($b in "fdl-gui.exe", "fdl-daemon.exe", "fdl-host.exe", "fdl-cli.exe") {
  $src = Get-ChildItem -Path $BuildDir -Recurse -Filter $b | Select-Object -First 1
  if (-not $src) { throw "missing $b under $BuildDir - build first" }
  Copy-Item $src.FullName $InstallDir -Force
}
# Qt runtime next to the executables.
$windeployqt = Get-Command windeployqt -ErrorAction SilentlyContinue
if ($windeployqt) { & $windeployqt.Source --no-translations "$InstallDir\fdl-gui.exe" | Out-Null }

$hostExe = Join-Path $InstallDir "fdl-host.exe"
$extra = ($ChromeId | ForEach-Object { ", `"chrome-extension://$_/`"" }) -join ""
$chrome = (Get-Content "$PSScriptRoot\com.fdl.host.chrome.json.in" -Raw).Replace("@HOST_PATH@", $hostExe.Replace("\", "\\")).Replace("@EXTRA_ORIGINS@", $extra)
$firefox = (Get-Content "$PSScriptRoot\com.fdl.host.firefox.json.in" -Raw).Replace("@HOST_PATH@", $hostExe.Replace("\", "\\"))
Set-Content -Path "$InstallDir\com.fdl.host.chrome.json" -Value $chrome -Encoding UTF8
Set-Content -Path "$InstallDir\com.fdl.host.firefox.json" -Value $firefox -Encoding UTF8

$keys = @{
  "HKCU:\Software\Google\Chrome\NativeMessagingHosts\com.fdl.host"     = "$InstallDir\com.fdl.host.chrome.json"
  "HKCU:\Software\Chromium\NativeMessagingHosts\com.fdl.host"          = "$InstallDir\com.fdl.host.chrome.json"
  "HKCU:\Software\Microsoft\Edge\NativeMessagingHosts\com.fdl.host"    = "$InstallDir\com.fdl.host.chrome.json"
  "HKCU:\Software\Mozilla\NativeMessagingHosts\com.fdl.host"           = "$InstallDir\com.fdl.host.firefox.json"
}
foreach ($k in $keys.Keys) {
  New-Item -Path $k -Force | Out-Null
  Set-ItemProperty -Path $k -Name "(default)" -Value $keys[$k]
}
Write-Host "Installed to $InstallDir. Load the extension from $PSScriptRoot\..\extension"
