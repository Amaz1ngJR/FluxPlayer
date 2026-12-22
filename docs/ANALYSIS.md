# FluxPlayer 架构纵览

## 1. 一分钟看懂播放架构

FluxPlayer 的播放核心采用 C++17 和多线程架构。**主线程决定播什么、何时画；Worker 负责读包和解码；音频设备决定声音实际播到哪里。** 网页解析可启动独立的 yt-dlp 子进程。下图实线表示调用或数据传递，虚线表示时钟反馈，不是目录依赖图。

```mermaid
flowchart TB
    Entry["main：GUI / CLI"] --> H["PlaybackHost 主循环"]
    H -->|tick / finishTick| P["Player 会话门面"]
    UI["Controller / Lua 皮肤"] -->|播放命令| P
    P -->|启动 / 定位| D["DemuxWorker 读包、分流"]
    D -->|视频包| V["视频解码 → 视频帧队列"]
    D -->|音频包| A["音频解码 → AudioTempo → PCM 队列"]
    V --> P
    P -->|VideoScheduler 选帧后交付帧引用| H
    H --> R["主线程：GLRenderer 绘制，Window 交换缓冲"]
    R -->|定位后确认目标画面| P
    P -->|定位后控制音频恢复| O
    A --> O["AudioOutput 设备回调"]
    O -.->|提交区间与设备延迟| S["AVSync 主时钟"]
    S -.->|决定等待、显示或丢帧| P
```

| 想弄清什么 | 先抓住这个区别 | 详读 |
| --- | --- | --- |
| 谁在驱动谁？ | `Player::run()` 委托 `PlaybackHost` 驱动每轮播放，UI 与视频呈现共用主线程 | §3–5 |
| 卡在哪里？ | `PacketQueue` 存压缩包，`FrameQueue` 存解码结果。上游空和下游满是两种不同的等待 | §6 |
| 拖动后为何不能直接显示？ | 命令执行、输入定位、目标帧提交和实际呈现是不同时间点 | §7 |
| 为什么不能拿解码 PTS 当进度？ | 已解码不等于已播放。有音频时看设备提交覆盖；无音频时改用外部时钟 | §8–10 |
| 谁能修改会话状态？ | Worker 通过端口报告进度，控制线程负责设备启停与会话切换 | §16 |

**运行分工不等于单向依赖。** `Controller` 调用 `Player`，后者持有宿主并授予 `PlaybackHost` 友元访问权。窗口、快捷键和 GL 操作集中在 UI 侧，不表示整个 Player 已可脱离 UI 单独链接。

---

## 2. 模块地图

| 模块 | 关键类型 | 职责 | 主要运行线程 |
| --- | --- | --- | --- |
| `src/main.cpp` | `main`、`playMediaCli`、`playMediaShared` | 参数分派；GUI 共享窗口循环；观看历史记录 | 主线程 |
| `ui/` | `UiContext`、`Window`、`PlaybackHost`、`PlaybackShortcuts`、`Controller`、各 Screen | 窗口循环、输入映射、绘制、截图与交换缓冲 | 主线程 |
| `ui/FluxUI/` | `Widget`/`Container`/`DrawCommand`、`IFluxUIBackend`、`ImGuiBackend` | 后端无关的保留式 UI 树与绘制命令；ImGui 是唯一渲染后端实现 | 主线程 |
| `ui/` 皮肤 | `SkinManager`、`LuaSkinLoader`、`LuaSkinRuntime`、`Skin`、`SkinRenderer`、`SettingsSchema`、`UiLanguage` | `<id>.lua` 皮肤发现/沙箱/热重载；`ui.getData` 数据注入与白名单 action 落地 | 主线程 + 热加载监听线程 |
| `core/` | `Player`、`PlaybackSession`、`SeekState`、`SeekCoordinator`、`VideoScheduler` | 生命周期、会话资源、单轮命令处理、定位与选帧决策 | 控制线程；另有设备回调与 Worker 进度报告 |
| `core/` | `CommandQueue`、各 `*Command` | UI→控制的串行化入口（Seek/Pause/Resume/Stop/变速/画质/录制） | 投递任意线程，执行主线程 |
| `core/` | `StateManager` | 状态机与状态变化回调 | 控制线程 |
| `core/` | `DemuxWorker`、`PacketQueue` | 读包、包路由、背压、seek 协议、直播重连、DASH 重启、录制分发 | demux 线程 |
| `core/` | `DecodeWorker`、`FrameQueue` | 每路独立解码循环；私有帧转换后按 serial/epoch 提交；keep-last 与消费凭证 | 视频/音频解码线程 |
| `core/` | `AVSync`、`ClockController`、`LiveLatencyTracker`、`PTSNormalizer` | 主时钟（音频/外部）、有效 PCM 覆盖插值、显式 seek 目标、直播 PTS 归一化 | 控制线程 + 回调线程（锁保护） |
| `core/` | `QueueManager`、`MediaInfo`、`RecordingService` | 四队列生命周期；只读媒体快照；录制请求、分发与写线程管理 | 控制线程 / demux / 写线程 |
| `decoder/` | `Demuxer`、`VideoDecoder`、`AudioDecoder`、`Frame` | FFmpeg 封装：输入打开与流参数、send/receive 解码、帧格式转换 | demux / 解码线程（各自独占） |
| `renderer/` | `GLRenderer`、`VideoPipeline`、`Shader`、`RenderTarget`、`HardwareFrameInterop`、`DisplayGeometry`、`PictureSettings`、`ColorInfo` | 软件 YUV 上传与硬件零拷贝互操作；离屏合成（缩放/HDR/画质）；呈现几何 | 主线程（GL 上下文） |
| `audio/` | `AudioOutput` | 平台音频设备（macOS AudioQueue / Windows waveOut / Linux ALSA），S16 回调 | 设备回调或音频输出线程 |
| `subtitle/` | `SubtitleDecoder`、`SubtitleManager` | 内嵌文本字幕解码与索引 | demux 线程解码，UI 线程按播放时间查询 |
| `video/` | `FrameInterpolator` | 慢放中间帧生成 | 控制线程 |
| `recorder/` | `Recorder` | 转封装录制（AAC/.m4a、视频 remux、PCM/.mka） | 每个录制输出独立写线程 |
| `utils/` | `Config`、`Logger`、`HistoryStore`、`AtomicFile`、`PathUtils`、`Timer`、`FrameRateUtils` | 配置热重载、日志、历史、原子文件写入、路径与时间工具 | 任意（内部加锁） |
| `utils/` | `MediaSource`、`BrowserCapture`、`StreamExtractor`、`WebPlaybackDataParser`、`HlsStreamResolver`、`MediaSourceResolver`、`CookieStore`、`WebLogin`、`BrowserRefresh` | 来源判定；网页捕获与登录；yt-dlp 提取；HLS 主清单解析；过期地址刷新 | Opening 准备线程 / 浏览器线程 |
| `utils/` | `DashMerger` | DASH 分轨交错投递 AVPacket | 合并线程 |
| `utils/` | `Downloader`、`VideoMerger`、`VideoFramePreviewer` | 下载/实时保存；多文件合并；拖动预览解码 | 各自工作线程 |
| `utils/` | `VideoSuperResolutionExporter`、`RealESRGAN`、`SR*` | 离线超分：ONNX Runtime 推理、解码/色彩/音频/原子提交流水线 | 导出工作线程 |

