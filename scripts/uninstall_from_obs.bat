@echo off
setlocal EnableExtensions EnableDelayedExpansion
title OBS-OOPZ-Capture 一键卸载程序

echo ============================================================
echo   OBS-OOPZ-Capture 插件一键卸载程序 (纯 CMD 版，无需 PowerShell)
echo ============================================================
echo.

tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if not errorlevel 1 (
    echo [警告] 检测到 OBS Studio 正在运行，请先彻底关闭 OBS 避免插件文件无法删除！
    if /I not "%~1"=="-NonInteractive" pause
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

for %%P in (
    "C:\Program Files\obs-studio"
    "D:\Program Files\obs-studio"
    "E:\Program Files\obs-studio"
    "F:\Program Files\obs-studio"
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
    "H:\SteamLibrary\steamapps\common\OBS Studio"
) do (
    if exist "%%~P\obs-plugins\64bit\obs-oopz-capture.dll" (
        del /F /Q "%%~P\obs-plugins\64bit\obs-oopz-capture.dll" 2>nul
        if not exist "%%~P\obs-plugins\64bit\obs-oopz-capture.dll" (
            echo   [已删除] %%~P\obs-plugins\64bit\obs-oopz-capture.dll
            set /a REMOVED+=1
        ) else (
            echo   [删除失败] 文件被占用或权限不足：%%~P\obs-plugins\64bit\obs-oopz-capture.dll
        )
    )
    if exist "%%~P\data\obs-plugins\obs-oopz-capture" (
        rmdir /S /Q "%%~P\data\obs-plugins\obs-oopz-capture" 2>nul
        if not exist "%%~P\data\obs-plugins\obs-oopz-capture" (
            echo   [已删除] %%~P\data\obs-plugins\obs-oopz-capture
            set /a REMOVED+=1
        )
    )
)

if not "!REMOVED!"=="0" goto :CHECK_CFG
if /I "%~1"=="-NonInteractive" goto :CHECK_CFG

echo 未在默认目录中找到已安装的插件。
echo 如 OBS 在自定义路径，可将 OBS 文件夹拖入窗口按回车（直接回车跳过）：
set /p "CUSTOM_OBS=自定义 OBS 目录: "
if not defined CUSTOM_OBS goto :CHECK_CFG
set "CUSTOM_OBS=!CUSTOM_OBS:"=!"
if exist "!CUSTOM_OBS!\obs-plugins\64bit\obs-oopz-capture.dll" (
    del /F /Q "!CUSTOM_OBS!\obs-plugins\64bit\obs-oopz-capture.dll" 2>nul
    echo   [已删除] !CUSTOM_OBS!\obs-plugins\64bit\obs-oopz-capture.dll
    set /a REMOVED+=1
)
if exist "!CUSTOM_OBS!\data\obs-plugins\obs-oopz-capture" (
    rmdir /S /Q "!CUSTOM_OBS!\data\obs-plugins\obs-oopz-capture" 2>nul
    echo   [已删除] !CUSTOM_OBS!\data\obs-plugins\obs-oopz-capture
    set /a REMOVED+=1
)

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
    echo   [完成] OBS-OOPZ-Capture 已卸载清理完毕（共移除 !REMOVED! 项）。
    echo ============================================================
) else (
    echo [提示] 未发现需要卸载的 OBS-OOPZ-Capture 插件文件。
)
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 0
