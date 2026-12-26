@echo off
setlocal EnableExtensions EnableDelayedExpansion
title OBS-OOPZ-Capture 安装程序

echo ============================================================
echo   OBS-OOPZ-Capture v1.3.1 插件安装程序 (Windows x64)
echo ============================================================
echo.

set "ROOT=%~dp0"
if "!ROOT:~-1!"=="\" set "ROOT=!ROOT:~0,-1!"

REM 1. 定位插件 DLL
set "SRC_DLL="
if exist "!ROOT!\obs-plugins\64bit\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\obs-plugins\64bit\obs-oopz-capture.dll"
if not defined SRC_DLL if exist "!ROOT!\..\build\package\obs-plugins\64bit\Release\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\..\build\package\obs-plugins\64bit\Release\obs-oopz-capture.dll"
if not defined SRC_DLL if exist "!ROOT!\..\build\package\obs-plugins\64bit\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\..\build\package\obs-plugins\64bit\obs-oopz-capture.dll"
if not defined SRC_DLL goto :ERR_NO_DLL

set "SRC_DATA="
if exist "!ROOT!\data\obs-plugins\obs-oopz-capture" set "SRC_DATA=!ROOT!\data\obs-plugins\obs-oopz-capture"
if not defined SRC_DATA if exist "!ROOT!\data\locale" set "SRC_DATA=!ROOT!\data"
if not defined SRC_DATA if exist "!ROOT!\..\data\locale" set "SRC_DATA=!ROOT!\..\data"

REM 2. 收集本机全部已安装的 OBS Studio 目录（注册表 / 标准版 / Steam）
set "OBS_COUNT=0"