### 核心对象所有权

```mermaid
classDiagram
    class Player
    class CommandQueue
    class StateManager
    class ClockController
    class AVSync
    class QueueManager
    class PacketQueue
    class FrameQueue
    class DemuxWorker
    class DecodeWorker
    class Demuxer
    class VideoDecoder
    class AudioDecoder
    class GLRenderer
    class AudioOutput
    class RecordingService
    class SubtitleManager

    Player *-- CommandQueue : 命令队列
    Player *-- StateManager : 状态机
    Player *-- PlaybackHost
    PlaybackHost *-- GLRenderer
    PlaybackHost ..> Controller : 借用
    PlaybackHost --> Window : CLI 独占或 GUI 借用
    Player *-- SeekState
    Player ..> SeekCoordinator
    Player ..> VideoScheduler
    Player *-- PlaybackSession
    PlaybackSession *-- ClockController
    PlaybackSession *-- QueueManager
    PlaybackSession *-- DemuxWorker
    PlaybackSession *-- DecodeWorker : 视频和音频各一
    DemuxWorker ..> DemuxPorts
    DecodeWorker ..> DecodePorts
    PlaybackSession *-- Demuxer
    PlaybackSession *-- VideoDecoder
    PlaybackSession *-- AudioDecoder
    PlaybackSession *-- AudioOutput
    PlaybackSession *-- RecordingService
    RecordingService *-- Writer : 按输出创建
    PlaybackSession *-- SubtitleManager

    ClockController *-- AVSync
    QueueManager *-- PacketQueue : 视频 / 音频各一
    QueueManager *-- FrameQueue : 视频 / 音频各一
    DemuxWorker ..> Demuxer : 独占读
    DecodeWorker ..> VideoDecoder : 视频路独占解码
    DecodeWorker ..> AudioDecoder : 音频路独占解码
```

---

## 3. 线程模型

下图是完整音视频会话的五个执行角色，不是进程的固定线程数。纯音频不启动视频解码，无音频播放分支时不需要设备回调，静态图片不启动读包和解码 Worker。DASH 合并线程可直接为解复用供数；打开准备、下载、合并、超分等按需运行。

```mermaid
flowchart LR
    UI["Controller / 快捷键 / 皮肤 action"] -->|"post 命令"| CQ[("CommandQueue")]

    subgraph MAIN["主线程（UI + 控制线程）"]
        Pump["Player.tick<br/>pumpCommands 串行执行"]
        Render["PlaybackHost<br/>绘制、交换缓冲、轮询事件"]
    end
    CQ --> Pump

    subgraph DEMUX["demux 线程"]
        DW["DemuxWorker::run<br/>读包 · 路由 · 背压 · seek · 重连"]
    end

    subgraph VDEC["视频解码线程"]
        VD["DecodeWorker(Video)"]
    end

    subgraph ADEC["音频解码线程"]
        AD["DecodeWorker(Audio)"]
    end

    subgraph ACB["平台音频回调线程"]
        AO["AudioOutput 回调<br/>FrameQueue::renderAudio"]
    end

    VPQ[("video PacketQueue")]
    APQ[("audio PacketQueue")]
    VFQ[("video FrameQueue<br/>keep-last")]
    AFQ[("audio FrameQueue")]

    Pump -->|postSeek| DW
    DW -->|av_packet_clone| FIFO["有界录制队列"] --> W["独立写线程"]
    DW --> VPQ --> VD --> VFQ --> Render
    DW --> APQ --> AD --> AFQ --> AO
    AO -->|"提交 PCM 覆盖"| SYNC["AVSync"]
    Render -->|"start / pause / pauseAndFlush"| AO
```

常见的跨线程协作机制：

| 手段 | 载体 | 使用场景 |
| --- | --- | --- |
| 命令队列 | `CommandQueue`（互斥 + move 指针） | 播放中暂停、定位、变速等请求 |
| 包/帧队列 | `PacketQueue`/`FrameQueue`（内部互斥 + 条件变量 + serial/epoch） | demux → 解码 → 渲染/音频回调 |
| 状态发布 | `std::atomic` 字段、`getStats()`、`RecordingStatus` | 查询时间、队列深度、录制进度；分开读取多个原子字段不保证得到同一时刻的快照 |
| 临界区 | `audioCallbackMutex_`、`seekMutex_` | 将多个字段的更新与回调、取走定位请求等操作串行化 |
| 身份校验 | `requestId` / `generation` / `serial` / `ReadToken` | 过期结果不覆盖新状态；flush 后的旧凭证失效 |

