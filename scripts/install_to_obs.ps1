# Install or Uninstall OBS-OOPZ-Capture into OBS Studio (PowerShell 5.1+ Compatible)
param(
    [string]$ObsInstallDir = "",
    [string]$BuildConfig = "Release",
    [switch]$UseProgramData,
    [switch]$Uninstall,
    [switch]$RemoveConfig,
    [switch]$NonInteractive
)

$ErrorActionPreference = "Stop"

function Combine-Path([string]$a, [string]$b) {
    if ([string]::IsNullOrWhiteSpace($a)) { return $b }
    return [System.IO.Path]::Combine($a, $b)
}

function Safe-FileExists([string]$p) {
    if ([string]::IsNullOrWhiteSpace($p)) { return $false }
    try { return [System.IO.File]::Exists($p) } catch { return $false }
}

function Safe-DirExists([string]$p) {
    if ([string]::IsNullOrWhiteSpace($p)) { return $false }
    try { return [System.IO.Directory]::Exists($p) } catch { return $false }
}

function Find-ObsInstallDirs {
    $found = New-Object System.Collections.Generic.List[string]
    $candidates = New-Object System.Collections.Generic.List[string]

    foreach ($p in @(
        "C:\Program Files\obs-studio",
        "D:\Program Files\obs-studio",
        "E:\Program Files\obs-studio",
        "F:\Program Files\obs-studio",
        "C:\Program Files (x86)\Steam\steamapps\common\OBS Studio",
        "C:\Steam\steamapps\common\OBS Studio",
        "D:\Steam\steamapps\common\OBS Studio",
        "D:\SteamLibrary\steamapps\common\OBS Studio",
        "E:\Steam\steamapps\common\OBS Studio",
        "E:\SteamLibrary\steamapps\common\OBS Studio",
        "F:\Steam\steamapps\common\OBS Studio",
        "F:\SteamLibrary\steamapps\common\OBS Studio",
        "G:\Steam\steamapps\common\OBS Studio",
        "G:\SteamLibrary\steamapps\common\OBS Studio",
        "H:\SteamLibrary\steamapps\common\OBS Studio"
    )) {
        $candidates.Add($p)
    }

    try {
        $steamReg = Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -ErrorAction SilentlyContinue
        if ($steamReg -and $steamReg.SteamPath) {
            $steamBase = $steamReg.SteamPath.Replace('/', '\')
            $candidates.Add((Combine-Path $steamBase "steamapps\common\OBS Studio"))
            $vdf = Combine-Path $steamBase "steamapps\libraryfolders.vdf"
            if (Safe-FileExists $vdf) {
                $lines = [System.IO.File]::ReadAllLines($vdf)
                foreach ($line in $lines) {
                    if ($line -match '"path"\s+"([^"]+)"') {
                        $lib = $Matches[1] -replace '\\\\', '\'
                        $candidates.Add((Combine-Path $lib "steamapps\common\OBS Studio"))
                    }
                }
            }
        }
    } catch {
        # Ignore registry/Steam discovery errors
    }

    $seen = @{}
    foreach ($c in $candidates) {
        if ([string]::IsNullOrWhiteSpace($c)) { continue }
        $key = $c.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { continue }
        $seen[$key] = $true
        $obsExe = Combine-Path $c "bin\64bit\obs64.exe"
        if (Safe-FileExists $obsExe) {
            $found.Add($c)
        }
    }
    return ,$found.ToArray()
}

try {
    $ScriptDir = $PSScriptRoot
    if (Safe-FileExists (Combine-Path $ScriptDir "obs-plugins\64bit\obs-oopz-capture.dll")) {
        $Root = $ScriptDir
    } else {
        $Root = Split-Path -Parent $ScriptDir
    }

    $obsProc = Get-Process -Name "obs64","obs32" -ErrorAction SilentlyContinue
    if ($obsProc) {
        Write-Warning "Detected OBS Studio is currently running (PID: $($obsProc.Id -join ', '))."
        Write-Warning "Please close OBS Studio first so obs-oopz-capture.dll is not locked."
        if (-not $NonInteractive) {
            $ans = Read-Host "Press Enter after closing OBS to continue, or type Q to cancel"
            if ($ans -match '^[qQ]$') { exit 1 }
        }
    }

    if ($UseProgramData) {
        $TargetRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
        $BinDir = Combine-Path $TargetRoot "bin\64bit"
        $DataDir = Combine-Path $TargetRoot "data"
    } else {
        if ([string]::IsNullOrWhiteSpace($ObsInstallDir)) {
            $detected = @(Find-ObsInstallDirs)
            if ($detected.Count -ge 1) {
                $ObsInstallDir = [string]$detected[0]
            }
        }
        if ([string]::IsNullOrWhiteSpace($ObsInstallDir) -or -not (Safe-FileExists (Combine-Path $ObsInstallDir "bin\64bit\obs64.exe"))) {
            if (-not $NonInteractive) {
                Write-Host "Auto-detection did not find OBS Studio."
                $manual = Read-Host "Enter OBS Studio install folder (e.g. C:\Program Files\obs-studio) or press Enter to install into ProgramData"
                if ([string]::IsNullOrWhiteSpace($manual)) {
                    $UseProgramData = $true
                    $TargetRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
                    $BinDir = Combine-Path $TargetRoot "bin\64bit"
                    $DataDir = Combine-Path $TargetRoot "data"
                } else {
                    $ObsInstallDir = $manual.Trim('"').Trim()
                }
            } else {
                $UseProgramData = $true
                $TargetRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
                $BinDir = Combine-Path $TargetRoot "bin\64bit"
                $DataDir = Combine-Path $TargetRoot "data"
            }
        }
        if (-not $UseProgramData) {
            $BinDir = Combine-Path $ObsInstallDir "obs-plugins\64bit"
            $DataDir = Combine-Path $ObsInstallDir "data\obs-plugins\obs-oopz-capture"
        }
    }

    if ($Uninstall) {
        if ($UseProgramData) {
            if (Safe-DirExists $TargetRoot) { Remove-Item -LiteralPath $TargetRoot -Recurse -Force }
        } else {
            $dll = Combine-Path $BinDir "obs-oopz-capture.dll"
            if (Safe-FileExists $dll) { Remove-Item -LiteralPath $dll -Force }
            if (Safe-DirExists $DataDir) { Remove-Item -LiteralPath $DataDir -Recurse -Force }
        }
        if ($RemoveConfig) {
            $cfgDir = Combine-Path $env:APPDATA "obs-studio\plugin_config\obs-oopz-capture"
            if (Safe-DirExists $cfgDir) { Remove-Item -LiteralPath $cfgDir -Recurse -Force }
        }
        Write-Host "Uninstalled obs-oopz-capture successfully."
        exit 0
    }

    $dllCandidates = @(
        (Combine-Path $Root "obs-plugins\64bit\obs-oopz-capture.dll"),
        (Combine-Path $Root "build\package\obs-plugins\64bit\$BuildConfig\obs-oopz-capture.dll"),
        (Combine-Path $Root "build\package\obs-plugins\64bit\obs-oopz-capture.dll")
    )
    $SrcDll = $null
    foreach ($cand in $dllCandidates) {
        if (Safe-FileExists $cand) { $SrcDll = $cand; break }
    }
    if (-not $SrcDll) {
        throw "obs-oopz-capture.dll not found. Please extract the full ZIP archive before running."
    }

    [System.IO.Directory]::CreateDirectory($BinDir) | Out-Null
    [System.IO.Directory]::CreateDirectory($DataDir) | Out-Null
    Copy-Item -LiteralPath $SrcDll -Destination (Combine-Path $BinDir "obs-oopz-capture.dll") -Force

    $srcData = if (Safe-DirExists (Combine-Path $Root "data\obs-plugins\obs-oopz-capture")) {
        Combine-Path $Root "data\obs-plugins\obs-oopz-capture"
    } else {
        Combine-Path $Root "data"
    }
    if (Safe-DirExists $srcData) {
        Get-ChildItem -LiteralPath $srcData | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination $DataDir -Recurse -Force
        }
    }

    $extSrc = Combine-Path $Root "browser-extension"
    if (Safe-DirExists $extSrc) {
        Copy-Item -LiteralPath $extSrc -Destination $DataDir -Recurse -Force
    }

    Write-Host ""
    Write-Host "==========================================================" -ForegroundColor Green
    Write-Host "  OBS-OOPZ-Capture installed successfully!" -ForegroundColor Green
    Write-Host "==========================================================" -ForegroundColor Green
    Write-Host "  DLL : $(Combine-Path $BinDir 'obs-oopz-capture.dll')"
    Write-Host "  Data: $DataDir"
    Write-Host ""
    Write-Host "Next step: Launch OBS Studio -> Tools -> OOPZ Multi-Track Capture Control Panel"
} catch {
    Write-Host ""
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NonInteractive) {
        Read-Host "Press Enter to exit"
    }
    exit 1
}
