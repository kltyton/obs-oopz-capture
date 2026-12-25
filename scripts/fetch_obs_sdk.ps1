# OBS-OOPZ-Capture SDK Setup Script
# Fetches official obs-studio C headers for the target OBS version and generates
# obs.lib / obs-frontend-api.lib from your local OBS Studio installation.

param(
    [string]$ObsVersion = "33.0.3",
    [string]$ObsInstallDir = ""
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$SdkDir = Join-Path $Root "third_party\obs-sdk"
$IncDir = Join-Path $SdkDir "include"
$LibDir = Join-Path $SdkDir "lib"
New-Item -ItemType Directory -Force -Path $IncDir, $LibDir | Out-Null

# Locate OBS Studio if not provided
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
        if (Test-Path (Join-Path $c "bin\64bit\obs.dll")) {
            $ObsInstallDir = $c
            break
        }
    }
}

if (-not $ObsInstallDir -or -not (Test-Path (Join-Path $ObsInstallDir "bin\64bit\obs.dll"))) {
    throw "OBS Studio installation not found. Pass -ObsInstallDir 'C:\Path\To\OBS Studio'."
}
Write-Host "Using OBS Studio at: $ObsInstallDir"

# Download nlohmann/json.hpp if missing
$jsonPath = Join-Path $Root "third_party\nlohmann\json.hpp"
if (-not (Test-Path $jsonPath)) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $jsonPath) | Out-Null
    Invoke-WebRequest -Uri "https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp" -OutFile $jsonPath -UseBasicParsing
    Write-Host "Downloaded nlohmann/json.hpp"
}

# Fetch official obs-studio headers
$tmpDir = Join-Path $env:TEMP "obs-studio-headers-$ObsVersion"
if (-not (Test-Path $tmpDir)) {
    git clone --depth 1 --branch $ObsVersion --filter=blob:none --sparse https://github.com/obsproject/obs-studio.git $tmpDir
    Push-Location $tmpDir
    git sparse-checkout set libobs frontend/api UI/obs-frontend-api
    Pop-Location
}

Get-ChildItem (Join-Path $tmpDir "libobs") -Recurse -Filter "*.h" | ForEach-Object {
    $rel = $_.FullName.Substring((Join-Path $tmpDir "libobs\").Length)
    $dst = Join-Path $IncDir $rel
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item $_.FullName $dst -Force
}

foreach ($apiRel in @("frontend\api", "UI\obs-frontend-api")) {
    $apiPath = Join-Path $tmpDir $apiRel
    if (Test-Path $apiPath) {
        Get-ChildItem $apiPath -Filter "*.h" | ForEach-Object {
            Copy-Item $_.FullName (Join-Path $IncDir $_.Name) -Force
        }
    }
}

@"
#pragma once
#define OBS_DATA_PATH "../../data"
#define OBS_PLUGIN_PATH "../../obs-plugins/64bit"
#define OBS_PLUGIN_DESTINATION "obs-plugins/64bit"
#define OBS_INSTALL_PREFIX ""
#define OBS_RELEASE_CANDIDATE 0
#define OBS_BETA 0
"@ | Out-File -Encoding ascii (Join-Path $IncDir "obsconfig.h")

# Locate MSVC dumpbin & lib
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsInst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInst) { throw "Visual Studio C++ tools not found." }
$vcDir = Get-ChildItem (Join-Path $vsInst "VC\Tools\MSVC") | Sort-Object Name -Descending | Select-Object -First 1
$vcBin = Join-Path $vcDir.FullName "bin\Hostx64\x64"
$dumpbin = Join-Path $vcBin "dumpbin.exe"
$libexe = Join-Path $vcBin "lib.exe"

$obsBin = Join-Path $ObsInstallDir "bin\64bit"
foreach ($dllName in @("obs", "obs-frontend-api")) {
    $dllPath = Join-Path $obsBin "$dllName.dll"
    $defPath = Join-Path $LibDir "$dllName.def"
    $libPath = Join-Path $LibDir "$dllName.lib"
    $lines = & $dumpbin /EXPORTS $dllPath
    $exports = @("LIBRARY $dllName", "EXPORTS")
    foreach ($line in $lines) {
        if ($line -match '^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\S+)') {
            $sym = $Matches[1]
            if ($sym -and $sym -ne "[NONAME]") {
                $exports += "  $sym"
            }
        }
    }
    $exports | Out-File -Encoding ascii $defPath
    & $libexe /nologo /DEF:$defPath /OUT:$libPath /MACHINE:X64
    Write-Host "Generated $libPath ($($exports.Count - 2) exports)"
}

# Download Qt 6.6.3 qtbase MSVC x64 SDK if missing (for native OBS Qt6 Dock UI)
$qtDir = Join-Path $Root "third_party\qt6\6.6.3\msvc2019_64"
if (-not (Test-Path (Join-Path $qtDir "lib\cmake\Qt6\Qt6Config.cmake"))) {
    Write-Host "Downloading Qt 6.6.3 qtbase MSVC x64 SDK..."
    New-Item -ItemType Directory -Force -Path (Join-Path $Root "third_party\qt6") | Out-Null
    $qtUrl = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_663/qt.qt6.663.win64_msvc2019_64/6.6.3-0-202403191840qtbase-Windows-Windows_10_22H2-MSVC2019-Windows-Windows_10_22H2-X86_64.7z"
    $qtArchive = Join-Path $Root "third_party\qt6\qtbase.7z"
    Invoke-WebRequest -Uri $qtUrl -OutFile $qtArchive -UseBasicParsing
    tar -xf $qtArchive -C (Join-Path $Root "third_party\qt6")
    Remove-Item $qtArchive -Force
    Write-Host "Extracted Qt 6.6.3 SDK to $qtDir"
}

Write-Host "OBS + Qt6 SDK setup complete!"
