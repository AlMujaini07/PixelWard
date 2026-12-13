# Silent install, check, uninstall. Used by CI; safe to run locally (installs to a temp folder).
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$setup = "$root\build\pixelward-setup.exe"
$dir = Join-Path $env:TEMP 'pixelward-install-test'
$log = Join-Path $env:TEMP 'pixelward-setup.log'
$shortcut = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\PixelWard.lnk"
$expected = [regex]::Match((Get-Content "$root\src\version.h" -Raw), 'PIXELWARD_VERSION "([0-9.]+)"').Groups[1].Value
function Fail($m) { if (Test-Path $log) { Get-Content $log -Tail 40 }; throw $m }

$p = Start-Process $setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/DIR=$dir", "/LOG=$log" -Wait -PassThru
if ($p.ExitCode) { Fail "Setup exited with $($p.ExitCode)" }
if (!(Test-Path "$dir\pixelward.exe")) { Fail 'pixelward.exe was not installed' }
if (!(Test-Path "$dir\unins000.exe")) { Fail 'No uninstaller was created' }
if (!(Test-Path $shortcut)) { Fail 'The Start menu shortcut was not created' }
$info = (Get-Item "$dir\pixelward.exe").VersionInfo
if ($info.ProductVersion -ne $expected) { Fail "Installed version $($info.ProductVersion), expected $expected" }
Write-Host "Installed PixelWard $($info.ProductVersion) to $dir"

# The uninstaller copies itself to a temp folder and exits at once, so wait for the files to disappear.
Start-Process "$dir\unins000.exe" -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
for ($i = 0; $i -lt 60 -and (Test-Path "$dir\pixelward.exe"); $i++) { Start-Sleep 1 }
Start-Sleep 2
if (Test-Path "$dir\pixelward.exe") { Fail 'pixelward.exe was not removed' }
if (Test-Path $shortcut) { Fail 'The Start menu shortcut was not removed' }
Write-Host 'Uninstalled cleanly'
