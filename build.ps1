<#
.SYNOPSIS
  Build Four Swords Recomp from source. Detects the toolchain, enters the
  Visual Studio environment for you, configures the release preset and builds.

.DESCRIPTION
  Run from a fresh clone:
      .\build.ps1
  Options:
      -Clean          Wipe build\release first.
      -Tests          Run ctest after a successful build.
      -Game <ON|OFF>  Build the runtime and game executable. Default ON.
                      Use -Game OFF for a ROM-free build (KQ9E_BUILD_GAME=OFF).
      -Version <V>    Override the package version for this run (default: git tag,
                      then the VERSION file at the repo root). A release tag wins
                      when one exists.
#>
param(
    [switch]$Clean,
    [switch]$Tests,
    [ValidateSet('ON','OFF','on','off','True','False','true','false','1','0')]
    [string]$Game = 'ON',
    [switch]$NoPackage,
    [string]$Version = ''
)

$ErrorActionPreference = 'Stop'

$RepoRoot = $PSScriptRoot
if (-not $RepoRoot) { $RepoRoot = (Get-Location).Path }

$gameNorm = $Game.ToUpperInvariant()
$gameOn = -not ($gameNorm -in @('OFF','FALSE','0'))
$gameArg = if ($gameOn) { 'ON' } else { 'OFF' }

$BuildDirName = 'release'
$BuildDir = Join-Path $RepoRoot (Join-Path 'build' $BuildDirName)

function Say($msg) { Write-Host $msg }
function Fail($msg) {
    Write-Host "ERROR: $msg" -ForegroundColor Red
    exit 1
}

# --- Visual Studio -----------------------------------------------------------
function Find-VsInstall {
    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        try {
            $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
            if ($path) { $path = $path.Trim() }
            if ($path -and (Test-Path $path)) { return $path }
        } catch { }
    }
    $candidates = @()
    foreach ($ver in @('18','2022')) {
        foreach ($ed in @('Community','BuildTools','Professional','Enterprise')) {
            $candidates += "C:\Program Files\Microsoft Visual Studio\$ver\$ed"
            $candidates += "C:\Program Files (x86)\Microsoft Visual Studio\$ver\$ed"
        }
    }
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c 'VC\Auxiliary\Build\vcvars64.bat')) { return $c }
    }
    return $null
}

$vsInstall = Find-VsInstall
if (-not $vsInstall) {
    Fail "Visual Studio with the 'Desktop development with C++' workload was not found.`nInstall Visual Studio 2022 or later (the Build Tools edition is fine) with the 'Desktop development with C++' workload.`nExpected: C:\Program Files\Microsoft Visual Studio\<version>\<edition>\VC\Auxiliary\Build\vcvars64.bat"
}

$vcvars = Join-Path $vsInstall 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    Fail "vcvars64.bat not found at $vcvars"
}