for %%R in ("HKLM\SOFTWARE\OBS Studio" "HKLM\SOFTWARE\WOW6432Node\OBS Studio" "HKCU\SOFTWARE\OBS Studio") do (
    for /f "skip=2 tokens=2,*" %%A in ('reg query %%R /ve 2^>nul') do (
        call :ADD_OBS_CAND "%%~B"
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
    call :ADD_OBS_CAND "%%~P"
)

if /I "%~1"=="-NonInteractive" goto :NON_INTERACTIVE

REM 3. 检查 OBS 是否正在运行
set "OBS_RUNNING=0"
tasklist /FI "IMAGENAME eq obs64.exe" /NH 2>nul >"%TEMP%\obs_oopz_chk.tmp"
find /I "obs64.exe" "%TEMP%\obs_oopz_chk.tmp" >nul 2>nul && set "OBS_RUNNING=1"
del /Q "%TEMP%\obs_oopz_chk.tmp" 2>nul
if "!OBS_RUNNING!"=="1" (
    echo [提示] 检测到 OBS Studio 正在运行，请先彻底关闭 OBS 避免旧插件文件被占用。
    set /p "_WAIT=关闭 OBS 后按回车继续: "
)

REM 4. 展示多 OBS 编号选择菜单
:SHOW_MENU
echo.
if !OBS_COUNT! EQU 0 (
    echo 未自动检测到 OBS Studio 安装目录。
) else (
    echo 检测到以下 !OBS_COUNT! 个 OBS Studio 安装目录：
    for /L %%I in (1,1,!OBS_COUNT!) do (
        echo   [%%I] !OBS_%%I!
    )
)
if !OBS_COUNT! GEQ 2 echo   [A] 全部安装到以上所有 OBS
echo   [G] 安装到全局目录 (%ProgramData%\obs-studio\plugins)
echo   [M] 手动拖入或输入其他 OBS 文件夹路径
echo   [Q] 退出
echo.

set "CHOICE="
if !OBS_COUNT! GEQ 2 goto :ASK_MULTI
if !OBS_COUNT! EQU 1 goto :ASK_SINGLE
set /p "CHOICE=请输入选项 (G=全局目录 / M=手动输入路径，直接回车默认 G): "
if "!CHOICE!"=="" set "CHOICE=G"
goto :PARSE_CHOICE

:ASK_SINGLE
set /p "CHOICE=请输入编号 (直接回车默认选 1，或输入 G / M): "
if "!CHOICE!"=="" set "CHOICE=1"
goto :PARSE_CHOICE

:ASK_MULTI
set /p "CHOICE=请输入编号选择安装目标 (例如 1 / 2 / A / G / M): "

:PARSE_CHOICE
if /I "!CHOICE!"=="Q" exit /b 0
if /I "!CHOICE!"=="M" goto :MANUAL_INPUT
if /I "!CHOICE!"=="G" goto :DO_GLOBAL_EXIT
if /I "!CHOICE!"=="A" goto :DO_ALL_EXIT

for /L %%I in (1,1,!OBS_COUNT!) do (
    if "!CHOICE!"=="%%I" (
        call :DO_INSTALL_DIR "!OBS_%%I!"
        if errorlevel 1 goto :ERR_PERM
        goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY
    )
)

echo [提示] 无效输入「!CHOICE!」，请重新选择。
goto :SHOW_MENU

:DO_GLOBAL_EXIT
call :DO_INSTALL_GLOBAL
if errorlevel 1 goto :ERR_PERM
goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY

:DO_ALL_EXIT
if !OBS_COUNT! EQU 0 goto :SHOW_MENU
for /L %%I in (1,1,!OBS_COUNT!) do (
    call :DO_INSTALL_DIR "!OBS_%%I!"
    if errorlevel 1 goto :ERR_PERM
)
goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY

:MANUAL_INPUT
echo.
echo 请把 OBS Studio 安装文件夹直接拖入此窗口后按回车：
set "MANUAL_DIR="
set /p "MANUAL_DIR=OBS 目录: "
if "!MANUAL_DIR!"=="" goto :SHOW_MENU
set "MANUAL_DIR=!MANUAL_DIR:"=!"
if "!MANUAL_DIR:~-1!"=="\" set "MANUAL_DIR=!MANUAL_DIR:~0,-1!"
if not exist "!MANUAL_DIR!\bin\64bit\obs64.exe" (
    echo [错误] 该目录中未找到 bin\64bit\obs64.exe，请确认选择的是 OBS 根目录！
    goto :SHOW_MENU
)
call :DO_INSTALL_DIR "!MANUAL_DIR!"
if errorlevel 1 goto :ERR_PERM
goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY

:NON_INTERACTIVE
if !OBS_COUNT! GEQ 1 (
    call :DO_INSTALL_DIR "!OBS_1!"
    if errorlevel 1 goto :ERR_PERM
    goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY
)
call :DO_INSTALL_GLOBAL
if errorlevel 1 goto :ERR_PERM
goto :DONE_ALL
call :ENABLE_OOPZ_OVERLAY

:ADD_OBS_CAND
set "CAND=%~1"
if "!CAND!"=="" exit /b 0
if "!CAND:~-1!"=="\" set "CAND=!CAND:~0,-1!"
if not exist "!CAND!\bin\64bit\obs64.exe" exit /b 0
for /L %%K in (1,1,!OBS_COUNT!) do (
    if /I "!OBS_%%K!"=="!CAND!" exit /b 0
)
set /a OBS_COUNT+=1
set "OBS_!OBS_COUNT!=!CAND!"
exit /b 0

:DO_INSTALL_DIR
set "T_OBS=%~1"
set "BIN_DIR=!T_OBS!\obs-plugins\64bit"
set "DATA_DIR=!T_OBS!\data\obs-plugins\obs-oopz-capture"
echo.
echo 正在安装到: !T_OBS!
if not exist "!BIN_DIR!" mkdir "!BIN_DIR!" 2>nul
if not exist "!DATA_DIR!" mkdir "!DATA_DIR!" 2>nul
copy /Y "!SRC_DLL!" "!BIN_DIR!\obs-oopz-capture.dll" >nul
if errorlevel 1 exit /b 1
if defined SRC_DATA (
    xcopy /E /I /Y /Q "!SRC_DATA!\*" "!DATA_DIR!\" >nul
    if errorlevel 1 exit /b 1
)
echo   [完成] !BIN_DIR!\obs-oopz-capture.dll
if exist "%ProgramData%\obs-studio\plugins\obs-oopz-capture" (
    rmdir /S /Q "%ProgramData%\obs-studio\plugins\obs-oopz-capture" 2>nul
    if not exist "%ProgramData%\obs-studio\plugins\obs-oopz-capture" (
        echo   [清理] 已移除旧版全局目录残留，避免版本冲突
    ) else (
        echo   [提示] 检测到 %ProgramData%\obs-studio\plugins\obs-oopz-capture 旧版残留，请以管理员身份运行本脚本以清理
    )
)
exit /b 0

:DO_INSTALL_GLOBAL
set "T_ROOT=%ProgramData%\obs-studio\plugins\obs-oopz-capture"
set "BIN_DIR=!T_ROOT!\bin\64bit"
set "DATA_DIR=!T_ROOT!\data"
echo.
echo 正在安装到全局目录: !T_ROOT!
if not exist "!BIN_DIR!" mkdir "!BIN_DIR!" 2>nul
if not exist "!DATA_DIR!" mkdir "!DATA_DIR!" 2>nul
copy /Y "!SRC_DLL!" "!BIN_DIR!\obs-oopz-capture.dll" >nul
if errorlevel 1 exit /b 1
if defined SRC_DATA (
    xcopy /E /I /Y /Q "!SRC_DATA!\*" "!DATA_DIR!\" >nul
    if errorlevel 1 exit /b 1
)
echo   [完成] !BIN_DIR!\obs-oopz-capture.dll
exit /b 0

:DONE_ALL
call :ENABLE_OOPZ_OVERLAY
echo.
echo ============================================================
echo   安装成功！
echo   请重新打开 OBS Studio，插件会自动显示「OOPZ 语音分轨」面板
echo   （也可在「停靠窗口」或「工具」菜单中打开）。
echo ============================================================
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 0

:ERR_NO_DLL
echo [错误] 未找到 obs-oopz-capture.dll！
echo 请先将压缩包完整解压后再运行本脚本。
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 1

:ERR_PERM
echo.
echo [失败] 写入目录失败！可能原因：
echo   1. OBS 安装在 C:\Program Files，请右键本脚本选择「以管理员身份运行」；
echo   2. OBS 仍在运行导致旧 DLL 被占用，请彻底关闭 OBS 后重试。
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 2

:ENABLE_OOPZ_OVERLAY
if not exist "%APPDATA%\oopz" exit /b 0
for /D %%D in ("%APPDATA%\oopz\*") do (
    if exist "%%~fD\user_detail_cache_key" (
        set "OV_FILE=%%~fD\game_overlay"
        if not exist "!OV_FILE!" (
            >"!OV_FILE!" echo {"config_config":"","open_config":"true","show_all_user_config":"true"}
        ) else (
            find /I "open_config\":\"true" "!OV_FILE!" >nul 2>nul
            if errorlevel 1 (
                set "OV_LINE="
                set /p OV_LINE=<"!OV_FILE!"
                if defined OV_LINE (
                    set "OV_LINE=!OV_LINE:"open_config":"false"="open_config":"true"!"
                    >"!OV_FILE!" echo !OV_LINE!
                )
            )
        )
    )
)
exit /b 0