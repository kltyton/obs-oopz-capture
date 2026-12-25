# Install or Uninstall OBS-OOPZ-Capture into OBS Studio (Standard or Steam)
param(
    [string]$ObsInstallDir = "",
    [string]$BuildConfig = "Release",
    [switch]$UseProgramData,
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path (Join-Path $Root "src"))) {
    # Running from extracted release package folder
    $Root = $PSScriptRoot
}

# Resolve target directories
if ($UseProgramData) {
    $TargetRoot = Join-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
    $BinDir = Join-Path $TargetRoot "bin\64bit"
    $DataDir = Join-Path $TargetRoot "data"
} else {
    if (-not $ObsInstallDir) {
        $candidates = @(
            "C:\Program Files\obs-studio",
            "D:\Program Files\obs-studio",
            "C:\Program Files (x86)\Steam\steamapps\common\OBS Studio",
            "D:\steam\steamapps\common\OBS Studio",
            "E:\SteamLibrary\steamapps\common\OBS Studio",
            "F:\SteamLibrary\steamapps\common\OBS Studio",
            "G:\SteamLibrary\steamapps\common\OBS Studio"
        )
        foreach ($c in $candidates) {
            if (Test-Path (Join-Path $c "bin\64bit\obs64.exe")) {
                $ObsInstallDir = $c
                break
            }
        }
    }
    if (-not $ObsInstallDir) {
        throw "OBS Studio not found. Specify -ObsInstallDir or use -UseProgramData."
    }
    $BinDir = Join-Path $ObsInstallDir "obs-plugins\64bit"
    $DataDir = Join-Path $ObsInstallDir "data\obs-plugins\obs-oopz-capture"
}

if ($Uninstall) {
    if ($UseProgramData) {
        if (Test-Path $TargetRoot) { Remove-Item -Recurse -Force $TargetRoot }
    } else {
        $dll = Join-Path $BinDir "obs-oopz-capture.dll"
        if (Test-Path $dll) { Remove-Item -Force $dll }
        if (Test-Path $DataDir) { Remove-Item -Recurse -Force $DataDir }
    }
    Write-Host "Uninstalled obs-oopz-capture."
    exit 0
}

# Find built DLL
$dllCandidates = @(
    (Join-Path $Root "build\package\obs-plugins\64bit\$BuildConfig\obs-oopz-capture.dll"),
    (Join-Path $Root "build\package\obs-plugins\64bit\obs-oopz-capture.dll"),
    (Join-Path $Root "obs-plugins\64bit\obs-oopz-capture.dll")
)
$SrcDll = $dllCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $SrcDll) {
    throw "obs-oopz-capture.dll not found. Run scripts\build.ps1 first."
}

New-Item -ItemType Directory -Force -Path $BinDir, $DataDir | Out-Null
Copy-Item $SrcDll (Join-Path $BinDir "obs-oopz-capture.dll") -Force

$srcData = if (Test-Path (Join-Path $Root "data\obs-plugins\obs-oopz-capture")) {
    Join-Path $Root "data\obs-plugins\obs-oopz-capture"
} else {
    Join-Path $Root "data"
}
Copy-Item "$srcData\*" $DataDir -Recurse -Force

$extSrc = Join-Path $Root "browser-extension"
if (Test-Path $extSrc) {
    Copy-Item $extSrc (Join-Path $DataDir "browser-extension") -Recurse -Force
}

Write-Host "Installed obs-oopz-capture successfully!"
Write-Host "  DLL : $(Join-Path $BinDir 'obs-oopz-capture.dll')"
Write-Host "  Data: $DataDir"