线程契约（违反即数据竞争）：

- `start/join` 只在控制线程调用；join 可能处于 EOF 停泊态的 Worker 前必须先 `abortQueues=true`，否则死锁。
- `close()` 不依赖下一轮执行 StopCommand。先停设备回调，再 abort 队列并 join 播放 Worker，之后才能替换会话资源。录制停止接收并排空，宿主负责 GL 清理，旧命令不带入新会话。
- 网络 I/O 只在所有者线程执行（demux/打开准备/下载），完成时校验请求身份；不跨线程 `close` 活跃输入强行解除阻塞。
- 音频回调只做队列锁内 S16 复制与覆盖登记，不调用 FFmpeg `ref/unref`，不分配内存。
- 配置读取用 `Config::read(field)` 单字段快照；渲染线程不逐帧读 Config。

---

## 4. 启动与界面导航

`main()` 按参数分派三条互斥路径，GUI 路径全进程只创建一个 `UiContext`（窗口、ImGui 上下文、字体 atlas 常驻），界面之间只切换内容，不重建窗口。

```mermaid
flowchart TD
    Main["main() 参数分派<br/>Config.load → Logger → SkinManager → glfwInit"] -->|"--sr-export"| SRE["VideoSuperResolutionExporter<br/>无窗口离线导出 · SIGINT 可取消"]
    Main -->|"带媒体路径"| CLI["playMediaCli<br/>PlaybackHost 自建窗口 + Controller"]
    Main -->|"无参数"| UIC["UiContext.init()<br/>全进程共享窗口"]

    UIC --> Loop{"loop: !ui.shouldClose()"}
    Loop --> Home["HomeScreen.run()"]

    Home -->|"openSettings"| Settings["空壳 Controller<br/>settingsOnly（只画设置面板）"]
    Home -->|"openMerge"| Merge["MergeScreen"]
    Home -->|"openSuperResolution"| SRUI["SuperResolutionScreen"]
    Home -->|"shouldQuit"| Exit["退出"]
    Home -->|"mediaPath"| Opening["OpeningScreen.run(path)<br/>后台提取 + 输入探测 · 前台 splash"]

    Opening -->|"cancelled / 打开失败"| Home
    Opening -->|"success"| Play["playMediaShared<br/>play → recordHistory → Controller.init(ui)<br/>Player::run → PlaybackHost::run"]

    Play -->|"ESC / EOF / 窗口关闭"| Back["updatePosition → Controller.destroy<br/>Player.close（共享窗口不销毁）"]
    Back --> Home
    Settings --> Home
    Merge --> Home
    SRUI -->|"返回 mediaPath"| Opening
```

GUI 下 `UiContext` 拥有窗口，`open(path, externalWindow)` 将借用的窗口交给 `PlaybackHost`；CLI 下宿主用 `ownedWindow_` 独占窗口。`main` 持有 `Controller`，宿主只借用。

---

## 5. 媒体来源解析与打开

打开阶段把用户输入变成可播放的「输入 + 播放拓扑」。GUI 路径中，`OpeningScreen` 可在后台调用 `prepareOpenInput()`，主线程绘制等待界面，准备结束后调用 `player_.open(mediaPath, w)` 安装组件。CLI 直接调用 `player.open(mediaPath)`，不经过 `OpeningScreen`。开始播放后的网络读包仍在输入侧执行。

```mermaid
flowchart TD
    Input["用户输入<br/>本地路径 / URL"] --> Kind{"来源类型"}

    Kind -->|"静态图片"| Image["openImageFile<br/>单帧入队 · 无 Worker · keep-last 常驻"]
    Kind -->|"本地文件 / 直链 / RTSP / RTMP"| DemuxOpen["Demuxer::open<br/>headers · Cookie · 保护模块 · 超时"]
    Kind -->|"网页视频"| Capture["BrowserCapture<br/>WebView2 / WKWebView 观察媒体请求"]

    Kind -->|"网页：选择提取或使用已保存的 Cookie"| Ytdlp["StreamExtractor<br/>yt-dlp JSON"]
    Capture --> ES["ExtractedStream<br/>URL · headers · cookies · 画质列表 · DASH/直播标记 · 元数据"]
    Ytdlp --> ES

    ES --> HLS["HlsStreamResolver<br/>主清单 → 画质列表"]
    ES --> Refresh["MediaSourceResolver<br/>签名过期 → 同画质刷新"]
    ES -->|分离轨| Dash["DashMerger<br/>双路并行打开 → 轨道快照"]
    ES -->|单路| DemuxOpen

    HLS --> DemuxOpen
    Dash --> DashOpen["Demuxer::openDash<br/>复制轨道描述和时长"]
    Dash --> DirectSeek["打开 / 切换画质 / Seek<br/>双轨验证 → 有界 AVPacket 队列"]
    DirectSeek -->|复用轨道描述，按原时间基送包| PacketRead["Demuxer::readPacket"]

    DemuxOpen --> Install["Player::open 安装事务<br/>拓扑确定 → 建组件 → 快照 MediaInfo"]
    DashOpen --> Install
    Install --> Topo{"播放拓扑"}
    Topo -->|"视频 + 音频"| Full["双 DecodeWorker + AudioOutput<br/>音频主时钟"]
    Topo -->|"仅视频 / 音频设备失败"| Fallback["拆音频播放分支<br/>外部主时钟"]
    Topo -->|"纯音频"| Cover["loadCoverImage<br/>封面 + 音频设备"]
```

画质切换（网页视频）是同一套机制的事务版：主线程 `switchQuality()` 接单 → 后台候选准备（最新目标胜出，旧候选作废）→ 控制线程在 Pause 事务里 `installQualityStream` 整体替换输入并重启 Worker，播放位置由 seek 目标保持。

---

## 6. 播放数据流

