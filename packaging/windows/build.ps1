# Builds the Windows release files from a finished build:
#   fdl-<version>-windows-x64-setup.exe   (Inno Setup: fdl.iss)
#   fdl-<version>-windows-x64-portable.zip (unpack and run; no installer, no self-update)
#
#   powershell -File packaging\windows\build.ps1 -BuildDir build -OutDir dist [-Config Release]
# Needs: Qt's windeployqt and Inno Setup's iscc on PATH (the release workflow installs both).
param(
  [Parameter(Mandatory)][string]$BuildDir,
  [Parameter(Mandatory)][string]$OutDir,
  [string]$Config = "Release"
)
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
$version = (Get-Content "$root\VERSION" -TotalCount 1).Trim()
# Absolute: iscc resolves relative paths against the .iss file, not the current folder.
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$BuildDir = (Resolve-Path $BuildDir).Path
$stage = Join-Path $OutDir "stage"
Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path "$stage\bin", "$stage\extension" | Out-Null

# 1) the programs
foreach ($exe in "fdl-gui.exe", "fdl-daemon.exe", "fdl-host.exe", "fdl-cli.exe") {
  $src = Get-ChildItem -Path $BuildDir -Recurse -Filter $exe | Where-Object { $_.FullName -notmatch "CMakeFiles|\\tests\\" } | Select-Object -First 1
  if (-not $src) { throw "missing $exe under $BuildDir" }
  Copy-Item $src.FullName "$stage\bin"
}
# 2) the libraries they need: Qt (windeployqt), the C++ runtime, and the DLLs vcpkg put next to the build
& windeployqt --release --no-translations --no-system-d3d-compiler --compiler-runtime "$stage\bin\fdl-gui.exe" "$stage\bin\fdl-daemon.exe" "$stage\bin\fdl-host.exe"
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed" }
Get-ChildItem -Path $BuildDir -Recurse -Filter *.dll | Where-Object { $_.FullName -notmatch "CMakeFiles|\\tests\\" -and $_.Directory.FullName -notmatch "Qt" } |
  ForEach-Object { Copy-Item $_.FullName "$stage\bin" -Force }

# 3) the extension (a folder to load by hand, the Firefox add-on if it was signed) and the host templates
python "$root\packaging\release\make-extension.py" --dir "$stage\extension" "$root\extension" $version
Copy-Item "$root\packaging\windows\INSTALL.html" "$stage\extension\INSTALL.html"
if (Test-Path "$OutDir\fdl.xpi") { Copy-Item "$OutDir\fdl.xpi" "$stage\extension\fdl.xpi" }
Copy-Item "$root\packaging\com.fdl.host.chrome.json.in", "$root\packaging\com.fdl.host.firefox.json.in", "$root\packaging\extension-stores.txt", "$root\VERSION" $stage
if (Test-Path "$root\LICENSE") { Copy-Item "$root\LICENSE" $stage }

# 4) the installer and the portable zip
& iscc "/DAppVersion=$version" "/DStageDir=$stage" "/DOutDir=$OutDir" "$root\packaging\windows\fdl.iss"
if ($LASTEXITCODE -ne 0) { throw "iscc failed" }
Compress-Archive -Path "$stage\bin\*", "$stage\extension", "$stage\LICENSE" -DestinationPath "$OutDir\fdl-$version-windows-x64-portable.zip" -Force
Remove-Item -Recurse -Force $stage
Get-ChildItem $OutDir | Format-Table Name, Length