$vsActive = ($env:VSCMD_ARG_TGT_ARCH -eq 'x64') -and [bool](Get-Command cl -ErrorAction SilentlyContinue)
if (-not $vsActive) {
    Say "[build] Entering Visual Studio environment via vcvars64.bat ..."
    $raw = cmd /c "`"$vcvars`" && set" 2>&1
    foreach ($line in $raw) {
        if ($line -match '^(.*?)=(.*)$') {
            Set-Item -Path ("Env:" + $matches[1]) -Value $matches[2]
        }
    }
}

# --- Tool detection ----------------------------------------------------------
function Find-Tool($name, $fallback) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    if ($fallback -and (Test-Path $fallback)) { return $fallback }
    return $null
}

$cmakeFallback = Join-Path $vsInstall 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninjaFallback = Join-Path $vsInstall 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$ctestFallback = Join-Path (Split-Path $cmakeFallback) 'ctest.exe'

$cmakeExe = Find-Tool 'cmake' $cmakeFallback
$ninjaExe = Find-Tool 'ninja' $ninjaFallback
$ctestExe = Find-Tool 'ctest' $ctestFallback

# clang-cl
$clangExe = $null
$clangCmd = Get-Command 'clang-cl' -ErrorAction SilentlyContinue
if ($clangCmd) { $clangExe = $clangCmd.Source }
else {
    foreach ($p in @("C:\Program Files\LLVM\bin\clang-cl.exe","C:\Program Files (x86)\LLVM\bin\clang-cl.exe")) {
        if (Test-Path $p) { $clangExe = $p; break }
    }
}

# lld-link
$lldExe = $null
$lldCmd = Get-Command 'lld-link' -ErrorAction SilentlyContinue
if ($lldCmd) { $lldExe = $lldCmd.Source }
elseif ($clangExe) {
    $cand = Join-Path (Split-Path $clangExe) 'lld-link.exe'
    if (Test-Path $cand) { $lldExe = $cand }
}
if (-not $lldExe) {
    foreach ($p in @("C:\Program Files\LLVM\bin\lld-link.exe","C:\Program Files (x86)\LLVM\bin\lld-link.exe")) {
        if (Test-Path $p) { $lldExe = $p; break }
    }
}

# Put tool dirs on PATH for this process
$extraDirs = @()
foreach ($exe in @($cmakeExe,$ninjaExe,$clangExe,$lldExe)) {
    if ($exe) {
        $d = Split-Path $exe
        if ($extraDirs -notcontains $d) { $extraDirs += $d }
    }
}
if ($extraDirs.Count -gt 0) {
    $env:PATH = ($extraDirs -join ';') + ';' + $env:PATH
}

# Validate
$missing = @()
if (-not $cmakeExe) { $missing += "CMake (expected on PATH or at $cmakeFallback)" }
if (-not $ninjaExe) { $missing += "Ninja (expected on PATH or at $ninjaFallback)" }
if (-not $clangExe) { $missing += "clang-cl from LLVM (expected on PATH or at C:\Program Files\LLVM\bin\clang-cl.exe)" }
if (-not $lldExe)  { $missing += "lld-link from LLVM (expected beside clang-cl)" }

if ($missing.Count -gt 0) {
    Write-Host "ERROR: missing required tools:" -ForegroundColor Red
    foreach ($m in $missing) { Write-Host "  - $m" }
    Write-Host ""
    Write-Host "Install:"
    Write-Host "  - Visual Studio 2022+ with the 'Desktop development with C++' workload (provides the MSVC environment, CMake and Ninja)."
    Write-Host "  - LLVM (provides clang-cl and lld-link): https://github.com/llvm/llvm-project/releases  (install to C:\Program Files\LLVM or add its bin dir to PATH)."
    exit 1
}

# Probe clang-cl
try {
    $null = & $clangExe --version 2>&1
    if ($LASTEXITCODE -ne 0) { throw "exit $LASTEXITCODE" }
} catch {
    Fail "clang-cl at $clangExe did not run: $_"
}

# melonDS source check
if ($gameOn) {
    $melon = Join-Path $RepoRoot 'third_party\melonDS'
    if (-not (Test-Path $melon)) {
        Fail "third_party\melonDS is missing. The game build needs the vendored melonDS source. Re-clone the repository, or build with -Game OFF."
    }
}

# --- Clean -------------------------------------------------------------------
if ($Clean) {
    Say "[build] Cleaning $BuildDir ..."
    if (Test-Path $BuildDir) { Remove-Item -Recurse -Force $BuildDir }
}

# --- Configure ---------------------------------------------------------------
$logDir = Join-Path $env:TEMP 'opencode'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$configureLog = Join-Path $logDir 'configure.log'

Say "[build] Configuring (preset: release, KQ9E_BUILD_GAME=$gameArg) ..."
$configureArgs = @('--preset','release',"-DKQ9E_BUILD_GAME=$gameArg")
& $cmakeExe @configureArgs 2>&1 | Tee-Object -FilePath $configureLog
$configureStatus = $LASTEXITCODE
if ($configureStatus -ne 0) {
    $logText = ''
    if (Test-Path $configureLog) { $logText = Get-Content $configureLog -Raw }
    $networkHints = @('Failed to download','Could not resolve','Could not resolve host','SSL','certificate','timeout','Timed out','Connection refused','proxy','Failed to connect','unable to access','fetch','git clone','Failed to fetch')
    $isNetwork = $false
    foreach ($h in $networkHints) {
        if ($logText -match [regex]::Escape($h)) { $isNetwork = $true; break }
    }
    if ($isNetwork -and $gameOn) {
        Write-Host "ERROR: configure failed while fetching SDL3 from GitHub." -ForegroundColor Red
        Write-Host "This usually means no network access, a proxy, or a firewall blocked the download."
        Write-Host "SDL3 (release-3.4.18) is fetched on the first configure into the build tree; it is not vendored."
        Write-Host "Check your connection/proxy settings and re-run. Full log: $configureLog"
    } else {
        Write-Host "ERROR: configure failed." -ForegroundColor Red
        Write-Host "Full log: $configureLog"
        if (Test-Path $configureLog) {
            Write-Host "--- last 30 lines ---"
            Get-Content $configureLog -Tail 30 | ForEach-Object { Write-Host $_ }
        }
    }
    exit 1
}

# --- Build -------------------------------------------------------------------
$buildLog = Join-Path $logDir 'build.log'
Say "[build] Building ..."
& $cmakeExe --build --preset release 2>&1 | Tee-Object -FilePath $buildLog
$buildStatus = $LASTEXITCODE
if ($buildStatus -ne 0) {
    Write-Host "ERROR: build failed." -ForegroundColor Red
    Write-Host "Full log: $buildLog"
    if (Test-Path $buildLog) {
        Write-Host "--- last 30 lines ---"
        Get-Content $buildLog -Tail 30 | ForEach-Object { Write-Host $_ }
    }
    exit 1
}

# --- Tests -------------------------------------------------------------------
if ($Tests) {
    if (-not $ctestExe) {
        Write-Host "ERROR: ctest not found; cannot run tests." -ForegroundColor Red
        exit 1
    }
    Say "[build] Running tests ..."
    & $ctestExe --test-dir (Join-Path $RepoRoot 'build\release') --output-on-failure
    $testStatus = $LASTEXITCODE
    if ($testStatus -ne 0) {
        Write-Host "ERROR: tests failed." -ForegroundColor Red
        exit 1
    }
}

# --- Packaging ---------------------------------------------------------------
$artifact = $null
if (-not $NoPackage -and -not $gameOn) {
    Say "[build] Skipping packaging: the game build is disabled (-Game OFF); packaging needs the game build."
} elseif (-not $NoPackage) {
    # Python 3 is required by the packager.
    $pythonExe = $null
    $pyCmd = Get-Command python -ErrorAction SilentlyContinue
    if ($pyCmd) { $pythonExe = $pyCmd.Source }
    else {
        foreach ($p in @("C:\Python313\python.exe","C:\Python312\python.exe","C:\Python311\python.exe")) {
            if (Test-Path $p) { $pythonExe = $p; break }
        }
    }
    if (-not $pythonExe) {
        Write-Host "ERROR: python not found; the packager needs Python 3." -ForegroundColor Red
        exit 1
    }

    Say "[build] Packaging (python tools/package.py windows) ..."
    Say "[build] Note: on first use the packager fetches the pinned LLVM compiler it ships (~300MB) into %ProgramData%\\kq9e-pkgcache; this is expected."
    $pkgArgs = @('tools/package.py','windows')
    if ($Version -ne '') { $pkgArgs += @('--version', $Version) }
    $pkgLog = Join-Path $logDir 'package.log'
    & $pythonExe @pkgArgs 2>&1 | Tee-Object -FilePath $pkgLog
    $pkgStatus = $LASTEXITCODE
    if ($pkgStatus -ne 0) {
        Write-Host "ERROR: packaging failed." -ForegroundColor Red
        Write-Host "Full log: $pkgLog"
        if (Test-Path $pkgLog) {
            Write-Host "--- last 30 lines ---"
            Get-Content $pkgLog -Tail 30 | ForEach-Object { Write-Host $_ }
        }
        exit 1
    }

    # The packager resolves the version (git tag > -Version > VERSION file) and
    # writes dist/FourSwordsRecomp-<version>-windows-x64.zip. Pick the newest
    # matching zip it produced (version resolution lives in package.py).
    $cand = Get-ChildItem (Join-Path $RepoRoot 'dist') -Filter 'FourSwordsRecomp-*-windows-x64.zip' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($cand) { $distZip = $cand.FullName } else { $distZip = $null }
    if (-not (Test-Path $distZip)) {
        Write-Host "ERROR: packaging reported success but the zip was not found in dist/." -ForegroundColor Red
        exit 1
    }
    $rootZip = Join-Path $RepoRoot (Split-Path $distZip -Leaf)
    Copy-Item -Force $distZip $rootZip
    $artifact = (Resolve-Path $rootZip).Path
}

# --- Summary -----------------------------------------------------------------
Say "[build] Build complete."
if ($gameOn) {
    $exe = Join-Path $RepoRoot 'build\release\kq9e\FourSwordsRecomp.exe'
    if (Test-Path $exe) {
        Say "[build] Executable: $exe"
    } else {
        Say "[build] Output directory: $(Join-Path $RepoRoot 'build\release')"
    }
} else {
    Say "[build] Output directory: $(Join-Path $RepoRoot 'build\release') (no game executable; KQ9E_BUILD_GAME=OFF)"
}
if ($artifact) {
    Say "[build] Artifact produced."
    Write-Host $artifact
}
exit 0