```mermaid
flowchart LR
    Demuxer["Demuxer<br/>av_read_frame"] --> DW["DemuxWorker 线程<br/>路由 · 背压 · seek · 重连"]

    DW --> VPQ[("video PacketQueue")]
    DW --> APQ[("audio PacketQueue")]
    DW --> SUB["字幕包同步解码<br/>SubtitleDecoder → SubtitleManager"]
    DW --> REC["RecordingService<br/>引用包入队"] --> Writer["独立线程串行写入 Recorder"]

    VPQ --> VDec["视频 DecodeWorker"]
    APQ --> ADec["音频 DecodeWorker"]

    VDec --> VFQ[("video FrameQueue<br/>keep-last")]
    ADec --> Tempo["AudioTempo · 保持音调变速"] --> AFQ[("audio FrameQueue")]

    VFQ --> Main["主线程渲染<br/>GLRenderer"]
    AFQ --> CB["平台音频回调<br/>renderAudio"]
```

关键语义：

- **serial / epoch 隔离时间线**：每次 flush（seek/重连）包队列 serial 自增、帧队列 epoch 自增。解码线程在格式转换前捕获 `outputTag`，提交时校验；消费侧用 `peekRef(frame, token)` 拿独立引用，`consume(token)` 在锁内校验身份——flush 后的旧凭证不能消费新队列。
- **EOF 停泊**：`demuxFinished_`、`videoDrainedEof_`、`audioDrainedEof_` 分别记录。demux 读到 EOF 向各包队列投 null 包；解码线程 drain 完残留帧后不退出，而是设标志停泊在 `PacketQueue::get()` 等 seek 唤醒。线程真正退出只发生在 abort/`shouldQuit_`，这也是 join 必须 abort 的原因。
- **背压**：两路独立解码，但共享一个读包线程。视频帧队列满时，音频仍可消耗已有缓存；若包积压触发 demux 的硬上限，读包也会停，音频就可能断供。软水位还要检查两路是否都有足够缓存。
- **直播追赶**：首包前丢弃 IDR 之前的视频包追到最新帧；`PTSNormalizer` 统一首帧基准、处理回绕与 reset，由两路解码线程共享（内部互斥）；`LiveLatencyTracker` 维护源时间域延迟。
- **静态图片 / 纯音频**：图片模式不建 Worker，首帧入队后靠 keep-last 常驻；纯音频模式不建视频 Worker，`hasVideoStream_=false` 参与 EOF/seek 判定。

---

## 7. 控制流与状态机

`open / play / run / close` 由宿主直接调用。播放期间，暂停、定位等请求进入 `CommandQueue`。`pumpCommands()` 在主循环中取出一批命令，释放队列锁后串行执行，再检查画质候选、Seek 进度及设备错误。**入队不等于执行，更不等于画面已更新**；本轮取出后新投递的命令要等下一轮。

```mermaid
flowchart LR
    U["Controller / 快捷键 / 皮肤 action"] -->|"player.seek() / pause() / ..."| Post["CommandQueue::post"]
    Post --> Q[("CommandQueue")]
    Q --> Pump["主线程 pumpCommands<br/>drain → execute（串行）"]

    Pump --> C1["SeekCommand → seekInternal"]
    Pump --> C2["Pause / ResumeCommand"]
    Pump --> C3["StopCommand"]
    Pump --> C4["SetSpeedCommand"]
    Pump --> C5["SwitchQualityCommand"]
    Pump --> C6["Start / StopRecordingCommand<br/>→ RecordingService"]
```

**主要状态迁移**（`StateManager`）。`STOPPED` 也表示已打开、尚未起播，不能据此判断资源已经释放。图中省略重复打开和部分错误分支。

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> EXTRACTING : open 网页视频
    EXTRACTING --> OPENING : 提取 / 输入准备完成
    IDLE --> OPENING : open 本地或直链
    EXTRACTING --> ERRORED : 提取失败
    OPENING --> STOPPED : open 成功
    STOPPED --> PLAYING : play()
    PLAYING --> PAUSED : pause
    PAUSED --> PLAYING : resume
    PLAYING --> STOPPED : stop
    PLAYING --> IDLE : 非循环自然结束后宿主 close
    PAUSED --> STOPPED : stop
    OPENING --> ERRORED : 打开失败
    PLAYING --> ERRORED : 输入 / 设备错误
    STOPPED --> IDLE : close
    ERRORED --> IDLE : close
```

### 7.1 拖动预览与精确定位

`ImGuiBackend` 将 `playerSeek` 的拖动和释放分成两种事件。拖动期间，`previewSeek` 只更新预览位置。`Controller` 用独立的 `VideoFramePreviewer` 异步读取缩略图，不移动主输入。时长必须已知；网络来源只接受 HTTP(S) 直链，去掉查询串和片段后路径须以 `.mp4` 结尾。每次最多一个请求在途，间隔至少 150 ms，且目标变化至少 0.1 秒。返回结果须匹配请求编号和来源才可更新纹理。

释放滑块时，`widgetChanged` 在窗口仍有焦点时把归一化进度换算成秒，交给 `Player::seek()`。同一批连续的 `SeekCommand` 只执行最后一条，不跨越暂停等其他命令合并。预览图不参与主流对齐；目标画面等待达到 180 ms 时，`showSeekIndicator()` 才向皮肤报告等待状态。

### 7.2 Seek 协议与音频恢复

下图为播放中的双轨点播成功路径。`postSeek()` 由主线程同步调用，真正的输入定位在 demux 线程执行。`PlaybackHost` 与 `Player` 在同一主线程，这里分列以区分呈现与控制职责。

```mermaid
sequenceDiagram
    autonumber
    participant UI as Controller
    participant P as Player 控制线程
    participant Dev as AudioOutput
    participant D as DemuxWorker
    participant V as 视频解码线程
    participant A as 音频解码线程
    participant H as PlaybackHost

    UI->>P: post(SeekCommand)
    P->>P: pumpCommands → seekInternal，先阻止音频恢复
    P->>Dev: pauseAndFlush()
    Dev-->>P: 设备缓存已清空
    P->>P: SeekState::begin 分配 requestId，startSeekToTarget
    P->>D: postSeek(target, requestId)
    D->>D: 同一锁内发布 pending、推进 generation、flushAll
    D-->>P: 返回，尚未完成输入定位
    D->>D: 读包线程取走请求并定位
    D-->>P: SeekState::markDemuxReady(requestId)
    par 视频路径
        V->>V: 筛选并提交目标帧
        V-->>P: markSeekVideoAligned，目标帧已入队
        P-->>H: 选出当前请求的目标帧
        H->>H: 绘制目标帧并调用 swapBuffers
        H->>P: markPresented(generation)，复核恢复条件
    and 音频路径
        A->>A: 裁去目标前采样，处理倍速并入队
        A-->>P: markAudioPrerolled，PCM 可供消费
    end
    P->>P: checkSeekProgress 检查设备清空确认与 canResumeAudio
    P->>Dev: 仍在播放且两路就绪，解除门控并恢复设备
    Dev-->>P: 首段有效 PCM 提交 → markSeekAudioAligned
    P->>P: checkSeekProgress → SeekCoordinator::evaluate
