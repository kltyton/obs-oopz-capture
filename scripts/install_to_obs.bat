@echo off
setlocal EnableExtensions EnableDelayedExpansion
title OBS-OOPZ-Capture 一键安装程序

echo ============================================================
echo   OBS-OOPZ-Capture 插件一键安装程序 (纯 CMD 版，无需 PowerShell)
echo ============================================================
echo.

set "ROOT=%~dp0"
if "!ROOT:~-1!"=="\" set "ROOT=!ROOT:~0,-1!"

REM 1. 定位 obs-oopz-capture.dll（支持解压发布包与源码构建目录）
set "SRC_DLL="
if exist "!ROOT!\obs-plugins\64bit\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\obs-plugins\64bit\obs-oopz-capture.dll"
if not defined SRC_DLL if exist "!ROOT!\..\build\package\obs-plugins\64bit\Release\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\..\build\package\obs-plugins\64bit\Release\obs-oopz-capture.dll"
if not defined SRC_DLL if exist "!ROOT!\..\build\package\obs-plugins\64bit\obs-oopz-capture.dll" set "SRC_DLL=!ROOT!\..\build\package\obs-plugins\64bit\obs-oopz-capture.dll"
if not defined SRC_DLL goto :ERR_NO_DLL

set "SRC_DATA="
if exist "!ROOT!\data\obs-plugins\obs-oopz-capture" set "SRC_DATA=!ROOT!\data\obs-plugins\obs-oopz-capture"
if not defined SRC_DATA if exist "!ROOT!\data\web" set "SRC_DATA=!ROOT!\data"
if not defined SRC_DATA if exist "!ROOT!\..\data\web" set "SRC_DATA=!ROOT!\..\data"

set "SRC_EXT="
if exist "!ROOT!\browser-extension" set "SRC_EXT=!ROOT!\browser-extension"
if not defined SRC_EXT if exist "!ROOT!\..\browser-extension" set "SRC_EXT=!ROOT!\..\browser-extension"

REM 2. 检查 OBS 是否正在运行
tasklist /FI "IMAGENAME eq obs64.exe" 2>nul | find /I "obs64.exe" >nul
if not errorlevel 1 (
    echo [警告] 检测到 OBS Studio 正在运行，请先彻底关闭 OBS 避免插件文件被占用！
    if /I not "%~1"=="-NonInteractive" pause
)

REM 3. 自动检测 OBS Studio 安装目录（标准版 + Steam 各盘库）
set "OBS_DIR=%~2"
if defined OBS_DIR set "OBS_DIR=!OBS_DIR:"=!"
if defined OBS_DIR if exist "!OBS_DIR!\bin\64bit\obs64.exe" goto :FOUND_OBS
set "OBS_DIR="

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
    if not defined OBS_DIR if exist "%%~P\bin\64bit\obs64.exe" set "OBS_DIR=%%~P"
)

if defined OBS_DIR goto :FOUND_OBS
if /I "%~1"=="-NonInteractive" goto :USE_PROGRAMDATA

echo 未自动检测到 OBS Studio 安装目录。
echo 请将 OBS Studio 安装文件夹直接拖入本窗口后按回车；
echo 或直接按回车，将自动安装到 OBS 全局插件目录 (%ProgramData%\obs-studio\plugins)：
set /p "MANUAL_DIR=OBS 目录: "
if not defined MANUAL_DIR goto :USE_PROGRAMDATA
set "MANUAL_DIR=!MANUAL_DIR:"=!"
if exist "!MANUAL_DIR!\bin\64bit\obs64.exe" (
    set "OBS_DIR=!MANUAL_DIR!"
    goto :FOUND_OBS
)
echo [提示] 所输入目录中未找到 bin\64bit\obs64.exe，改用全局插件目录安装。
goto :USE_PROGRAMDATA

:FOUND_OBS
echo 已检测到 OBS Studio 目录: !OBS_DIR!
set "BIN_DIR=!OBS_DIR!\obs-plugins\64bit"
set "DATA_DIR=!OBS_DIR!\data\obs-plugins\obs-oopz-capture"
goto :DO_INSTALL

:USE_PROGRAMDATA
set "TARGET_ROOT=%ProgramData%\obs-studio\plugins\obs-oopz-capture"
echo 将安装到 OBS 全局插件目录: !TARGET_ROOT!
set "BIN_DIR=!TARGET_ROOT!\bin\64bit"
set "DATA_DIR=!TARGET_ROOT!\data"
goto :DO_INSTALL

:DO_INSTALL
echo.
echo 正在复制插件文件...
if not exist "!BIN_DIR!" mkdir "!BIN_DIR!" 2>nul
if not exist "!DATA_DIR!" mkdir "!DATA_DIR!" 2>nul

copy /Y "!SRC_DLL!" "!BIN_DIR!\obs-oopz-capture.dll" >nul
if errorlevel 1 goto :ERR_PERM

if defined SRC_DATA xcopy /E /I /Y /Q "!SRC_DATA!\*" "!DATA_DIR!\" >nul
if errorlevel 1 goto :ERR_PERM

if not defined SRC_EXT goto :DONE_COPY
if not exist "!DATA_DIR!\browser-extension" mkdir "!DATA_DIR!\browser-extension" 2>nul
xcopy /E /I /Y /Q "!SRC_EXT!\*" "!DATA_DIR!\browser-extension\" >nul

:DONE_COPY
echo.
echo ============================================================
echo   [成功] OBS-OOPZ-Capture 安装完成！
echo ============================================================
echo   插件 DLL : !BIN_DIR!\obs-oopz-capture.dll
echo   资源目录 : !DATA_DIR!
echo.
echo   下一步：打开 OBS Studio -^> 顶部菜单「工具」-^>「OOPZ 多轨捕获控制面板」
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 0

:ERR_NO_DLL
echo [错误] 未找到 obs-oopz-capture.dll！
echo 请先将压缩包完整解压到普通文件夹，切勿在压缩包预览中直接双击运行！
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 1

:ERR_PERM
echo.
echo [失败] 写入 OBS 目录失败！可能原因：
echo   1. OBS 安装在 C:\Program Files，请右键本脚本选择「以管理员身份运行」；
echo   2. OBS 仍在运行导致旧 DLL 被占用，请彻底关闭 OBS 后重试。
echo.
if /I not "%~1"=="-NonInteractive" pause
exit /b 2
