# OBS-OOPZ-Capture 开发文档

> **项目名称**：`obs-oopz-capture`（OBS OOPZ 多轨语音捕获与说话人标注插件）  
> **文档版本**：v1.0  
> **目标运行环境**：Windows 10 (2004 / Build 19044+) / Windows 11 64 位，OBS Studio 30.x – 33.x（本机实测目标版本：OBS Studio 33.0.3 x64）  
> **开源协议**：Apache License 2.0（含第三方开源致谢 `NOTICE`）

---

## 1. 项目背景与核心目标

### 1.1 痛点描述
在使用 **OBS Studio** 录制与朋友通过 **OOPZ 语音**开黑的游戏视频时，常规“桌面音频”或“应用程序音频捕获”只能把整个 OOPZ 应用或浏览器的声音录进**同一条音轨**。后期剪辑时面临两大核心困难：
1. **无法独立调节每位好友音量/降噪/静音**：某位朋友爆麦、键盘声大或突然说私密内容，无法只针对单人处理；
2. **难以区分是谁在说话**：回看几小时素材配字幕、剪高光或区分声线相近的队友时，只能反复人工盲听核对。

### 1.2 核心交付目标
开发一款**零封号风险、开箱即用、可自由配置**的 OBS Studio 原生插件，同时兼容 **OOPZ 网页版** 与 **OOPZ Windows 桌面客户端**，彻底解决多人开黑分轨录制与说话人识别问题：

| 核心能力 | 说明 |
| --- | --- |
| **双模式兼容** | 同时支持 **OOPZ 网页版**（多人叠麦 100% 物理纯净独立分轨）与 **OOPZ Windows 桌面客户端**（零侵入 WASAPI 采集 + 本地官方状态通道 `ws://127.0.0.1:10274/` 智能分轨与叠麦标记） |
| **OBS 原生多音频源** | 在 OBS 混音器中为每个成员/槽位创建独立音频源，可直接分配到 OBS Track 1–6，并单独调节音量、静音、加载降噪/压缩滤波器 |
| **无上限同步多轨文件** | 严格跟随 OBS“开始录制 / 暂停 / 恢复 / 停止”，自动同步录制每人独立 `.wav` / `.flac` 文件（时间戳对齐、静音补齐），彻底突破 OBS 单文件 6 音轨上限，兼容 2–4 人及 5 人以上大房间 |
| **通用剪辑说话人标注** | 自动导出 **SRT 字幕**、**Audacity Labels (`.txt`)**、**JSON 结构化日志**，并支持通过 OBS 原生 API 写入 **MKV/Hybrid MP4 章节标记** |
| **可选画面 Overlay** | 内置本地说话人状态叠加层（OBS 浏览器源），支持头像/昵称/发言高亮/自定义样式，可选开关 |
| **完整可视化配置界面** | 插件内置本地控制面板（OBS 工具菜单一键打开 + 可作为 OBS 自定义停靠面板停靠），所有模式、绑定、输出格式、参数均可由用户自由勾选配置 |
| **双形态浏览器桥接** | 同时提供 **Tampermonkey 油猴脚本**（插件界面一键拉起安装）与 **Chrome/Edge 独立扩展（MV3，免油猴）**，用户任选其一 |

---

## 2. 开源生态调研与复用策略

本项目严格遵循“**不重复造轮子、遵守开源许可、零风险合规**”原则，核心技术路径均经社区开源项目验证：