```

- **入队与呈现**：`videoAligned` 只表示目标帧已入队，`videoPresented` 才表示宿主已交换目标画面。`audioPrerolled` 表示已有可消费的 PCM，`audioAligned` 在正常播放路径上由有效提交确认。若把后者作为恢复设备的前提，设备将一直等不到第一次提交。
- **过期与失败**：`requestId` 标识定位请求，读包代际、包 serial 和帧 epoch 分别保护在途读取与队列内容。呈现确认也必须匹配当前代际。设备清缓存失败则进入 `ERRORED`，不发布新代际。
- **暂停与缺轨**：暂停时允许更新画面，保留待播 PCM，恢复播放后才放行。纯音频或视频已耗尽时不等画面；纯视频不等 PCM。音频先耗尽而视频仍在继续时，切换到外部时钟。已确认的流尾与暂时缺包分别处理。
- **测量边界**：`seekInternal()` 会预写 `lastRenderedPTS_`，不能用它证明画面已经更新。探针分别记录入队、交换缓冲与有效 PCM 提交，验收方法见 §16.4。

### 7.3 网页点播的定位路径

**HLS**：`HlsStreamResolver` 在后台解析点播清单。可验证的静态清单可以从目标分片构建候选输入，复用初始化段并校验时间轴。直播、滑动窗口和不支持的清单不能套用这个索引。`HlsSeekDeadline` 限制准备与恢复耗时，失败时由控制路径决定重试或回到原生定位。

**DASH**：分离轨按以下顺序尝试复用，前一条不满足时才重建输入。

1. `Player` 尝试在已排队的帧或压缩包覆盖范围内前跳。`DashPacketSource::rewind` 还能从当前输入的连续历史中回放，要求视频关键帧、DTS 和音频覆盖同时成立。
2. `DemuxWorker` 创建私有候选。`DashMerger` 并行打开两轨、定位并读取首包，保留原时基；`DashSeekIndex` 的平坦 sidx v0/v1 只作提示，首包 PTS 和独立访问点不匹配时按原目标重新定位。
3. 视频先就绪时，已验证的压缩包可交给原 `DecodeWorker` 预滚。`PacketQueue` 暂缓目标帧提交，直到双轨验证通过；候选失败、被抢占或停止时使临时代次失效。已预送的包仍经过历史与录制路径，不重复送解码器。
4. 同一媒体会话可复用网络资源，但不共享 AVIO 游标和解封装上下文。`DashPacketSource` 直接投递 `AVPacket`，无需中间 MKV 或 IPC 管道。

| 层次 | 作用与边界 |
| --- | --- |
| `DashHttpPool` | macOS / Windows 上符合条件的 yt-dlp 直连 HTTPS 点播按轨维护两个连接槽。初始探测和定位优先槽 0，视频续读优先槽 1。代理及不支持的请求回退 FFmpeg。 |
| `DashRangeStream` | 每个读取器一个在途窗口。已知总长时按完整的 32 KiB 块交付，最后一块等待请求成功。新定位期间旧播放暂缓读取，取消或失败后解除等待。 |
| `Mp4RangeCache` | 每轨 32 MiB，最多保护四个定位区间，每个不超过 4 MiB，保护区计入原预算。URL、请求头或 Cookie 改变时不复用旧会话缓存。 |
| `DashPacketSource` | 候选间不共享包队列。历史保留最多 2048 包、12 MiB，与网络压缩块缓存独立。 |
| `HotGop` / `HardwarePreroll` | 短尾解码结果与压缩块是不同层次。压缩数据全部命中仍可能需要恢复参考链。AVC 预滚仅在确认目标前非参考切片时省略提交，保留完整回放链，不据耗时切换软硬解。 |

排查回跳先看 `DASH_GOP` 的 `full` 和 `fetched`，再对比 `SEEK_PROFILE` 的 `packetWaitMs` 与 `hardwareMs`。`DASH_HTTP` 包括后台续读，不能直接相加为定位耗时。详见[探针与对照方法](../tests/integration/README.md)。

### 7.4 长 GOP 定位与倍速追赶

点播定位需要从可解码的位置向前解码。`VideoDecoder::canSkipDuringSeek()` 仅对具有有效 PTS、远离目标的 H.264/HEVC 非关键包允许跳过非参考帧；目标前至少保留 0.5 秒的正常解码区间。未到目标的画面在格式转换前丢弃。预解码 PTS 持续推进时，`DecodeWorker` 可在有限时间内重置对齐计时器。对齐预算不是端到端耗时上限，参考帧密集或网络读取慢时仍需等待。

倍速播放不重新定位输入。音频解码线程按 `playbackRate_` 处理 PCM，视频调度按主时钟选择到期画面。点播快放持续落后时，解码线程可通过 `PacketQueue::skipToKeyframe()` 从已缓存的关键帧追赶，不移动音频位置。慢放可由 `FrameInterpolator` 生成中间帧。

**循环播放**：EOF 后 `handleLoopRestart()` 等解码 drain、清队列、seek 回起点、重启 Worker；用户 Stop 置 `userStopped_` 不重启。

---

## 8. 时钟与音视频同步

```mermaid
sequenceDiagram
    participant A as 音频解码线程
    participant Dev as 平台设备回调
    participant S as AVSync
    participant M as 主线程

    A->>Dev: 解码 S16 → audio FrameQueue
    Dev->>Dev: renderAudio 锁内复制并记录帧内消费位置
    Dev->>S: submitAudioCoverage(起止区间, 设备延迟)
    S->>S: 覆盖环：媒体区间 + 预计播放时间
    M->>S: getMasterClock()
    S-->>M: 区间内插值；覆盖耗尽冻结
    M->>M: VideoScheduler::decide 选择显示、等待或丢帧
