@echo off
setlocal EnableExtensions EnableDelayedExpansion
title OBS-OOPZ-Capture 卸载程序

echo ============================================================
echo   OBS-OOPZ-Capture 插件卸载程序 (Windows x64)
echo ============================================================
echo.

tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if not errorlevel 1 (
    echo [提示] 检测到 OBS Studio 正在运行，请先彻底关闭 OBS 避免插件文件被占用。
    if /I not "%~1"=="-NonInteractive" set /p "_W=请先关闭 OBS 后按回车继续: "
)

set "REMOVED=0"

if exist "%ProgramData%\obs-studio\plugins\obs-oopz-capture" (
    rmdir /S /Q "%ProgramData%\obs-studio\plugins\obs-oopz-capture" 2>nul
    if not exist "%ProgramData%\obs-studio\plugins\obs-oopz-capture" (
        echo   [已删除] %ProgramData%\obs-studio\plugins\obs-oopz-capture
        set /a REMOVED+=1
    ) else (
        echo   [删除失败] 请右键以管理员身份运行：%ProgramData%\obs-studio\plugins\obs-oopz-capture
    )
)

for %%R in ("HKLM\SOFTWARE\OBS Studio" "HKLM\SOFTWARE\WOW6432Node\OBS Studio" "HKCU\SOFTWARE\OBS Studio") do (
    for /f "tokens=2,*" %%A in ('reg query %%R /ve ^<nul 2^>nul ^| find /I "REG_"') do (
        call :CLEAN_OBS_DIR "%%~B"
    )
)

for %%P in (
    "C:\Program Files\obs-studio"
    "D:\Program Files\obs-studio"
    "E:\Program Files\obs-studio"
    "F:\Program Files\obs-studio"
    "G:\Program Files\obs-studio"
    "H:\Program Files\obs-studio"
    "C:\obs-studio"
    "D:\obs-studio"
    "E:\obs-studio"
    "F:\obs-studio"
    "C:\Program Files (x86)\Steam\steamapps\common\OBS Studio"
    "C:\Steam\steamapps\common\OBS Studio"
    "D:\Steam\steamapps\common\OBS Studio"
    "D:\SteamLibrary\steamapps\common\OBS Studio"
    "E:\Steam\steamapps\common\OBS Studio"
    "E:\SteamLibrary\steamapps\common\OBS Studio"
    "F:\Steam\steamapps\common\OBS Studio"
    "F:\SteamLibrary\steamapps\common\OBS Studio"
    "G:\Steam\steamapps\common\OBS Studio"
    "G:\SteamLibrary\steamapps\common\OBS Studio"
    "H:\Steam\steamapps\common\OBS Studio"
    "H:\SteamLibrary\steamapps\common\OBS Studio"
) do (
    call :CLEAN_OBS_DIR "%%~P"
)

if not "!REMOVED!"=="0" goto :CHECK_CFG
if /I "%~1"=="-NonInteractive" goto :CHECK_CFG

echo 未在默认目录中找到已安装的插件。
echo 如 OBS 在自定义路径，可将 OBS 文件夹拖入窗口按回车（直接回车跳过）：
set "CUSTOM_OBS="
set /p "CUSTOM_OBS=自定义 OBS 目录: "
if defined CUSTOM_OBS call :CLEAN_OBS_DIR "!CUSTOM_OBS!"

:CHECK_CFG
set "CFG_DIR=%APPDATA%\obs-studio\plugin_config\obs-oopz-capture"
if not exist "!CFG_DIR!" goto :FINISH
if /I "%~1"=="-NonInteractive" (
    echo   [已保留] 用户配置目录：!CFG_DIR!
    goto :FINISH
)
echo.
set /p "DEL_CFG=是否同时删除插件配置文件 (!CFG_DIR!)？[y/N]: "
if /I "!DEL_CFG!"=="y" (
    rmdir /S /Q "!CFG_DIR!" 2>nul
    echo   [已删除] !CFG_DIR!
    set /a REMOVED+=1
) else (
    echo   [已保留] 用户配置目录：!CFG_DIR!
)

:FINISH
echo.
if not "!REMOVED!"=="0" (
    echo ============================================================
    echo   卸载完成（共移除 !REMOVED! 项）。
    echo ============================================================
) else (
    echo [提示] 未发现需要卸载的 OBS-OOPZ-Capture 插件文件。
)
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 0

:CLEAN_OBS_DIR
set "D=%~1"
if not defined D exit /b 0
set "D=!D:"=!"
if "!D:~-1!"=="\" set "D=!D:~0,-1!"
if exist "!D!\obs-plugins\64bit\obs-oopz-capture.dll" (
    del /F /Q "!D!\obs-plugins\64bit\obs-oopz-capture.dll" 2>nul
    if not exist "!D!\obs-plugins\64bit\obs-oopz-capture.dll" (
        echo   [已删除] !D!\obs-plugins\64bit\obs-oopz-capture.dll
        set /a REMOVED+=1
    ) else (
        echo   [删除失败] 请关闭 OBS 或以管理员身份运行：!D!\obs-plugins\64bit\obs-oopz-capture.dll
    )
)
if exist "!D!\data\obs-plugins\obs-oopz-capture" (
    rmdir /S /Q "!D!\data\obs-plugins\obs-oopz-capture" 2>nul
    if not exist "!D!\data\obs-plugins\obs-oopz-capture" (
        echo   [已删除] !D!\data\obs-plugins\obs-oopz-capture
        set /a REMOVED+=1
    )
)
exit /b 0
