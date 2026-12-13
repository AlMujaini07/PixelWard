# Builds build\pixelward-setup.exe from build\pixelward.exe. Needs Inno Setup 6 (choco install innosetup).
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$version = [regex]::Match((Get-Content "$root\src\version.h" -Raw), 'PIXELWARD_VERSION "([0-9]+\.[0-9]+\.[0-9]+)"').Groups[1].Value
if (!$version) { throw 'Could not read the version from src\version.h' }
if (!(Test-Path "$root\build\pixelward.exe")) { throw 'Build pixelward.exe first (build.bat)' }
$iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source
if (!$iscc) {
    foreach ($dir in "${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6", "$env:LOCALAPPDATA\Programs\Inno Setup 6") {
        if (Test-Path "$dir\ISCC.exe") { $iscc = "$dir\ISCC.exe"; break }
    }
}
if (!$iscc) { throw 'Inno Setup 6 was not found. Install it with: choco install innosetup' }
& $iscc "/DAppVersion=$version" "$PSScriptRoot\pixelward.iss"
if ($LASTEXITCODE) { throw "iscc failed with exit code $LASTEXITCODE" }
Write-Host "Built build\pixelward-setup.exe ($version)"
