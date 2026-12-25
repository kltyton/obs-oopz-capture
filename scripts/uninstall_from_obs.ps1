# Uninstall OBS-OOPZ-Capture from OBS Studio (PowerShell 5.1+ Compatible)
param(
    [string]$ObsInstallDir = "",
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

try {
    $obsProc = Get-Process -Name "obs64","obs32" -ErrorAction SilentlyContinue
    if ($obsProc) {
        Write-Warning "Detected OBS Studio is currently running (PID: $($obsProc.Id -join ', '))."
        Write-Warning "Please close OBS Studio before uninstalling so obs-oopz-capture.dll can be removed."
        if (-not $NonInteractive) {
            $ans = Read-Host "Press Enter after closing OBS to continue, or type Q to cancel"
            if ($ans -match '^[qQ]$') { exit 1 }
        }
    }

    $removedItems = New-Object System.Collections.Generic.List[string]

    function Remove-Safe([string]$PathToRemove) {
        if (Safe-FileExists $PathToRemove) {
            Remove-Item -LiteralPath $PathToRemove -Force
            $removedItems.Add($PathToRemove)
            Write-Host "  [Removed] $PathToRemove" -ForegroundColor Yellow
        } elseif (Safe-DirExists $PathToRemove) {
            Remove-Item -LiteralPath $PathToRemove -Recurse -Force
            $removedItems.Add($PathToRemove)
            Write-Host "  [Removed] $PathToRemove" -ForegroundColor Yellow
        }
    }

    # 1. ProgramData global plugin directory
    Remove-Safe (Combine-Path $env:ProgramData "obs-studio\plugins\obs-oopz-capture")

    # 2. All detected OBS install directories
    $candidates = New-Object System.Collections.Generic.List[string]
    if (-not [string]::IsNullOrWhiteSpace($ObsInstallDir)) {
        $candidates.Add($ObsInstallDir.Trim('"').Trim())
    }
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
    foreach ($dir in $candidates) {
        if ([string]::IsNullOrWhiteSpace($dir)) { continue }
        $key = $dir.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { continue }
        $seen[$key] = $true
        if (-not (Safe-DirExists $dir)) { continue }

        Remove-Safe (Combine-Path $dir "obs-plugins\64bit\obs-oopz-capture.dll")
        Remove-Safe (Combine-Path $dir "obs-plugins\64bit\obs-oopz-capture.pdb")
        Remove-Safe (Combine-Path $dir "data\obs-plugins\obs-oopz-capture")
    }

    # 3. Optional user config cleanup
    $configDir = Combine-Path $env:APPDATA "obs-studio\plugin_config\obs-oopz-capture"
    if (Safe-DirExists $configDir) {
        $shouldRemoveCfg = $RemoveConfig.IsPresent
        if (-not $shouldRemoveCfg -and -not $NonInteractive) {
            $ans = Read-Host "Also delete saved plugin config ($configDir)? [y/N]"
            if ($ans -match '^[yY]') { $shouldRemoveCfg = $true }
        }
        if ($shouldRemoveCfg) {
            Remove-Safe $configDir
        } else {
            Write-Host "  [Kept] User configuration preserved at: $configDir"
        }
    }

    Write-Host ""
    if ($removedItems.Count -gt 0) {
        Write-Host "==========================================================" -ForegroundColor Green
        Write-Host "  OBS-OOPZ-Capture uninstalled cleanly ($($removedItems.Count) item(s) removed)." -ForegroundColor Green
        Write-Host "==========================================================" -ForegroundColor Green
    } else {
        Write-Host "No installed OBS-OOPZ-Capture files were found." -ForegroundColor Cyan
        Write-Host "If your OBS is in a custom directory, run: .\uninstall_from_obs.ps1 -ObsInstallDir 'X:\Path\To\OBS Studio'"
    }
} catch {
    Write-Host ""
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NonInteractive) {
        Read-Host "Press Enter to exit"
    }
    exit 1
}
