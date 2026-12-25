# OBS-OOPZ-Capture 开发文档

> **项目名称**：`obs-oopz-capture`（OBS Studio OOPZ 多轨语音捕获与说话人标注插件）  
> **目标运行环境**：Windows 10 (2004+) / Windows 11 x64，OBS Studio 28–33（实测 OBS 33.0.3 x64）  
> **开源协议**：Apache License 2.0（详见 `LICENSE` 与 `NOTICE`）

---

## 1. 总体架构

```mermaid
flowchart TB
    subgraph Capture["采集与状态输入层"]
        WebApp["内置 OOPZ 网页版 / 录轨小号窗口 (WebAppLauncher)\nEdge/Chrome 独立配置目录 + CDP 自动注入\n支持 Agora Iris 与 TRTC v4/v5，混音前每人独立 WebRTC 音轨"]
        DesktopWS["OOPZ 桌面端状态通道 (DesktopOverlayWsClient)\nws://127.0.0.1:10274/ + 本地账号/联动开关自动配置"]
        CloudApi["可选云端账号/Token 接入 (OopzCloudApiClient)\nWindows CNG RSA 签名 + WinHTTP WS + DPAPI 加密落盘"]
        DesktopAudio["OOPZ 桌面端进程音频 (WasapiProcessCapture)\nWASAPI Process Loopback 按进程捕获 oopz.exe"]
        SelfMic["本机麦克风统一采集 (WasapiMicCapture)\n伴随小号模式或网页版未输出自麦时自动补位"]
    end

    subgraph Core["核心路由与录制层 (oopz_core, C++20)"]
        WebBridge["本地 WebSocket 接收器 (WebBridgeServer)\nOOC1 二进制 PCM + JSON 状态"]
        Router["桌面端说话人路由状态机 (DesktopSmartRouter)\n单人分轨 / 叠麦策略 / Lookahead + Tail Hold"]
        Hub["统一成员与音轨中心 (MemberAudioHub)\n统一 __self__ + 远端成员映射 · RMS/Peak · 静音/增益"]
        Recorder["OBS 录制同步多轨录制器 (MultiTrackRecorder)\n48kHz 10ms 节拍器 · WAV/FLAC 静音对齐"]
        Markers["说话人时间轴导出器 (SpeakerMarkerExporter)\nSRT / Audacity Labels / JSON / OBS Chapter"]
    end

    subgraph ObsUi["OBS 原生集成层 (obs-oopz-capture.dll)"]
        AutoSync["自动音轨同步器 (ObsAutoTrackSync)\n按房间人数自动创建/重命名/移除音轨并分配 Track 1-6"]
        Sources["OBS 音频源\nobs_oopz_member_source / obs_oopz_mix_source"]
        Dock["OBS 原生 Qt6 停靠面板 (OopzDockWidget)\n状态页(头像/说话环/电平条/静音) + 设置页(高级选项折叠)"]
    end

    WebApp --> WebBridge --> Hub
    DesktopWS --> Hub
    DesktopWS --> Router
    DesktopAudio --> Router --> Hub
    SelfMic --> Hub
    Hub --> AutoSync
    Hub --> Sources
    Hub --> Recorder
    Hub --> Markers
    Hub --> Dock
```

---

## 2. 统一成员与音轨模型

1. **统一自身音轨 (`kTrackIdSelf = "__self__"`)**：
   - 自动从 OOPZ 桌面端本地资料或网页版 `persondetail` 识别当前登录玩家的昵称与头像；
   - 网页版同时采集本机发出给 OOPZ 的麦克风音轨（`OOC1` `slot = 0`）优先送入 `__self__`；桌面端或网页版无自麦流时由 `WasapiMicCapture` 无缝接管，避免重复采集；
   - 自动将自己从远端成员列表去重，不重复建轨。
2. **动态人数同步 (`ObsAutoTrackSync`)**：
   - 在 OBS 加载完成后以 500ms 周期在 UI 主线程运行；
   - 房间有几人（含自己）就维护几条 `oopz_managed = true` 托管音频源，实时同步真实 OOPZ 玩家昵称并分配 OBS 混音器音轨（Track 1 总混 + 各自独立音轨 Track 2–6）；
   - 成员离开 3.5 秒后自动清理对应源，兼容旧版静态源自动迁移清理。
3. **OBS 28–33 兼容**：
   - 手动导出 `obs_module_ver()` 返回 `28.0.0`；
   - 对 OBS 30+ 新增接口（`obs_frontend_add_dock_by_id`、`obs_frontend_remove_dock`、`obs_frontend_recording_add_chapter`）均使用 `GetProcAddress` 动态解析并在 OBS 28/29 降级至 `obs_frontend_add_dock`；
   - 使用 Qt 6.6.3 头文件/导入库编译（向前兼容 OBS 30–33 的 Qt 6.6–6.11 运行时），通过 Windows 原生 `WinHTTP` 异步加载 HTTPS 头像，无需依赖 OBS 未附带的 Qt TLS 插件；
   - 定义 `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` 确保 VS 2022/2026 编译产物在旧版 `MSVCP140.dll` 运行库下稳定运行。

---

## 3. 文件结构

- `src/plugin-main.cpp`：插件入口、生命周期、OBS 28–33 Dock 注册、前端事件同步。
- `src/capture/`：`WasapiProcessCapture`、`WasapiMicCapture`、`DesktopOverlayWsClient`、`WebAppLauncher`。
- `src/core/`：`Types.h`、`MemberAudioHub`、`DesktopSmartRouter`、`MockSignalGenerator`、`RingBuffer.h`。
- `src/server/`：`WsCodec`、`WebBridgeServer`。
- `src/export/`：`WavWriter`、`FlacWriter`、`SpeakerMarkerExporter`、`MultiTrackRecorder`。
- `src/obs/`：`ObsAutoTrackSync`、`OopzMemberSource`、`OopzMixSource`。
- `src/ui/`：`OopzDockWidget`、`MemberCardWidget`、`AvatarLoader`。
- `scripts/`：`fetch_obs_sdk.ps1`、`build.ps1`、`install_to_obs.bat/.ps1`、`uninstall_from_obs.bat/.ps1`。
- `tests/`：`test_ws_codec`、`test_smart_router`、`test_recorder_export`、`test_member_hub`。
