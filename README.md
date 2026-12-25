# OBS-OOPZ-Capture

OBS Studio 的 OOPZ 多轨语音捕获与说话人标注插件（Windows 10/11 x64，支持 OBS Studio 28–33）。

---

## 主要功能

- **OBS 原生停靠面板**：直接嵌入 OBS 窗口内，分为「状态」与「设置」两页（高级参数默认折叠），自动实时刷新房间成员、头像、说话状态与音量条。
- **自动按房间人数同步音轨（含自己）**：进入 OOPZ 房间后打开 OBS，插件会自动识别 OOPZ 玩家昵称与头像，按实际人数自动创建、重命名与清理对应音轨（含自己的麦克风音轨），自动分配 OBS 音轨。
- **网页版与桌面端统一支持**：
  - **OOPZ 桌面端**：通过 Windows WASAPI 按进程捕获 `oopz.exe` 音频，安装与启动时自动开启桌面端本地状态联动（`127.0.0.1:10274`），自动识别登录账号头像与队友；可选在高级设置中自动隐藏游戏内悬浮窗，或填写 OOPZ 账号密码 / Token（Windows DPAPI 加密保存）接入云端房间成员同步。
  - **OOPZ 网页版**：可在面板中一键打开内置 OOPZ 网页版窗口（自动记住登录态），直接采集自己与房间内每位好友的独立音频，多人同时说话互不串音。
- **独立音轨与自定义保留**：新建成员音轨默认仅分配各自独立音轨（不再强制勾选 1 号音轨），手动在 OBS 高级音频属性中修改的音轨勾选会被永久保留。
- **同步多轨录音与说话人时间轴导出**：
  - 跟随 OBS 开始 / 暂停 / 恢复 / 停止自动保存每人独立的 **WAV (16/24-bit PCM, 32-bit Float)** 或 **FLAC (16/24-bit 无损压缩)**，从 `00:00:00.000` 对齐，不受 OBS 6 音轨数量限制。
  - 自动导出 `speakers.srt`、`speakers_audacity_labels.txt`、`speakers_timeline.json`，并支持写入 OBS 章节标记（OBS 30.2+）。

---

## 安装与卸载

1. 前往 [Releases](https://github.com/kltyton/obs-oopz-capture/releases) 下载 `obs-oopz-capture-windows-x64.zip` 并完整解压。
2. 关闭正在运行的 OBS Studio，双击运行 **`install_to_obs.bat`**（若 OBS 安装在 `C:\Program Files`，请右键「以管理员身份运行」）：
   - 自动扫描本机全部 OBS 安装目录（标准版、Steam 版、注册表路径）；
   - 安装了多个 OBS 时，按编号输入数字选择目标，或输入 `A` 全部安装、`M` 手动拖入目录、`G` 安装到全局 `%ProgramData%` 目录；
   - 另提供兼容 Windows PowerShell 5.1+ 的 `install_to_obs.ps1`。
3. 卸载时关闭 OBS，双击 **`uninstall_from_obs.bat`**（或 `uninstall_from_obs.ps1`）。

---

## 使用方式

1. 一键安装插件；
2. 进入 OOPZ 语音频道（桌面端或点击面板中的「网页版」）；
3. 打开 OBS Studio：
   - 首次启动会自动显示 **「OOPZ 语音分轨」** 停靠面板（之后也可在 OBS 菜单 **停靠窗口 → OOPZ 语音分轨** 或 **工具 → OOPZ 语音分轨面板** 打开）；
   - 插件自动按房间人数配置并刷新每人音轨；
   - 按下 OBS 开始录制，录完后在视频同目录生成 `<录像文件名>_oopz_tracks/` 文件夹（含每人对齐音轨与说话人字幕）。

---

## 从源码构建

环境要求：Windows 10/11 x64、Visual Studio 2022/2026（C++ 桌面开发 + CMake）、Git、已安装的 OBS Studio。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_obs_sdk.ps1
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Config Release -Package
```

## 开源协议

Apache License 2.0，详见 [LICENSE](LICENSE) 与 [NOTICE](NOTICE)。
