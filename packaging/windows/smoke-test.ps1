# Installs a built setup.exe silently on THIS machine, checks the result, installs it again over the
# running copy (what an update does), then uninstalls and checks that nothing is left.
#   pwsh -File packaging\windows\smoke-test.ps1 -Setup dist\fdl-1.2.3-windows-x64-setup.exe
# Meant for a throw-away machine (the release workflow's runner).
param([Parameter(Mandatory)][string]$Setup)
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
$version = (Get-Content "$root\VERSION" -TotalCount 1).Trim()
$app = "$env:LOCALAPPDATA\Programs\fdl"
$keys = "Google\Chrome", "Chromium", "Microsoft\Edge", "BraveSoftware\Brave-Browser", "Vivaldi", "Mozilla" |
  ForEach-Object { "HKCU:\Software\$_\NativeMessagingHosts\com.fdl.host" }
$script:failed = 0
function Check([bool]$ok, [string]$what) {
  Write-Host ("{0} {1}" -f $(if ($ok) { "ok  " } else { "FAIL" }), $what)
  if (-not $ok) { $script:failed++ }
}
function Run-Setup([string]$exe, [string]$log) {
  $p = Start-Process $exe -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/LOG=`"$log`"" -PassThru
  if (-not $p.WaitForExit(300000)) { $p.Kill(); throw "$exe did not finish in 5 minutes" }
  return $p.ExitCode
}
# One native-messaging round trip, exactly as a browser does it: 4-byte length, then JSON.
function Ask-Host([string]$json) {
  $i = [System.Diagnostics.ProcessStartInfo]::new("$app\fdl-host.exe")
  $i.RedirectStandardInput = $true; $i.RedirectStandardOutput = $true; $i.UseShellExecute = $false
  $p = [System.Diagnostics.Process]::Start($i)
  $b = [Text.Encoding]::UTF8.GetBytes($json)
  $p.StandardInput.BaseStream.Write([BitConverter]::GetBytes([int]$b.Length), 0, 4)
  $p.StandardInput.BaseStream.Write($b, 0, $b.Length); $p.StandardInput.BaseStream.Flush()
  $all = [IO.MemoryStream]::new(); $copy = $p.StandardOutput.BaseStream.CopyToAsync($all)
  Start-Sleep 4; $p.StandardInput.Close()
  if (-not $p.WaitForExit(15000)) { $p.Kill() }
  $copy.Wait(3000) | Out-Null
  $r = $all.ToArray()
  if ($r.Length -lt 5) { return "" }
  return [Text.Encoding]::UTF8.GetString($r, 4, $r.Length - 4)
}

$log = "$env:TEMP\fdl-setup.log"
Check ((Run-Setup $Setup $log) -eq 0) "installs silently"
Get-Content $log | Select-String "download failed|no checksum|could not unpack|missing " | ForEach-Object { Write-Host "     log: $_" }
foreach ($f in "fdl-gui.exe", "fdl-daemon.exe", "fdl-host.exe", "fdl-cli.exe", "unins000.exe", "LICENSE", "extension\manifest.json", "extension\INSTALL.html", "tools\yt-dlp.exe") {
  Check (Test-Path "$app\$f") "installed $f"
}
$ff = (Test-Path "$app\tools\ffmpeg.exe") -or [bool](Get-Command ffmpeg -ErrorAction SilentlyContinue)
Check $ff "ffmpeg is there (tools or PATH)"
Check ((& "$app\fdl-cli.exe" --version | Out-String).Trim() -eq "fdl $version") "fdl-cli starts and says $version"
foreach ($k in $keys) {
  $json = if (Test-Path $k) { (Get-Item $k).GetValue("") } else { "" }
  $m = if ($json -and (Test-Path $json)) { Get-Content $json -Raw | ConvertFrom-Json } else { $null }
  Check ($m -and (Test-Path $m.path)) "host registered: $k"
}
$pong = Ask-Host '{"type":"ping"}'
Check ($pong -match [regex]::Escape($version)) "browser host answers ping: $pong"
$formats = Ask-Host '{"type":"show"}'   # starts the daemon, which opens the window
Start-Sleep 5
Check ([bool](Get-Process fdl-daemon -ErrorAction SilentlyContinue)) "the host starts the daemon"
Check ([bool](Get-Process fdl-gui -ErrorAction SilentlyContinue)) "the daemon starts the window"

Check ((Run-Setup $Setup "$env:TEMP\fdl-update.log") -eq 0) "installs over a running copy (update)"
Check ((& "$app\fdl-cli.exe" --version | Out-String).Trim() -eq "fdl $version") "works after the update"

Check ((Run-Setup "$app\unins000.exe" "$env:TEMP\fdl-uninstall.log") -eq 0) "uninstalls"
for ($n = 0; $n -lt 20 -and (Test-Path "$app\fdl-gui.exe"); $n++) { Start-Sleep 1 }  # the uninstaller finishes from a copy of itself
Start-Sleep 2
Check (-not (Test-Path $app)) "the program folder is gone"
if (Test-Path $app) { Get-ChildItem $app -Recurse | Select-Object -First 10 | ForEach-Object { Write-Host "     left: $($_.FullName)" } }
foreach ($k in $keys) { Check (-not (Test-Path $k)) "key removed: $k" }
if ($script:failed) { Write-Host "$($script:failed) check(s) failed"; exit 1 }
Write-Host "OK"
