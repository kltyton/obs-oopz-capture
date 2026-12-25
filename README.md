# OBS-OOPZ-Capture

OBS Studio 的 OOPZ 多轨语音捕获与说话人标注插件（Windows 10/11 x64，支持 OBS Studio 28–33）。

---

## 主要功能

- **OBS 原生停靠面板**：直接嵌入 OBS 右侧停靠区，分为「状态」与「设置」两页（高级参数默认折叠），自动实时显示房间成员真实昵称、圆形头像、说话状态与音量条。
- **自动按房间人数同步音轨（含自己）**：进入 OOPZ 房间后自动创建、重命名与清理每人音轨（含自己的麦克风音轨），默认只分配各自独立音轨（不强制勾选 1 号音轨，保留用户在 OBS 高级音频属性里的手动调整）。
- **多种工作模式自由切换（默认网页版，多人同时说话独立分轨）**：
  - **网页版模式（默认推荐）**：打开 OBS 时可自动弹出内置 OOPZ 网页版窗口（自动记住登录态），支持 Agora Iris 与 TRTC 引擎，直接提取混音前每个人的独立 WebRTC 音轨，多人同时说话互不串音。
  - **桌面端主号 + 录轨小号模式**：照常使用 OOPZ 桌面客户端主号通话；插件通过独立账号缓存打开自动静音的录轨小号窗口进入同一频道，在保留桌面端习惯的同时同样获得混音前每人独立音轨。
  - **自动切换 / 仅桌面端模式**：兼容传统 WASAPI 进程捕获 + `127.0.0.1:10274` 桌面端联动（安装与启动时自动开启联动开关，并可选高级云端账号 / Token 同步）。
- **同步多轨录音与说话人时间轴导出**：
  - 跟随 OBS 开始 / 暂停 / 恢复 / 停止自动保存每人独立的 **WAV (16/24-bit PCM, 32-bit Float)** 或 **FLAC (16/24-bit 无损压缩)**，从 `00:00:00.000` 对齐，不受 OBS 6 音轨数量限制。
  - 自动导出 `speakers.srt`、`speakers_audacity_labels.txt`、`speakers_timeline.json`，并支持写入 OBS 章节标记（OBS 30.2+）。

---

## 安装与卸载

1. 前往 [Releases](https://github.com/kltyton/obs-oopz-capture/releases) 下载 `obs-oopz-capture-v1.3.0-windows-x64.zip` 并完整解压。
2. 关闭正在运行的 OBS Studio，双击运行 **`install_to_obs.bat`**（若 OBS 安装在 `C:\Program Files`，请右键「以管理员身份运行」）：
   - 自动扫描本机全部 OBS 安装目录，安装多个 OBS 时按编号选择，并自动清理 `ProgramData` 旧版残留避免版本冲突；
   - 另提供兼容 Windows PowerShell 5.1+ 的 `install_to_obs.ps1`。
3. 卸载时关闭 OBS，双击 **`uninstall_from_obs.bat`**（或 `uninstall_from_obs.ps1`）。

---

## 使用方式

1. 一键安装插件并打开 OBS Studio（首次启动自动在右侧显示 **「OOPZ 语音分轨」** 面板）；
2. **默认网页版模式**：自动弹出的 OOPZ 网页版窗口里登录一次并进入语音频道（后续自动记住登录），OBS 自动按房间人数生成每人独立音轨；
3. **桌面端主号 + 录轨小号模式**：在面板「设置 → 工作模式」切到该模式，桌面端照常通话，点「录轨小号」登录小号进同一频道即可（小号窗口自动静音防回声，可在高级设置里设为最小化启动）；
4. 按下 OBS 开始录制，录完后在视频同目录生成 `<录像文件名>_oopz_tracks/` 文件夹（含每人对齐音轨与说话人字幕）。

---

## 从源码构建

环境要求：Windows 10/11 x64、Visual Studio 2022/2026（C++ 桌面开发 + CMake）、Git、已安装的 OBS Studio。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_obs_sdk.ps1
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Config Release -Package
```

## 开源协议

Apache License 2.0，详见 [LICENSE](LICENSE) 与 [NOTICE](NOTICE)。