```

- 有音频播放分支：音频主时钟。`AudioOutput` 每次成功提交 PCM 后回调 `offset/frames/delay`，`AVSync::submitAudioCoverage()` 登记「媒体区间 + 预计设备播放时间」；时钟只在有效覆盖内插值，覆盖耗尽冻结。补静音不生成媒体进度。
- 无音频分支（纯视频/音频设备失败降级）：外部主时钟，暂停恢复保留冻结 offset；倍速切换重建基准。
- `AVSync` 提供时钟，不另行决定丢帧。`Player::selectVideoFrame` 使用 `VideoScheduler::decide` 的 Present、Wait、DropCatchup 或 DropSpeed 结果。等待、复核帧身份与消费由调用方执行，调度器不碰队列或 GL。
- 暂停：普通暂停保留设备 PCM 与覆盖区间，恢复时平移锚点；seek 暂停必须清缓存，两者是不同接口。
- 直播：AClock/VClock 用的是归一化后的时间域，和 `LiveLatencyTracker` 的源时间域不可直接比较。

---

## 9. 渲染管线

```mermaid
flowchart TD
    F["Frame<br/>软件 YUV420P/NV12 · 硬件 D3D11 / VideoToolbox"] --> T{"帧类型"}
    T -->|"软件"| Up["Y / U / V 纹理上传<br/>fragment shader 完成 YUV→RGB"]
    T -->|"硬件"| Io["HardwareFrameInterop<br/>平台零拷贝互操作"]
    Up --> Src["GLRenderer 源 pass<br/>色彩矩阵 · 量化范围 · 传递函数 · 原色"]
    Io --> Src
    Src --> VP["VideoPipeline 离屏合成<br/>高精度（16F）靶面"]
    VP --> Scale["可分离缩放<br/>bilinear / bicubic / lanczos3"]
    Scale --> Tone["HDR 色调映射（PQ / HLG）<br/>亮度 · 色温 · gamma · 饱和度 · 去色带抖动"]
    Tone --> Present["呈现 pass<br/>fit / fill / stretch / pixel + 截图动画变换"]
    Present --> FB["默认帧缓冲"]
    FB --> Overlay["ImGui 浮层<br/>HUD · 字幕 · Toast · 皮肤"]
    Overlay --> Swap["swapBuffers → pollEvents"]
```

- `VideoPipeline` 只依赖 OpenGL，不依赖 Player/FFmpeg；软硬帧共用同一条呈现路径，初始化失败时整体回退单 pass 直出，不做部分降级。
- 启动期硬件初始化或零拷贝互操作失败的回退策略不变。运行中硬解送包连续失败时等待关键帧恢复，不自动切到软解，也不以 GPU→CPU 下载替代零拷贝。
- 画面参数由 `PictureSettings` 快照下发（`applyPictureSettings()`），渲染线程不逐帧读配置；参数只改 shader uniform，不动解码帧，不破坏零拷贝。
- 暂停时靠视频 keep-last 保留帧重绘；截图读取同一份独立引用，`ScreenshotEffect` 在呈现 pass 上做定格 + 缩放动画。
- 比例模式在窗口缩放拖动时可锁定宽高比（`lockAspectOnResize`）。

---

## 10. 音频管线

```mermaid
flowchart LR
    A["音频解码线程<br/>AudioDecoder → S16"] --> Trim["Seek 时裁去目标前采样"]
    Trim --> Tempo["AudioTempo<br/>1x 直通或 atempo 变速"] --> Q[("audio FrameQueue<br/>PCM 与媒体时间跨度")]
    Q --> CB["设备回调<br/>renderAudio：复制有效采样 + 补静音"]
    CB --> Dev["平台设备<br/>AudioQueue / waveOut / ALSA"]
    Dev -->|成功提交通知| AV["AVSync.submitAudioCoverage"]
    Ctl["控制线程"] -->|"start / pause / pauseAndFlush / resume / stop"| Dev
