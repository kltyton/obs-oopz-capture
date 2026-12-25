# OBS-OOPZ-Capture

> **OBS Studio 原生 OOPZ 多轨语音捕获与说话人标注插件（Windows x64）**  
> 彻底解决开黑录屏时所有队友声音混在一条音轨、后期剪辑无法单独调音与区分说话人的痛点！

[![License](https://img.shields.io/badge/License-Apache--2.0-blue.svg)](LICENSE)
[![OBS Studio](https://img.shields.io/badge/OBS%20Studio-30.x--33.x-brightgreen.svg)](https://obsproject.com/)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6.svg)](#)

---

## 核心特性

- **双端全兼容 · 零封号风险**
  - **OOPZ 网页版（`web.oopz.cn`）**：通过浏览器 WebRTC / TRTC / AudioWorklet 无侵入旁路提取每位远端好友的独立 PCM 音频流，**多人同时叠麦也 100% 物理纯净、零串音**！同时提供 **Tampermonkey 油猴脚本（插件内一键安装）** 与 **Chrome / Edge MV3 独立扩展（免油猴）** 二选一。
  - **OOPZ Windows 桌面客户端**：不注入、不改文件、零反作弊冲突。采用 Win10/11 原生 **WASAPI 进程级环回捕获**（免虚拟声卡）+ 只读连接 OOPZ 官方本地覆盖层频道 `ws://127.0.0.1:10274/`，配合 **Lookahead 前向延迟补偿 + Tail Hold 静音挂尾 + 5ms 防爆音淡入淡出**，实现单人发言自动归轨、多人叠麦按策略分流（独立叠麦轨 / 同时复制 / 主发言人优先）并高亮标注。
- **OBS 原生多音频源 + 突破 6 音轨硬上限**
  - 提供 **`OOPZ 成员独立音轨`**（支持按槽位 Slot 1–16 自动/记忆绑定，或按昵称/UID 固定绑定）与 **`OOPZ 混音 / 叠麦兜底音轨`**（兼容 5 人以上大房间），直接接入 OBS 混音器调音量、加滤波器、分配 OBS Track 1–6。
  - **无上限同步多轨独立文件录制**：严格跟随 OBS 开始 / 暂停 / 恢复 / 停止，自动在录屏视频同目录生成每人独立且从 `00:00:00.000` 静音对齐的 **WAV (16/24-bit PCM, 32-bit Float)** 或 **FLAC (16/24-bit 无损压缩)**，后期全选拖入剪辑软件即对齐。
- **通用说话人时间轴标注**
  - 自动生成 **`speakers.srt`**（剪映 / Premiere / DaVinci / VLC 通用）、**`speakers_audacity_labels.txt`**、**`speakers_timeline.json`**（含每人发言时长与叠麦统计），并支持同步写入 **OBS 原生 MKV / Hybrid MP4 章节标记**。
- **可视化配置控制面板 & 画面 Overlay**
  - 纯 C ABI 构建，**零 Qt 版本冲突**（跨 OBS 30/31/32/33 稳定运行）；
  - 通过 OBS 顶部菜单 **工具 → OOPZ 多轨捕获控制面板** 一键打开，也可直接添加为 **OBS 自定义浏览器停靠窗口**；
  - 内置 **4 人模拟发声测试器（Mock Mode）**，不开 OOPZ 也能一键验证混音器、分轨文件和 Overlay 效果；
  - 内置透明背景说话人画面 Overlay（`http://127.0.0.1:47821/overlay`）及实时样式编辑器。

---

## 快速安装与使用

### 1. 安装与卸载 OBS 插件
1. 前往 [Releases](https://github.com/kltyton/obs-oopz-capture/releases) 下载最新的 `obs-oopz-capture-v1.0.0-windows-x64.zip` 并**完整解压**；
2. 双击运行解压目录中的 **`install_to_obs.bat`**（纯原生 CMD，不依赖 PowerShell；若 OBS 安装在 `C:\Program Files`，请右键选择「以管理员身份运行」），脚本会自动识别标准版与 Steam 版 OBS Studio；如需使用 PowerShell，也可运行 `install_to_obs.ps1`（完整兼容 Windows PowerShell 5.1+）；
   - 如需卸载，双击运行 **`uninstall_from_obs.bat`**（或 `uninstall_from_obs.ps1`）即可一键清理；
   - 如需手动安装，可将 `obs-plugins/` 与 `data/` 合并复制到你的 OBS Studio 安装目录（或 `%ProgramData%\obs-studio\plugins\obs-oopz-capture\`）；
3. 重启 OBS Studio，点击顶部菜单 **工具 → OOPZ 多轨捕获控制面板** 打开设置界面。

### 2. 配置音频捕获来源（网页版 / 桌面端任选或双开）
- **方式 A：OOPZ 网页版（推荐，多人叠麦 100% 物理纯净分轨）**
  - **油猴方式**：在控制面板 `网页 / 桌面端` 页签中点击 **一键安装 Tampermonkey 油猴脚本**，随后打开 `https://web.oopz.cn` 加入语音频道即可；
  - **免油猴扩展方式**：在控制面板点击 **打开 Chrome/Edge 扩展文件夹**，打开浏览器 `extensions` 页面开启“开发人员模式” → “加载解压缩的扩展”选中 `browser-extension` 文件夹即可。
- **方式 B：OOPZ Windows 桌面客户端（零风险智能分轨）**
  - 无需额外操作，确保 OOPZ 客户端已开启自带的“游戏内语音覆盖层/状态通道”（默认 `127.0.0.1:10274`），并在控制面板中将“我自己”的昵称标记过滤即可。

### 3. 在 OBS 中添加分轨源与开始录制
1. 在 OBS 来源栏点击 **`+`** → 选择 **`OOPZ 成员独立音轨`**（常用 2–4 人开黑可添加 4 个，分别设为 Slot 1、Slot 2、Slot 3、Slot 4）；
2. 若偶尔超过 4 人，再添加 1 个 **`OOPZ 混音 / 叠麦兜底音轨`**（模式选“仅未绑定槽位的其余成员”）；
3. 打开 OBS **混音器 → 高级音频属性**，将每个源分别勾选到不同的 OBS 音轨（Track 1–6）；
4. 按下 OBS **开始录制** —— 停止录制后，在录屏视频同目录会自动生成 `<录像文件名>_oopz_tracks/` 文件夹：
   ```text
   <录像文件名>_oopz_tracks/
   ├── 00_full_mix.wav / .flac           # 全员保底混音轨
   ├── 01_张三.wav / .flac                # 成员 1 独立对齐音轨
   ├── 02_李四.wav / .flac                # 成员 2 独立对齐音轨
   ├── 90_overlap_mix.wav / .flac        # （桌面模式叠麦策略 A）叠麦轨
   ├── speakers.srt                      # 通用说话人 SRT 字幕
   ├── speakers_audacity_labels.txt      # Audacity 时间轴标签
   ├── speakers_timeline.json            # 毫秒级时间轴与发言统计
   └── session_manifest.json             # 会话元数据
   ```

---

## 从源码构建（Windows x64）

环境要求：Windows 10/11 x64、Visual Studio 2022/2026（含 C++ 桌面开发与 CMake）、Git、已安装的 OBS Studio 30–33。

```powershell
# 1. 拉取官方 OBS C 头文件与依赖，并从本机 OBS 生成导入库
powershell -ExecutionPolicy Bypass -File scripts/fetch_obs_sdk.ps1

# 2. 编译插件、运行 4 套单元测试并打包 Release ZIP
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Config Release -Package

# 3. 一键安装到本机 OBS Studio
powershell -ExecutionPolicy Bypass -File scripts/install_to_obs.ps1
```

详细架构与设计文档见：[docs/DEVELOPMENT_DOC.md](docs/DEVELOPMENT_DOC.md)。

---

## 致谢与开源协议

本项目基于 **Apache License 2.0** 开源发布，详见 [LICENSE](LICENSE) 与 [NOTICE](NOTICE)。  
特别感谢以下开源项目提供的技术参考与灵感：
- [WoaShi/VoicierVoice](https://github.com/WoaShi/VoicierVoice)（Apache-2.0）
- [Butterfly0v0/oopz-obs-speaking-overlay](https://github.com/Butterfly0v0/oopz-obs-speaking-overlay)
- [obsproject/obs-studio](https://github.com/obsproject/obs-studio)
- [nlohmann/json](https://github.com/nlohmann/json)（MIT）
