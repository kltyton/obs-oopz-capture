# Install or Uninstall OBS-OOPZ-Capture into OBS Studio (PowerShell 5.1+ Compatible, Multi-OBS selector)
param(
    [string]$ObsInstallDir = "",
    [string]$BuildConfig = "Release",
    [switch]$UseProgramData,
    [switch]$AllDetected,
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

    # Registry OBS Studio install path
    foreach ($regPath in @(
        "HKLM:\SOFTWARE\OBS Studio",
        "HKLM:\SOFTWARE\WOW6432Node\OBS Studio",
        "HKCU:\SOFTWARE\OBS Studio"
    )) {
        try {
            $item = Get-ItemProperty -Path $regPath -ErrorAction SilentlyContinue
            if ($item -and $item.'(default)') { $candidates.Add([string]$item.'(default)') }
        } catch {}
    }

    foreach ($p in @(
        "C:\Program Files\obs-studio",
        "D:\Program Files\obs-studio",
        "E:\Program Files\obs-studio",
        "F:\Program Files\obs-studio",
        "G:\Program Files\obs-studio",
        "H:\Program Files\obs-studio",
        "C:\obs-studio",
        "D:\obs-studio",
        "E:\obs-studio",
        "F:\obs-studio",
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
        "H:\Steam\steamapps\common\OBS Studio",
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
                foreach ($line in [System.IO.File]::ReadAllLines($vdf)) {
                    if ($line -match '"path"\s+"([^"]+)"') {
                        $lib = $Matches[1] -replace '\\\\', '\'
                        $candidates.Add((Combine-Path $lib "steamapps\common\OBS Studio"))
                    }
                }
            }
        }
    } catch {}

    $seen = @{}
    foreach ($c in $candidates) {
        if ([string]::IsNullOrWhiteSpace($c)) { continue }
        $clean = $c.Trim('"').Trim().TrimEnd('\')
        $key = $clean.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { continue }
        $seen[$key] = $true
        if (Safe-FileExists (Combine-Path $clean "bin\64bit\obs64.exe")) {
            $found.Add($clean)
        }
    }
    return ,$found.ToArray()
}