```

- `AudioOutput` 用 pImpl 隔离平台 SDK，头文件不暴露平台类型。
- `SeekCoordinator::audioTrimSamples()` 按采样率向上取整，整帧在目标前则跳过，跨目标的帧只保留目标及之后的采样。裁剪发生在变速之前。
- `AudioTempo` 将超过 2x 的变速拆成多级 `atempo`，每级在 0.5x～2x 内。设备按正常采样率消费，各帧保留自身媒体时间跨度，切速不会重新解释已排队的 PCM。Seek 清除旧滤镜历史，正常 EOF 排空滤镜尾音。
- 音频消费不调用 FFmpeg `ref/unref`：已消费槽的引用由生产者交换后回收。
- 设备故障只发布 `hasFailed()`，由主线程停止/join 后决定拓扑是否降级为纯视频。
- 普通暂停保留设备 PCM 与覆盖区间；seek 专用 `pauseAndFlush()` 确认设备缓存清空后才允许发布新音频代际。

---

## 11. UI 与皮肤系统

皮肤是 UI 的唯一来源；C++ 只提供宿主能力（窗口、输入、系统对话框、数据）与落地逻辑。

```mermaid
flowchart LR
    Lua["<id>.lua 单文件皮肤"] --> Loader["LuaSkinLoader<br/>静态 token → SkinSnapshot"]
    Loader --> SM["SkinManager<br/>三层搜索 · 原子快照 · 热加载"]
    SM --> RT["LuaSkinRuntime<br/>沙箱 VM · surface 执行"]
    RT --> W["FluxUI Widget 树<br/>emit DrawCommand"]
    W --> BE["IFluxUIBackend"]
    BE --> ImGui["ImGuiBackend<br/>DrawList · 输入快照 · BackendEvent"]
    ImGui --> Host["C++ 宿主<br/>HomeScreen / Controller / ..."]
    Host -->|"ui.getData 注入数据"| RT
    Host -->|"handleLuaAction 白名单"| Schema["SettingsSchema<br/>校验 → Config 写入"]
```

- `SettingsSchema` 是「键名 → 类型 + read + write + 副作用」的注册表；新增设置只改这张表，不碰绘制代码。
- 皮肤操作（切换/重载）在 surface 渲染回调里只登记意图，本帧结束、`luaMutex_` 释放后才落地，避免非递归锁自死锁。
- `UiLanguage` 维护 en/zh 文案（`Config::uiLanguage`），内置中文字体随资源分发。
- `Controller` 暴露给播放侧的是 `Player&` + 只读快照；播放开始后通过 `renderCallback_` 每帧 `processInput() + render()`。

---

## 12. 旁路子系统

内嵌字幕解码仍在 demux 线程执行。录制在该线程分发包引用，写盘移到每个输出的独立线程；下载和离线导出也有各自的执行路径。

```mermaid
flowchart TB
    P["播放会话 / 主界面"]
    P --> Sub["内嵌字幕<br/>demux 线程解码 → SubtitleManager → UI 按播放时间查询"]
    P --> Rec["录制<br/>有界 FIFO → 写线程转封装，不重编码"]
    P --> Dl["下载<br/>Downloader 独立线程（VOD / 直播保存）"]
    P --> Mg["合并<br/>VideoMerger 工作线程 + 帧预览线程"]
    P --> Sr["超分<br/>VideoSuperResolutionExporter（ONNX）"]
    P --> Hist["观看历史<br/>HistoryStore JSON（LRU 10，旁路失败仅告警）"]
