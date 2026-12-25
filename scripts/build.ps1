# Build, test, and package OBS-OOPZ-Capture (Windows x64)
param(
    [string]$Config = "Release",
    [switch]$SkipTests,
    [switch]$Package
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build"

# Locate CMake (prefer PATH, fallback to Visual Studio bundled CMake)
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vsInst = & $vswhere -latest -products * -property installationPath
    $cmake = Join-Path $vsInst "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
}
if (-not (Test-Path $cmake)) { throw "CMake not found." }
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"

Write-Host "Using CMake: $cmake"
& $cmake -S $Root -B $BuildDir -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

& $cmake --build $BuildDir --config $Config --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed." }

if (-not $SkipTests) {
    Write-Host "=== Running Unit Tests ==="
    & $ctest --test-dir $BuildDir -C $Config --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Unit tests failed." }
}

if ($Package) {
    $DistRoot = Join-Path $Root "dist\obs-oopz-capture-v1.0.0-windows-x64"
    if (Test-Path $DistRoot) { Remove-Item -Recurse -Force $DistRoot }

    $PluginBin = Join-Path $DistRoot "obs-plugins\64bit"
    $PluginData = Join-Path $DistRoot "data\obs-plugins\obs-oopz-capture"
    New-Item -ItemType Directory -Force -Path $PluginBin, $PluginData | Out-Null

    $dllPath = Join-Path $BuildDir "package\obs-plugins\64bit\$Config\obs-oopz-capture.dll"
    if (-not (Test-Path $dllPath)) {
        $dllPath = Join-Path $BuildDir "package\obs-plugins\64bit\obs-oopz-capture.dll"
    }
    Copy-Item $dllPath $PluginBin -Force
    Copy-Item (Join-Path $Root "data\*") $PluginData -Recurse -Force
    Copy-Item (Join-Path $Root "browser-extension") (Join-Path $PluginData "browser-extension") -Recurse -Force
    Copy-Item (Join-Path $Root "browser-extension") (Join-Path $DistRoot "browser-extension") -Recurse -Force
    Copy-Item (Join-Path $Root "scripts\install_to_obs.ps1"),
              (Join-Path $Root "scripts\install_to_obs.bat"),
              (Join-Path $Root "scripts\uninstall_from_obs.ps1"),
              (Join-Path $Root "scripts\uninstall_from_obs.bat") $DistRoot -Force
    Copy-Item (Join-Path $Root "README.md"), (Join-Path $Root "LICENSE"), (Join-Path $Root "NOTICE") $DistRoot -Force

    $zipPath = Join-Path $Root "dist\obs-oopz-capture-v1.0.0-windows-x64.zip"
    if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
    Compress-Archive -Path "$DistRoot\*" -DestinationPath $zipPath
    Write-Host "Packaged Release ZIP: $zipPath"
}
