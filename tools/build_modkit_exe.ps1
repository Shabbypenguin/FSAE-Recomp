# Build the standalone FourSwordsModkit.exe with PyInstaller.
#
# Usage (from the repo root):
#   .\tools\build_modkit_exe.ps1
#
# This creates a throwaway virtual environment under %TEMP%\opencode\modkit-venv,
# installs PyInstaller there, and builds a one-file console executable into dist/.
# The .exe and the venv are intentionally NOT committed (dist/ is gitignored).

param(
    [string]$VenvPath = (Join-Path $env:TEMP "opencode\modkit-venv")
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Set-Location $RepoRoot

if (-not (Test-Path $VenvPath)) {
    python -m venv $VenvPath
}
$Python = Join-Path $VenvPath "Scripts\python.exe"
$PyInstaller = Join-Path $VenvPath "Scripts\pyinstaller.exe"

& $Python -m pip install --upgrade pip
& $Python -m pip install pyinstaller==6.22.3

$WorkPath = Join-Path $RepoRoot "build\modkit-ps1-work"
New-Item -ItemType Directory -Force -Path $WorkPath | Out-Null

& $PyInstaller --onefile --noconfirm --clean `
    --name FourSwordsModkit `
    --distpath (Join-Path $RepoRoot "dist") `
    --workpath $WorkPath `
    --specpath $WorkPath `
    (Join-Path $RepoRoot "tools\modkit.py")

Write-Host "Built $(Join-Path $RepoRoot 'dist\FourSwordsModkit.exe')"