```

---

## 13. 配置、资源与日志

- **配置**：`fluxplayer.ini`（`fluxplayer.ini.sample` 为模板），`Config` 单例内部互斥；`checkAndReload()` 检测 mtime 热重载；写回走 `AtomicFile` 防写坏。
- **资源定位**：`Config::getResourcePath()` 相对可执行文件查找着色器、字体、皮肤和模型。macOS / Windows 的 `StreamExtractor` 单独定位可执行文件旁的 `yt-dlp-runtime/`。CMake、Xmake 和发布脚本均须保留目录结构、`_internal` 和可执行权限。
- **提取器预热**：`main.cpp` 在 GUI 首页循环外创建 `ExtractorWarmup`，后台执行 `--ignore-config --no-plugin-dirs --version`。成功后在 `Config::getAppDataDir()` 写入 `yt-dlp-warmup`，按入口路径、入口与 `base_library.zip` 的修改时间判定是否重跑。退出时取消并回收线程。它不连接视频网站，与打开 DASH 后首段 GET 建立连接是两件事。
- **可重生数据**：`getAppDataDir()` 下存 `history.json`、自定义皮肤；日志目录同理。
- **日志**：`Logger` 单例（级别来自配置），Windows GUI 子系统启动时附着父控制台并重开 `CONOUT$`；`ENABLE_TCP_LOG` 编译期开启 TCP 日志端口。

---

## 14. 工程约定

- **双构建同步**：`CMakeLists.txt` 与 `xmake.lua` 必须同步维护源文件/依赖/平台分支；打包与 `install()` 仅 CMake。
- **构建目录**：仓库根目录的 `build/` 和 `build-*/` 已由 `.gitignore` 忽略。`build-core-tests/` 存放 CMake 缓存、中间产物和 CTest 日志，不是测试源码。CMake 默认将可执行文件输出到 `build/bin/`，因此删除测试构建目录不会清除这些二进制文件。需要隔离多套构建时，分别设置 `FLUXPLAYER_RUNTIME_OUTPUT_DIR`。
- **测试源码**：`tests/core/` 存放核心用例，`tests/integration/` 存放播放和录制探针，[`tests/media/`](../tests/media/README.md) 存放样本生成脚本与说明。生成的媒体和测量日志放在临时目录或构建目录，不随源码提交。
- **头文件守则**：UI 层头文件不得 include FFmpeg/ImGui 实现类型（`SubtitleManager` 仅 STL）；平台 SDK 一律 pImpl（`AudioOutput`、`HardwareFrameInterop`、`SkinManager`）。
- **资源所有权**：智能指针持有、裸指针一律为非拥有观察；`Player` 对队列/Worker/解码器全部独占，`QueueManager` 是队列生命周期唯一入口。
- **错误路径**：FFmpeg 返回值全部检查并记日志；旁路功能失败降级不阻断播放；面向用户的错误信息脱敏（不携带 URL 凭据）。

---

## 15. 阅读入口

| 文件 | 重点 |
| --- | --- |
| `src/main.cpp` | 三条入口路径、GUI 界面循环、观看历史旁路 |
| `src/ui/PlaybackHost.cpp` / `PlaybackShortcuts.cpp` | 窗口循环、快捷键意图、呈现与事件 |
| `src/core/Player.cpp` | 组件安装、单轮命令泵、选帧、音频回调、seek 门控 |
| `include/FluxPlayer/core/PlaybackSession.h` / `WorkerPorts.h` | 资源所有权与 Worker 借用边界 |
| `src/core/SeekCoordinator.cpp` / `VideoScheduler.cpp` | 定位完成与视频调度判定 |
| `include/FluxPlayer/core/RecordingPolicy.h` / `src/core/RecordingService.cpp` | 录制背压、写线程与排空 |
| [播放探针](../tests/integration/README.md) / [录制探针](../tests/integration/RecordProbe.md) | 复现命令、指标含义与实测限制 |
| `src/core/DemuxWorker.cpp` | 读包、背压、seek、DASH 重启、直播重连、EOF、录制分发 |
| `src/core/DecodeWorker.cpp` | 包 serial、解码、私有帧提交、直播追赶 |
| `src/core/FrameQueue.cpp` | 提交事务、消费凭证、keep-last、PCM 消费位置 |
| `src/audio/AudioTempo.cpp` | 保持音调变速、滤镜级联与尾音排空 |
| `src/ui/Controller.cpp` / `src/utils/VideoFramePreviewer.cpp` | 滑块事件、独立预览请求与纹理更新 |
| `src/core/AVSync.cpp` | 主时钟、覆盖插值、暂停/seek 恢复 |
| `src/audio/AudioOutput.cpp` | 平台设备、无损暂停/seek 清缓存、提交通知 |
| `src/renderer/GLRenderer.cpp` / `VideoPipeline.cpp` | 软硬帧渲染、离屏合成、HDR 与画质 |
| `src/ui/SkinManager.cpp` / `LuaSkinRuntime.cpp` | 皮肤发现、热重载、沙箱 surface 与事件 |
| `src/ui/Controller.cpp` | 播放 HUD、设置面板、Lua 数据注入与 action |
| `src/utils/BrowserCapture.cpp` | 网页媒体捕获、guard 脚本、Cookie 采集 |

线程契约的演进背景见 [控制线程架构](v0.6.0命令队列与控制线程架构重构方案.md)，并发加固结论见 [v0.5.1 收尾方案](v0.5.1状态控制收尾与并发加固方案.md)，变速细节见 [播放速度控制](播放速度技术方案.md)。

---

## 16. 当前边界与验收范围

### 16.1 Worker 借用资源，不拥有会话

[`PlaybackSession`](../include/FluxPlayer/core/PlaybackSession.h) 聚合输入、队列、解码器、设备与 Worker。[`WorkerPorts`](../include/FluxPlayer/core/WorkerPorts.h) 将共享资源和各路专用引用分开，Worker 经 `DemuxProgress` 和 `DecodeProgress` 报告进度，不再是 Player 的友元。端口不延长资源寿命，必须先 join 再替换会话。

连续定位 A → B 时，旧帧不能通过新队列的身份检查，过期请求也不能推进 B 的对齐状态。重复请求由 `SeekState::shouldIgnoreDuplicate` 过滤，清设备、恢复和超时处置仍在控制线程执行（见 §7）。

### 16.2 宿主驱动会话

`PlaybackHost::drive` 负责循环，`Player::tick` 与 `finishTick` 处理单轮控制和收尾。宿主和控制逻辑仍在主线程。下图表示调用关系，不是线程划分。

```mermaid
flowchart LR
    subgraph Host["窗口宿主"]
        UI["Window / Controller<br/>输入、快捷键、浮层"]
        GL["GLRenderer 绘制<br/>Window 交换缓冲"]
    end
    subgraph Session["播放会话"]
        Tick["Player.tick<br/>命令、时钟、帧调度"]
        Seek["SeekState / SeekCoordinator<br/>请求身份与完成条件"]
        Workers["读包、解码、队列"]
        Tick --> Seek
        Tick -->|postSeek| Workers
        Workers -.->|带代际的结果| Seek
    end
    UI -->|命令 / 驱动一轮| Tick
    Tick -.->|状态快照与事件| UI
    Tick --> Select["Player.selectVideoFrame / VideoScheduler"]
    Select -->|待呈现帧引用| GL
    GL -->|交换后确认当前代际| Seek
```

### 16.3 录制背压和暂停

- **播放中**：每个输出按顺序写包，预算包含正在写的包。默认上限为 32 MiB、4096 包、每轨 16 秒，任一项超过上限即停止该路录制并告警，不静默丢包。点播缓存充足时可在半水位先放慢读取。
- **录制中暂停且没有定位请求**：直播继续向录制分发，跳过播放分支，恢复时等可用关键帧，并非时移回放；点播停在当前位置，写线程仍可排空积压。定位请求不受这一暂停分流规则阻挡。
- **停止**：先停止接收，再排空和关闭。无进展超时依赖协作中断，不保证强制结束阻塞的系统调用。写入耗时统计默认关闭。

### 16.4 验证范围与建议

从仓库根目录运行核心测试，以下两种构建方式任选其一。核心用例不要求先生成媒体样本。

```sh
# CMake + CTest（单配置生成器）
cmake -S . -B build-core-tests -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-core-tests --target FluxPlayerCoreTests
ctest --test-dir build-core-tests -R '^FluxPlayerCoreTests$' --output-on-failure

# xmake
xmake build FluxPlayerCoreTests && xmake run FluxPlayerCoreTests
```

核心测试不创建真实窗口或音频设备。验证跨线程顺序时，按[播放回归探针说明](../tests/integration/README.md)生成样本并运行 `FluxPlayerProbe`。`--muted` 仍需要图形会话和真实音频设备；`--sync` 用于目标位置仍有双轨的素材。

普通双轨定位应满足 **`ta >= t4`**：`t3` 是目标视频帧入队，`t4` 是交换缓冲返回，`ta` 是首段有效 PCM 提交。`PREROLL` 可以早于 `t4`。这些事件验证软件提交顺序，不测量屏幕和扬声器的物理延迟。暂停、连续跳转、倍速、单轨与流尾应分开验证。