| 参考项目 / 生态 | 协议 | 借鉴/复用内容 | 本项目改进点 |
| --- | --- | --- | --- |
| [`WoaShi/VoicierVoice`](https://github.com/WoaShi/VoicierVoice) | Apache-2.0 | 借鉴其网页版 OOPZ (`web.oopz.cn`) 捕获机制：在 `document-start` 拦截 `window.TRTC`、`RTCPeerConnection`、`AudioContext.createMediaStreamSource`、`fetch`/WS 接口，将每个远端成员的独立 `MediaStreamTrack` 经 `AudioWorklet` 提取 PCM 并绑定成员 `uid`/昵称/头像，以及内置临时 HTTP 服务触发 Tampermonkey 一键安装的 UX | 1. 剥离非 OOPZ 平台及重型声纹推理依赖，专为 OBS 多轨录屏优化；<br>2. 新增免油猴 **Chrome/Edge MV3 独立扩展**；<br>3. 默认**不截断网页原声输出**（旁路分流），不影响玩家正常听队友声音；<br>4. 协议精简为低开销二进制帧 `OOC1` 直连 C++ OBS 插件 |
| [`Butterfly0v0/oopz-obs-speaking-overlay`](https://github.com/Butterfly0v0/oopz-obs-speaking-overlay) | 公开参考 | 借鉴其对 OOPZ Windows 桌面客户端自带覆盖层本地通道 `ws://127.0.0.1:10274/` 的只读解析协议（`cmd: "members"`, `voice`, `members[].{name, avatar, talking, muted}`）及本地头像缓存路径探测 | 1. 使用纯 C++ 原生 WebSocket 客户端直接内嵌于 OBS 插件，无需外部 Python 运行时；<br>2. 除 Overlay 外，将 `talking` 状态机与 WASAPI 音频流联动，实现桌面端智能分轨与全量时间轴导出 |
| [`obsproject/obs-studio`](https://github.com/obsproject/obs-studio) (`tag: 33.0.3`) | GPL-2.0 / 公共 C API 头文件 | 直接使用官方 `libobs` 与 `obs-frontend-api` C API 头文件构建原生插件 | 坚持纯 C ABI 链接 `obs.dll` 与 `obs-frontend-api.dll`，**不静态/动态绑定 Qt6 C++ ABI**，跨 OBS 30/31/32/33 升级不崩溃 |
| Windows WASAPI Process Loopback | Win32 SDK 原生 API | `ActivateAudioInterfaceAsync` + `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`（Win10 19044+ / Win11 原生） | 无需安装 VB-Cable / VoiceMeeter 虚拟声卡，零驱动依赖直接按 PID 抓取 `Oopz.exe` 音频 |
| 轻量级单头/静态开源库 | MIT / BSD | `nlohmann/json` (MIT)、`libFLAC` (BSD-3-Clause) 或内置轻量 WAV/FLAC 写入器 | 零外部运行时 DLL 依赖，最终插件发布包简洁干净 |

> **合规与安全红线**：本插件**绝对不对 OOPZ 客户端进程进行内存读写、DLL 注入或字节补丁修改**，完全依靠浏览器标准 WebRTC/WebAudio API、Windows 官方 WASAPI 进程环回 API 与 OOPZ 桌面客户端公开的本地覆盖层 WebSocket，确保零封号风险、不与游戏反作弊系统（EAC/BattlEye/ACE/Vanguard 等）冲突。

---

## 3. 总体架构设计

### 3.1 分层架构图

```mermaid
flowchart TB
    subgraph Sources["采集输入层 (Capture Backends)"]
        WebBridge["OOPZ 网页版桥接\n(Tampermonkey 脚本 / Edge-Chrome MV3 扩展)\nWebRTC + AudioWorklet + TRTC/API 映射"]
        DesktopWS["OOPZ 桌面端状态通道\nws://127.0.0.1:10274/\n(members / talking / muted / avatar)"]
        DesktopWASAPI["OOPZ 桌面端 WASAPI 进程环回\n(Process Loopback PID 捕获 48kHz PCM)"]
    end

    subgraph PluginCore["OBS 原生插件核心 (obs-oopz-capture.dll, C++20)"]
        IngressWS["内置本地控制与推流服务\nHTTP + WebSocket (127.0.0.1:47821)"]
        DesktopRouter["桌面端零风险智能分轨状态机\n(单人归轨 / 叠麦分流 / Tail Hold 抗截断)"]
        MemberHub["统一成员与音轨路由器 (MemberAudioHub)\nUID/昵称映射 · 槽位绑定(Slot 1~16) · 电平计算(RMS/Peak) · 延迟补偿"]
        ObsSources["OBS 原生音频源层\nobs-oopz-slot-source (按成员/槽位)\nobs-oopz-mix-source (总混音/叠麦兜底)"]
        SyncRecorder["OBS 录制同步引擎\n监听 obs_frontend_event\n无上限独立 WAV / FLAC 多轨录制"]
        MarkerExporter["说话人标注导出引擎\nSRT · Audacity Labels · JSON 日志\nOBS MKV/MP4 Chapter Markers"]
        ConfigStore["持久化配置中心\n%APPDATA%/obs-studio/plugin_config/obs-oopz-capture/config.json"]
    end

    subgraph UI["用户界面与输出层"]
        ControlUI["可视化配置与实时监控面板\n(OBS 工具菜单打开 / 自定义浏览器停靠面板)"]
        OverlayUI["画面内说话人 Overlay\n(OBS 浏览器源 /overlay)"]
        Files["本地同步输出目录\n视频同目录/<录像名>_oopz_tracks/\n*.wav/*.flac + *.srt + *_labels.txt + *.json"]
    end

    WebBridge -->|"二进制 PCM (OOC1) + JSON 成员态"| IngressWS
    DesktopWS --> DesktopRouter
    DesktopWASAPI --> DesktopRouter
    IngressWS --> MemberHub
    DesktopRouter --> MemberHub

    MemberHub --> ObsSources
    MemberHub --> SyncRecorder
    MemberHub --> MarkerExporter
    MemberHub -->|"实时 VU 电平 + 成员说话态"| IngressWS

    IngressWS <--> ControlUI
    IngressWS --> OverlayUI
    SyncRecorder --> Files
    MarkerExporter --> Files
    ConfigStore <--> MemberHub
    ConfigStore <--> SyncRecorder
    ConfigStore <--> MarkerExporter
    ConfigStore <--> ControlUI
```

### 3.2 关键设计原则：时间轴严格同步（防音画漂移）
多人独立音频文件后期能“一键拖进剪辑软件直接对齐”的关键在于**统一单调时钟 + 零漂移静音填充**：
1. **全局单调时钟**：插件全程使用 `os_gettime_ns()`（OBS 内部高精度单调时钟，纳秒级）作为唯一基准时间；
2. **录制起止锚点**：
   - 当 `OBS_FRONTEND_EVENT_RECORDING_STARTED` 触发时，记录 `record_start_ns = os_gettime_ns()`，启动独立多轨写入线程；
   - 当 `OBS_FRONTEND_EVENT_RECORDING_PAUSED` 触发时，暂停所有多轨写入与时间轴累计；`OBS_FRONTEND_EVENT_RECORDING_UNPAUSED` 时累加 `paused_duration_ns`，确保导出文件与 OBS 录屏画面长度误差 < 20ms；
   - 支持 `OBS_FRONTEND_EVENT_RECORDING_SPLIT_FILE`（OBS 自动分段录制时同步切分多轨音频与标记文件）；
3. **固定 48kHz / 10ms 节拍器（Master Audio Clock）**：
   - 每个正在录制的成员轨道都由一个 48,000 Hz（每 10ms = 480 帧）的环形缓冲/节拍器驱动；
   - **成员未说话、中途才进频道或网络短暂抖动时，自动写入零样本静音**；
   - 因此，无论朋友是在录屏第 1 秒还是第 40 分钟才进房说话，他的 `.wav`/`.flac` 文件从 `00:00:00.000` 开始就与录屏视频帧精确对齐！剪辑时直接全选所有音轨拖到时间轴 `00:00:00`，**完全无需手工对轨**。

---

## 4. 两大采集后端详细设计

### 4.1 后端 A：OOPZ 网页版物理纯净分轨引擎

#### 4.1.1 捕获原理（借鉴 `VoicierVoice` 并专为 OBS 精简强化）
在 `https://web.oopz.cn/*` 和 `https://oopz.cn/*` 页面加载最早时机（`document-start`）注入捕获器：
1. **WebRTC & TRTC 音轨拦截**：
   - 包装 `window.RTCPeerConnection`（监听 `track` 事件与 `addEventListener('track', ...)`）获取每个远端 `MediaStreamTrack`（`kind === 'audio'`）；
   - 监听 `window.TRTC` 实例方法及 `AudioContext.prototype.createMediaStreamSource`，补齐 TRTC/Flutter Web Audio 路由出的远端音频流；
   - 捕获后创建独立 `AudioContext`（48kHz）+ `AudioWorkletNode`（降级兜底 `ScriptProcessorNode`），**仅旁路读取 PCM，不阻断原网页播放**（同时在配置里提供可选“静音原网页，交由 OBS 监听输出”开关，防止高级用户监听产生回声）。
2. **成员身份映射（Track → UID → 昵称 / 头像）**：
   - 拦截 `window.fetch` / `XMLHttpRequest` / `WebSocket` 中的 OOPZ 频道与成员 JSON 响应（如 `persondetail`、`channel/enter`、`membersbychannels`、`detail/v1/channels`），维护本地 `uid -> {name, avatar}` 字典；
   - 结合 TRTC `remote-stream` 回调中的 `userId`、SDP `mid`/`streamId` 以及 DOM 节点辅助解析，将每个 `trackSlot (uint16)` 精准关联到好友的 `uid`、昵称和头像；
   - 过滤掉用户自己 (`selfUid`) 的回环或本地轨，确保只分轨远端好友（用户自己的麦克风由 OBS 原生麦克风源直接录制）。
3. **双形态分发（用户二选一）**：
   - **Tampermonkey 油猴脚本**（`assets/userscript/obs-oopz-capture.user.js`）：插件内置本地端点 `http://127.0.0.1:<port>/install/obs-oopz-capture.user.js`，在控制面板点击“一键安装油猴脚本”自动拉起浏览器弹出 Tampermonkey 安装页；
   - **Chrome / Edge MV3 独立扩展**（`browser-extension/`）：采用 `manifest.json` (MV3) + `"world": "MAIN"` + `"run_at": "document_start"` 直接注入同一套核心捕获脚本（零代码重复！），无需安装油猴，且带状态弹窗（Popup）显示当前连接与捕获轨道数。

#### 4.1.2 浏览器 ↔ OBS 插件 WebSocket 协议（`OOC1`）
连接地址：`ws://127.0.0.1:<port>/ws/web-bridge`（严格校验 `Origin` 仅允许 `https://web.oopz.cn`、`https://oopz.cn` 或扩展来源，防止恶意网页连接）。

- **文本帧（JSON，状态与控制）**：
  ```json
  {
    "type": "state",
    "platform": "oopz_web",
    "inVoice": true,
    "channelId": "123456",
    "channelName": "开黑房",
    "selfUid": "a1b2c3d4",
    "selfName": "我自己",
    "tracks": [
      {
        "slot": 1,
        "uid": "e5f60708",
        "name": "张三",
        "avatar": "https://...",
        "talking": true,
        "muted": false,
        "sampleRate": 48000,
        "channels": 1
      }
    ]
  }
  ```
- **二进制帧（低延迟实时 PCM，`OOC1` 固定 24 字节头 + Float32 样本）**：
  | 偏移 | 长度 | 类型 | 说明 |
  | --- | --- | --- | --- |
  | 0 | 4 | `char[4]` | Magic `"OOC1"` (`0x31434F4F`) |
  | 4 | 2 | `uint16` | `trackSlot`（与 JSON `tracks[].slot` 对应） |
  | 6 | 2 | `uint16` | `channels`（1 = 单声道，2 = 立体声交错） |
  | 8 | 4 | `uint32` | `sampleRate`（通常 48000） |
  | 12 | 4 | `uint32` | `frameCount`（单声道样本帧数，典型 480 = 10ms 或 128/256） |
  | 16 | 8 | `uint64` | `clientTimestampMs`（浏览器侧单调毫秒，用于抖动统计） |
  | 24 | `frameCount * channels * 4` | `float32[]` | Little-Endian IEEE 754 PCM `[-1.0, 1.0]` |

---

### 4.2 后端 B：OOPZ Windows 桌面客户端零风险智能分轨引擎

#### 4.2.1 采集组件
1. **官方状态通道客户端 (`DesktopOverlayWsClient`)**：
   - 纯 C++ RFC6455 客户端自动连接 `ws://127.0.0.1:10274/`（端口号支持在配置面板自定义）；
   - 自动断线重连（指数退避 1s→3s），支持无心跳静默等待（OOPZ 桌面端仅在状态变化时推送帧，超时不视为断线）；
   - 解析 `{"cmd": "members", "voice": true, "members": [{"name", "avatar", "talking", "muted"}]}`；
   - 自动排除用户自己（支持在配置界面一键勾选“哪个是我自己”，或根据本机配置过滤，避免自己开麦在客户端 `talking: true` 误判为桌面端远端声音路由）。
2. **WASAPI 进程级环回采集器 (`WasapiProcessCapture`)**：
   - 自动扫描并锁定 `Oopz.exe` 进程树（支持配置自定义进程名或手动选择 PID，兼容未来进程改名）；
   - 使用 Win10/11 官方 `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK` + `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE` 直接抓取 OOPZ 及其子进程音频（48kHz / Float32 立体声，自动重采样对齐 48kHz）；
   - 当 OOPZ 重启导致 PID 变化时，自动热重新挂载捕获会话，不中断 OBS 录制。

#### 4.2.2 零风险智能分轨与叠麦处理状态机
针对桌面端采集到的每一帧 10ms（480 samples）PCM 音频，结合当前 `ws://127.0.0.1:10274/` 活跃说话人集合 $S_{active}$（已排除用户本人）：

1. **抗截断静音挂尾（Tail Hold & Crossfade）**：
   - OOPZ 界面 `talking` 状态熄灭通常比人声尾音稍早或有 30~150ms 抖动；
   - 为每位成员维护可配置的 **挂尾保持时间（默认 350ms）** 与 **5ms 线性淡入/淡出（Anti-Click Ramp）**，彻底消除切换音轨时的“咔嗒”爆音和字尾截断；
   - 可选配置 **前向延迟补偿缓冲（Lookahead Buffer，0~150ms，默认 50ms）**，弥补 WebSocket 状态推送比音频稍慢几十毫秒的问题，让字头也不被切掉！
2. **三种实时路由状态**：
   - **情况 1：仅 1 位远端好友在说话（$|S_{active}| = 1$）**  
     → 音频 100% 路由至该好友的**独立成员音轨**（OBS 源 + 独立 WAV/FLAC 文件），其他好友轨填充静音。
   - **情况 2：2 位及以上好友同时叠麦说话（$|S_{active}| \ge 2$）**  
     → 按用户在配置界面选择的**叠麦策略**处理（默认策略 A）：
     - **策略 A（推荐，默认）**：分流到专属的 **“叠麦混音轨 (`_overlap`)”**，各独立成员轨在该时段保持静音，同时在时间轴标记中以 `[叠麦] 张三 + 李四` 高亮标出；
     - **策略 B（同时复制）**：将叠麦帧同时复制给参与叠麦的几位成员各自音轨（并做标记提示），适合习惯只在单人轨上听完整上下文的剪辑师；
     - **策略 C（主发言人优先）**：保留先开口的成员轨，后开口叠麦者标出提醒。
   - **情况 3：无远端成员标记说话但仍有音频输出（$|S_{active}| = 0$，如频道音效/伴奏/状态未就绪）**  
     → 自动路由至 **“未归属/环境音轨 (`_unassigned`)”**，确保绝对不丢任何一丝声音！
   - **总保底混音轨（可选，默认开启）**：无论路由如何，都可在独立多轨目录中额外同步保留一份完整未切分的 `00_oopz_full_mix.wav` 作为后期绝对保险底轨！

#### 4.2.3 双源协同与优先级模式（配置界面可选）
用户可在配置面板选择工作模式：
- **自动优先（推荐，默认）**：检测到网页版桥接已连入并处于语音频道时，自动优先采用**网页版物理纯净分轨**；网页版未连接时自动无缝回退到**桌面客户端智能分轨**；
- **仅网页版模式**：只消费网页版 WebSocket 音轨；
- **仅桌面客户端模式**：只消费 WASAPI + `127.0.0.1:10274`；
- **双源融合模式**：音频走网页版物理分轨，同时监听桌面端头像/状态做互补。

---

## 5. OBS Studio 插件核心模块设计

### 5.1 OBS 原生音频源 (`obs_source_info`)
注册两个 OBS 原生输入源（出现在 OBS“来源 → + 添加”菜单中）：

1. **`OOPZ 成员独立音轨` (`obs_oopz_member_source`)**
   - 标志位：`OBS_SOURCE_AUDIO`（允许用户添加多个实例，如“朋友1-张三”、“朋友2-李四”、“朋友3-槽位3”）；
   - **绑定模式（在 OBS 源属性面板 & Web 配置界面均可设置）**：
     - **按固定槽位绑定（Slot 1 ~ 16）**：例如 Slot 1、Slot 2、Slot 3、Slot 4，好友进入房间后自动按顺序或记忆规则填入槽位；
     - **按成员名称/UID 固定绑定**：永远只输出“张三”的声音，哪怕他今天第 4 个进房间也能固定落入 OBS 第 3 音轨；
   - **OBS 混音器能力**：原生支持 OBS 音量滑块、静音、音频监控、自定义滤波器（如 RNNoise 降噪、压缩器、限幅器），以及在 OBS“高级音频属性”里自由勾选输出到 **Track 1–6**！
   - **抗休眠静音保活（可选）**：无声时持续推送极轻静音包或按帧推流，确保 OBS 音轨同步时钟不断流。

2. **`OOPZ 混音 / 叠麦兜底音轨` (`obs_oopz_mix_source`)**
   - 标志位：`OBS_SOURCE_AUDIO`；
   - **可选内容模式**：
     - **全部成员总混音**：方便直接推流直播或作为 Track 1 总轨；
     - **仅未绑定槽位的其余成员**：当房间超过 4 人（OBS 原生 Track 不够分）时，前 4 人各占 1 轨，第 5~N 人自动汇入此兜底轨，绝不漏录！
     - **仅桌面端叠麦与未归属音频**：配合桌面端智能分轨模式，把叠麦部分单独送到 OBS 某条音轨。

### 5.2 OBS 录制同步与无上限独立多轨录音机 (`MultiTrackRecorder`)
完全突破 OBS 6 条音轨硬上限，支持 **无限数量成员**（2~4 人清爽，10 人开黑也毫无压力）：
- **自动跟随 OBS 录制事件**：
  - `OBS_FRONTEND_EVENT_RECORDING_STARTED`：自动创建输出会话，启动同步录音；
  - `OBS_FRONTEND_EVENT_RECORDING_PAUSED / UNPAUSED`：精确暂停/恢复，时间轴零偏移；
  - `OBS_FRONTEND_EVENT_RECORDING_STOPPED`：刷盘封装 WAV 头 / 完成 FLAC 帧尾，读取 `obs_frontend_get_last_recording()` 获取视频文件名，按规则重命名/归档到视频同目录子文件夹（如 `<录像文件名>_oopz_tracks/`）或用户指定目录；
- **独立手动录制按钮**：控制面板也支持独立于 OBS 录屏之外的“单独试录/测试导出”，方便前期调试；
- **音频格式可配置**：
  - `WAV (PCM 16-bit / 48kHz)`：体积小、所有软件 100% 兼容（默认推荐）；
  - `WAV (PCM 24-bit / 48kHz)` 或 `WAV (IEEE Float 32-bit / 48kHz)`：高动态范围无削波；
  - `FLAC (16-bit / 24-bit 无损压缩 / 48kHz)`：无损且体积比 WAV 小 50%~70%（静态链接 `libFLAC`，零外部依赖）；
  - 可选声道：单声道（人声推荐，省一半体积）或立体声；
- **输出文件命名规范**：
  ```text
  2026-12-25 20-30-00_oopz_tracks/
  ├── 00_full_mix.wav                 # （可选）OOPZ 全员保底混音轨
  ├── 01_张三.wav                      # 成员 1 独立音轨（从 00:00:00 对齐）
  ├── 02_李四.wav                      # 成员 2 独立音轨
  ├── 03_王五.wav                      # 成员 3 独立音轨
  ├── 90_overlap_mix.wav              # （仅桌面模式叠麦策略 A 时生成）多人叠麦轨
  ├── 99_unassigned.wav               # （可选）未归属/提示音轨
  ├── speakers.srt                    # 通用 SRT 说话人字幕（谁在何时说话）
  ├── speakers_audacity_labels.txt    # Audacity / 通用制表符时间轴标记
  ├── speakers_timeline.json          # 完整结构化说话人时间轴日志（毫秒级）
  └── session_manifest.json           # 本次录制元数据（关联视频路径、模式、成员列表、采样率、时长）
  ```

### 5.3 说话人标注与通用导出 (`SpeakerMarkerExporter`)
记录每个成员的每一次发言区间 `(start_ms, end_ms, member_id, member_name, source_mode, is_overlap, overlap_members[])`，自动合并小于阈值（默认 300ms）的短促停顿，过滤小于 120ms 的噪声毛刺：
1. **通用 SRT 字幕 (`speakers.srt`)**：
   - 可直接拖入**剪映、Premiere Pro、DaVinci Resolve、VLC**等任意软件作为参考字幕轨，一眼看到每一秒谁在说话；
   - 支持配置模板，例如：`[张三]` 或 `[叠麦: 张三 + 李四]`。
2. **Audacity Labels (`speakers_audacity_labels.txt`)**：
   - 标准 `start_sec\tend_sec\tlabel` 格式（如 `12.450\t18.200\t张三`），Audacity 一键 `导入 → 标签`，其他脚本工具也极易二次解析。
3. **结构化 JSON (`speakers_timeline.json`)**：
   - 包含精确到毫秒的事件流、统计摘要（每人总发言时长、发言次数、叠麦占比），便于后续自动化剪辑或接 AI 字幕校对。
4. **OBS 原生视频章节标记（可选开关）**：
   - 调用 OBS 30.2+ / 33.0.3 原生 `obs_frontend_recording_add_chapter("说话人切换: 张三")`（带防刷屏节流，如最小间隔可配 3~10 秒），直接在录出的 MKV / Hybrid MP4 里写入原生章节，播放器与支持章节的剪辑软件可直接跳转！

### 5.4 画面内可选说话人 Overlay (`/overlay`)
- 直接由插件内置本地 HTTP 服务提供：`http://127.0.0.1:<port>/overlay`；
- 在 OBS 中添加“浏览器源”并粘贴该地址即可使用（默认透明背景）；
- 特性：
  - 同时支持网页版与桌面端数据源（自动同步头像与 `talking` / `muted` 状态）；
  - 支持布局切换（横向 / 竖向 / 紧凑网格）、头像大小、圆角、发光边框颜色（按成员稳定着色）、发言浮动动画、隐藏静音/隐藏未发言成员、仅显示正在说话者、自定义字体与描边；
  - 在配置面板内提供**实时可视化样式编辑器与模拟预览**（不开 OOPZ 也能用内置 Mock 数据调好样式）。

---

## 6. 可视化配置界面与完整配置项

### 6.1 入口与架构（零 Qt ABI 冲突，颜值与稳定兼得）
为避免不同 OBS 版本间 Qt6 ABI 变动导致崩溃，插件采用 **纯 C ABI 原生内核 + 内嵌轻量 HTTP/WebSocket 现代 Web 控制台**：
1. **OBS 菜单一键直达**：在 OBS 顶部菜单 `工具 (Tools) → OOPZ 多轨捕获控制面板` 点击即可立即打开配置界面；
2. **OBS 停靠面板（Dock）集成**：面板首页提供清晰的“添加到 OBS 停靠窗口”一键复制链接（`停靠窗口 → 自定义浏览器停靠窗口`），即可直接常驻嵌入 OBS 主界面右侧/底部；
3. **OBS 原生源属性**：每个音频源右键“属性”保留全部关键配置项（绑定槽位/成员、增益、模式），不打开面板也能在 OBS 原生界面快速操作。

### 6.2 控制面板功能页签
1. **总览与实时监控（Dashboard）**
   - 连接状态指示灯：网页版桥接状态、桌面端 `10274` 状态、WASAPI 进程捕获状态、OBS 录制状态；
   - 当前活动源模式切换（自动优先 / 仅网页 / 仅桌面 / 双源融合）；
   - **实时成员卡片列表**：头像、昵称、UID、说话亮灯、静音图标、**实时独立电平表（VU Meter）**、快捷按钮（绑定到 Slot 1~16 / 设为“我自己”过滤 / 单人静音 / 单独增益）；
   - 内置 **模拟测试器（Mock Mode）**：无需真正拉朋友进房，一键生成 4 个模拟好友不同频率测试音与交替/叠麦说话事件，立即验证 OBS 混音器跳动、分轨 WAV/FLAC 生成、SRT 导出与 Overlay 动效！
2. **槽位与音轨绑定（Slots & Routing）**
   - 配置 1~16 个槽位（默认展示常用 4 个核心槽位 + 可动态增减）；
   - 支持 **记忆绑定（Remember Member）**：勾选后记住好友的 `uid` / 昵称，下次开黑自动回到固定槽位与 OBS 音轨；
   - 查看 OBS 多音轨配置指引（可视化提示如何将 Slot 1~4 分配到 OBS Track 3~6）。
3. **录制与导出设置（Recording & Export）**
   - 开关：同步 OBS 录制自动分轨录音（开启/关闭）；
   - 音频格式：WAV 16-bit / WAV 24-bit / WAV 32-bit Float / FLAC 16-bit / FLAC 24-bit；
   - 声道选择：单声道 / 立体声；
   - 附加轨道开关：生成全员保底混音轨、生成未归属轨；
   - 输出目录策略：跟随 OBS 录像同目录建子文件夹（默认） / 固定自定义目录；
   - 标记导出开关：SRT 字幕、Audacity Labels、JSON 日志、OBS 原生章节标记（含最小章节间隔与短停顿合并阈值）。
4. **采集源高级设置（Capture Settings）**
   - **网页版桥接**：一键安装 Tampermonkey 脚本按钮、一键打开 Chrome/Edge 独立扩展文件夹、端口设置（默认 `47821`）、是否静音原网页播放；
   - **桌面客户端**：`127.0.0.1:10274` 地址与端口设置、目标进程名（默认 `Oopz.exe` + 实时进程下拉选择器）、叠麦处理策略（独立叠麦轨 / 复制给所有说话人 / 主发言人优先）、静音挂尾保持时间（Tail Hold ms，默认 350ms）、前向延迟补偿（Lookahead ms，默认 50ms）、排除“我自己”的昵称设置。
5. **画面 Overlay 编辑器（Overlay Studio）**
   - 实时预览画布（支持切换亮色/暗色/棋盘格背景）、一键复制浏览器源 URL、全部外观参数实时生效并持久化。

### 6.3 配置文件持久化路径
`%APPDATA%\obs-studio\plugin_config\obs-oopz-capture\config.json`（原子写入防断电损坏，支持在界面导入/导出配置备份）。

---

## 7. 技术栈与项目目录结构

### 7.1 技术栈选型
| 模块 | 技术选型 | 选型理由 |
| --- | --- | --- |
| **OBS 插件主体** | C++20 + CMake + MSVC (VS 2022/2026 x64) | 高性能、零 GC 音频停顿、原生接入 `libobs` 与 `obs-frontend-api` |
| **OBS SDK 对接** | `obs-studio` 33.0.3 官方纯 C 头文件 + 导入库 `.lib` | 100% ABI 精确匹配，无 Qt 版本冲突，跨 OBS 30–33 兼容 |
| **桌面音频采集** | Windows SDK WASAPI Process Loopback (`audioclientactivationparams.h`) | Win10/11 原生系统 API，零驱动依赖 |
| **网络通信** | 原生 Winsock2 轻量级 HTTP/1.1 + RFC6455 WebSocket 服务端/客户端 | 无重型 Boost/OpenSSL 依赖，二进制极小、编译快、延迟 < 2ms |
| **音频编码** | 自研 IEEE/PCM WAV 写入器 + 静态链接 `libFLAC` | 零运行时 DLL 依赖，无损稳定 |
| **JSON 解析** | `nlohmann/json`（单头文件，MIT） | 行业标准、易维护 |
| **浏览器桥接** | 原生 ES2022 JS + AudioWorklet（共享核心脚本同时打包为 Tampermonkey `.user.js` 与 Chrome/Edge MV3 扩展） | 单一代码源，零维护分裂 |
| **控制面板与 Overlay** | 轻量现代 HTML5 + CSS3 + Vanilla JS（随插件 `data/` 目录分发，无 Node 运行时依赖） | 开箱即用、零构建负担、渲染流畅 |

### 7.2 代码仓库目录结构
```text
obs-oopz-capture/
├── CMakeLists.txt                       # 顶层 CMake 构建配置（支持插件编译、单元测试与打包）
├── LICENSE                              # Apache License 2.0
├── NOTICE                               # 第三方开源致谢与许可声明
├── README.md                            # 中文完整使用与安装文档（附配置图解）
├── docs/
│   └── DEVELOPMENT_DOC.md               # 本开发文档
├── third_party/
│   ├── obs-headers/                     # 官方 libobs & obs-frontend-api 头文件（来自 obs-studio 33.0.3）
│   └── nlohmann/json.hpp                # 单头文件 JSON 库
├── src/
│   ├── plugin-main.cpp                  # OBS 模块入口 (obs_module_load/unload, 工具菜单, 前端录制事件钩子)
│   ├── config/
│   │   ├── ConfigManager.h / .cpp       # JSON 配置读写、默认值、热更新通知
│   ├── core/
│   │   ├── Types.h                      # 成员、音轨、配置、说话区间核心数据结构
│   │   ├── RingBuffer.h                 # 无锁单生产者单消费者音频环形缓冲 (SPSC Lock-Free)
│   │   ├── MemberAudioHub.h / .cpp      # 统一成员注册、槽位映射、记忆绑定、电平表、混音分发
│   │   ├── DesktopSmartRouter.h / .cpp  # 桌面端智能分轨状态机（Lookahead + Tail Hold + 叠麦路由 + Anti-Click）
│   │   └── MockSignalGenerator.h / .cpp # 内置模拟好友语音与叠麦测试发生器
│   ├── capture/
│   │   ├── WasapiProcessCapture.h/.cpp  # Win10/11 WASAPI 进程级环回采集与自动重连
│   │   └── DesktopOverlayWsClient.h/.cpp# 连接 ws://127.0.0.1:10274/ 读取桌面端 OOPZ 成员/说话状态
│   ├── server/
│   │   ├── LocalServer.h / .cpp         # 内置 loopback HTTP + WebSocket 服务器（静态面板、脚本分发、OOC1 音频接收、状态推送）
│   │   └── WsCodec.h / .cpp             # RFC6455 握手、帧解析/封装、OOC1 二进制帧解码
│   ├── obs/
│   │   ├── OopzMemberSource.h / .cpp    # OBS 原生源：OOPZ 成员独立音轨 (obs_source_info)
│   │   └── OopzMixSource.h / .cpp       # OBS 原生源：OOPZ 混音/叠麦兜底音轨 (obs_source_info)
│   └── export/
│       ├── WavWriter.h / .cpp           # 16/24-bit PCM & 32-bit Float WAV 实时流式写入器
│       ├── FlacWriter.h / .cpp          # 16/24-bit 无损 FLAC 流式写入器（基于 libFLAC）
│       ├── MultiTrackRecorder.h / .cpp  # 48kHz 主节拍对齐、Pause/Unpause 同步、无上限分轨落盘
│       └── SpeakerMarkerExporter.h/.cpp # SRT、Audacity Labels、JSON 日志与 OBS 章节标记导出
├── data/                                # 安装到 OBS plugin data 目录的静态资源
│   ├── locale/
│   │   ├── zh-CN.ini                    # OBS 原生简体中文界面本地化
│   │   └── en-US.ini                    # OBS 原生英文界面本地化
│   ├── web/
│   │   ├── index.html                   # 可视化配置与实时监控控制面板
│   │   ├── app.js / style.css
│   │   ├── overlay.html                 # 画面内说话人 Overlay
│   │   └── overlay.js / overlay.css
│   └── userscript/
│       └── obs-oopz-capture.user.js     # Tampermonkey 一键安装油猴脚本
├── browser-extension/                   # 免油猴 Chrome / Edge MV3 独立扩展
│   ├── manifest.json
│   ├── injected-core.js                 # 与油猴脚本同源的核心 OOPZ WebRTC/TRTC 捕获器
│   ├── popup.html / popup.js / popup.css
│   └── icons/
├── tests/                               # 独立单元测试与协议/同步自测套件
│   ├── test_ws_codec.cpp                # RFC6455 & OOC1 二进制协议解析测试
│   ├── test_smart_router.cpp            # 桌面端智能分轨、Lookahead、Tail Hold、叠麦策略测试
│   ├── test_recorder_export.cpp         # WAV/FLAC 输出完整性、静音时间轴对齐、SRT/Labels/JSON 格式测试
│   └── test_member_hub.cpp              # 槽位分配、记忆绑定、超过 4 人大房间兜底路由测试
└── scripts/
    ├── fetch_obs_sdk.ps1                # 自动准备 OBS 33.x 头文件与本机 obs.lib/obs-frontend-api.lib
    ├── build.ps1                        # 一键编译插件 + 运行测试 + 打包 Release ZIP
    └── install_to_obs.ps1               # 一键安装/卸载到本机 OBS Studio（支持 Steam 版 & 标准版）
```

---

## 8. 开发里程碑与验收标准

### 里程碑拆解
1. **阶段 1：工程骨架与 OBS SDK 对接**
   - 搭建 CMake + MSVC 构建系统，获取官方 `obs-studio 33.0.3` 头文件与导入库；
   - 实现最小可加载 OBS 插件 DLL，验证在本机 OBS 33.0.3 成功加载无报错、出现中文工具菜单与两个原生音频源。
2. **阶段 2：核心路由、内置服务器与 OBS 音频源**
   - 完成 `RingBuffer`、`MemberAudioHub`、`LocalServer`（HTTP + RFC6455 WS + `OOC1` 解析）；
   - 完成 `OopzMemberSource` 与 `OopzMixSource` 实时向 OBS 推送 48kHz Float32 PCM；
   - 完成 `MockSignalGenerator` 验证 4 路模拟好友进入 OBS 混音器独立跳动。
3. **阶段 3：网页版 OOPZ 双形态桥接**
   - 完成核心 OOPZ WebRTC/TRTC/API 拦截捕获脚本（`AudioWorklet` + `uid`/昵称/头像解析 + `OOC1` 推流）；
   - 输出 **Tampermonkey 油猴脚本**（支持控制面板一键安装）与 **Chrome/Edge MV3 独立扩展**。
4. **阶段 4：Windows 桌面端零风险智能分轨**
   - 完成 `DesktopOverlayWsClient`（连接 `ws://127.0.0.1:10274/` 自动重连与解析）；
   - 完成 `WasapiProcessCapture`（进程级环回采集与 PID 变化热重挂）；
   - 完成 `DesktopSmartRouter`（Lookahead 补偿 + Tail Hold 防截断 + 5ms 淡入淡出 + 三种叠麦策略）。
5. **阶段 5：同步多轨录制与说话人标注导出**
   - 完成 `WavWriter`（16/24/32f）、`FlacWriter`（静态 `libFLAC`）、`MultiTrackRecorder`（严格跟随 OBS Start/Pause/Unpause/Stop/Split）；
   - 完成 `SpeakerMarkerExporter`（SRT + Audacity Labels + JSON + OBS 原生 Chapter Markers）。
6. **阶段 6：可视化配置控制面板与画面 Overlay**
   - 完成现代暗色风格控制面板（实时电平表、拖拽/下拉槽位绑定、录制/采集/叠麦全部开关、Mock 模拟自测、油猴一键安装、扩展打开指引）；
   - 完成画面说话人 Overlay 与样式实时编辑器。
7. **阶段 7：全链路测试、本机 OBS 33.0.3 实测与 GitHub 开源发布**
   - 运行全部 C++ 单元测试；
   - 安装到本机 Steam 版 OBS 33.0.3，启动真实 OBS 验证插件加载日志、音频源渲染、Mock 模拟录制产物（核验多轨 WAV/FLAC 时长精度与波形内容、SRT/Labels/JSON 格式正确性）；
   - 完善 `README.md`、`LICENSE`、`NOTICE`，提交 Git 仓库，推送至 GitHub，创建 `v1.0.0` Git Tag 与 GitHub Release（附打包好的插件 ZIP + 扩展包），并设置仓库 Topics 标签。

### 关键验收指标
- **加载稳定性**：OBS Studio 33.0.3 启动日志显示 `obs-oopz-capture.dll` 加载成功，无警告/崩溃，关闭 OBS 时干净卸载无进程残留；
- **音频同步精度**：独立多轨 WAV/FLAC 文件总时长与 OBS 录屏时长误差 ≤ 30ms（包含暂停/恢复场景）；
- **分轨隔离度**：网页版模式（及 Mock 模拟测试）下，多路同时发声时各成员轨道相互串音为 **0（完全静音）**；桌面端模式下单人发言准确落入对应成员轨、多人叠麦按所选策略准确分流并写入叠麦标记；
- **大房间兼容性**：模拟 6~8 位好友同时在线时，前 N 位正常映射 OBS 音频源，其余自动进兜底轨，独立多轨文件完整输出全部 8 人独立文件不丢失；
- **导出格式可用性**：导出的 `.wav`/`.flac` 可被标准解码器完整读取，`.srt` 符合标准时间码规范，`_audacity_labels.txt` 符合 `start\tend\tlabel` 规范，`.json` 结构合法。

---

## 9. GitHub 开源发布计划

完成全部开发与实测验收后执行开源发布：
1. **仓库命名建议**：`obs-oopz-capture`（最终仓库名与账号归属将在推送前与你核对）；
2. **版本标签（Git Tag & Release）**：`v1.0.0`，Release 附件包含开箱即用的 `obs-oopz-capture-v1.0.0-windows-x64.zip`（内置 OBS 插件 DLL、静态资源、一键安装脚本、油猴脚本、Chrome/Edge 扩展包）；
3. **GitHub 仓库标签（Topics）**：`obs-studio`, `obs-plugin`, `oopz`, `audio-capture`, `multitrack-recording`, `webrtc`, `wasapi`, `cpp`, `windows`, `voice-chat`。