function Install-IntoTarget([string]$SrcDll, [string]$SrcData, [string]$BinDir, [string]$DataDir) {
    [System.IO.Directory]::CreateDirectory($BinDir) | Out-Null
    [System.IO.Directory]::CreateDirectory($DataDir) | Out-Null
    Copy-Item -LiteralPath $SrcDll -Destination (Combine-Path $BinDir "obs-oopz-capture.dll") -Force
    if (Safe-DirExists $SrcData) {
        Get-ChildItem -LiteralPath $SrcData | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination $DataDir -Recurse -Force
        }
    }
    Write-Host "  [OK] DLL : $(Combine-Path $BinDir 'obs-oopz-capture.dll')" -ForegroundColor Green
    Write-Host "  [OK] Data: $DataDir" -ForegroundColor Green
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
        Write-Warning "Detected OBS Studio running (PID: $($obsProc.Id -join ', ')). Please close OBS first."
        if (-not $NonInteractive) {
            $ans = Read-Host "Press Enter after closing OBS to continue, or type Q to cancel"
            if ($ans -match '^[qQ]$') { exit 1 }
        }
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
    if (-not $SrcDll -and -not $Uninstall) {
        throw "obs-oopz-capture.dll not found. Please extract the full ZIP archive before running."
    }

    $SrcData = if (Safe-DirExists (Combine-Path $Root "data\obs-plugins\obs-oopz-capture")) {
        Combine-Path $Root "data\obs-plugins\obs-oopz-capture"
    } else {
        Combine-Path $Root "data"
    }

    $targets = New-Object System.Collections.Generic.List[hashtable]

    if ($UseProgramData) {
        $pRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
        $targets.Add(@{ Bin = (Combine-Path $pRoot "bin\64bit"); Data = (Combine-Path $pRoot "data") })
    } elseif (-not [string]::IsNullOrWhiteSpace($ObsInstallDir)) {
        $d = $ObsInstallDir.Trim('"').Trim().TrimEnd('\')
        $targets.Add(@{ Bin = (Combine-Path $d "obs-plugins\64bit"); Data = (Combine-Path $d "data\obs-plugins\obs-oopz-capture") })
    } else {
        $detected = @(Find-ObsInstallDirs)
        if ($NonInteractive) {
            if ($detected.Count -gt 0) {
                $useList = if ($AllDetected) { $detected } else { @($detected[0]) }
                foreach ($d in $useList) {
                    $targets.Add(@{ Bin = (Combine-Path $d "obs-plugins\64bit"); Data = (Combine-Path $d "data\obs-plugins\obs-oopz-capture") })
                }
            } else {
                $pRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
                $targets.Add(@{ Bin = (Combine-Path $pRoot "bin\64bit"); Data = (Combine-Path $pRoot "data") })
            }
        } else {
            Write-Host "Detected OBS Studio installations:"
            for ($i = 0; $i -lt $detected.Count; $i++) {
                Write-Host "  [$($i + 1)] $($detected[$i])"
            }
            if ($detected.Count -gt 1) {
                Write-Host "  [A] Install into ALL detected OBS installations above"
            }
            Write-Host "  [G] Global ProgramData folder ($env:ProgramData\obs-studio\plugins)"
            Write-Host "  [M] Enter / drag custom OBS folder manually"
            Write-Host ""
            $defaultPrompt = if ($detected.Count -ge 1) { "Select option (default 1)" } else { "Select option (G or M, default G)" }
            $choice = (Read-Host $defaultPrompt).Trim()
            if ([string]::IsNullOrWhiteSpace($choice)) {
                $choice = if ($detected.Count -ge 1) { "1" } else { "G" }
            }

            if ($choice -match '^[aA]$' -and $detected.Count -gt 0) {
                foreach ($d in $detected) {
                    $targets.Add(@{ Bin = (Combine-Path $d "obs-plugins\64bit"); Data = (Combine-Path $d "data\obs-plugins\obs-oopz-capture") })
                }
            } elseif ($choice -match '^[gG]$') {
                $pRoot = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
                $targets.Add(@{ Bin = (Combine-Path $pRoot "bin\64bit"); Data = (Combine-Path $pRoot "data") })
            } elseif ($choice -match '^[mM]$') {
                $manual = (Read-Host "Drag or enter OBS Studio folder").Trim('"').Trim().TrimEnd('\')
                if (-not (Safe-FileExists (Combine-Path $manual "bin\64bit\obs64.exe"))) {
                    throw "bin\64bit\obs64.exe not found in: $manual"
                }
                $targets.Add(@{ Bin = (Combine-Path $manual "obs-plugins\64bit"); Data = (Combine-Path $manual "data\obs-plugins\obs-oopz-capture") })
            } elseif ($choice -match '^\d+$') {
                $idx = [int]$choice - 1
                if ($idx -lt 0 -or $idx -ge $detected.Count) { throw "Invalid selection: $choice" }
                $d = $detected[$idx]
                $targets.Add(@{ Bin = (Combine-Path $d "obs-plugins\64bit"); Data = (Combine-Path $d "data\obs-plugins\obs-oopz-capture") })
            } else {
                throw "Invalid selection: $choice"
            }
        }
    }

    if ($Uninstall) {
        foreach ($t in $targets) {
            $dll = Combine-Path $t.Bin "obs-oopz-capture.dll"
            if (Safe-FileExists $dll) { Remove-Item -LiteralPath $dll -Force }
            if (Safe-DirExists $t.Data) { Remove-Item -LiteralPath $t.Data -Recurse -Force }
        }
        if ($RemoveConfig) {
            $cfgDir = Combine-Path $env:APPDATA "obs-studio\plugin_config\obs-oopz-capture"
            if (Safe-DirExists $cfgDir) { Remove-Item -LiteralPath $cfgDir -Recurse -Force }
        }
        Write-Host "Uninstalled successfully."
        exit 0
    }

    Write-Host ""
    foreach ($t in $targets) {
        Install-IntoTarget -SrcDll $SrcDll -SrcData $SrcData -BinDir $t.Bin -DataDir $t.Data
    }

    # Prevent OBS from loading a stale duplicate copy from ProgramData when installing into an OBS folder
    if (-not $UseProgramData) {
        $staleGlobal = Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture"
        if (Safe-DirExists $staleGlobal) {
            try {
                Remove-Item -LiteralPath $staleGlobal -Recurse -Force -ErrorAction Stop
                Write-Host "  [CLEAN] Removed stale global copy: $staleGlobal" -ForegroundColor Yellow
            } catch {
                Write-Warning "Found older plugin copy at $staleGlobal; run as Administrator or uninstall it so OBS loads the new version."
            }
        }
    }

    # Auto-enable OOPZ desktop local data link (game_overlay open_config=true) if OOPZ is installed
    try {
        foreach ($oopzRoot in @((Combine-Path $env:APPDATA "oopz"), (Combine-Path $env:LOCALAPPDATA "oopz\sandbox"))) {
            if (-not (Safe-DirExists $oopzRoot)) { continue }
            Get-ChildItem -LiteralPath $oopzRoot -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                if ($_.Name -match '^[0-9a-fA-F]{32}$') {
                    $ovFile = Combine-Path $_.FullName "game_overlay"
                    $obj = @{ config_config = ""; open_config = "true"; show_all_user_config = "true" }
                    if (Safe-FileExists $ovFile) {
                        try {
                            $parsed = [System.IO.File]::ReadAllText($ovFile, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
                            if ($parsed -and $parsed.open_config -eq "true") { return }
                            if ($parsed -and $null -ne $parsed.config_config) { $obj.config_config = [string]$parsed.config_config }
                            if ($parsed -and $null -ne $parsed.show_all_user_config) { $obj.show_all_user_config = [string]$parsed.show_all_user_config }
                        } catch {}
                    }
                    $jsonOut = $obj | ConvertTo-Json -Compress
                    [System.IO.File]::WriteAllText($ovFile, $jsonOut, (New-Object System.Text.UTF8Encoding($false)))
                    Write-Host "  [OK] Enabled OOPZ desktop link: $ovFile" -ForegroundColor Green
                }
            }
        }
    } catch {}

    Write-Host ""
    Write-Host "Installation complete. Open OBS Studio to see the OOPZ Voice Tracks dock (or Tools -> OOPZ Voice Tracks Panel)." -ForegroundColor Green
} catch {
    Write-Host ""
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NonInteractive) { Read-Host "Press Enter to exit" }
    exit 1
}
