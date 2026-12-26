# FluxPlayer 架构纵览

本文介绍 FluxPlayer v1.0.0 的播放架构、线程分工和会话生命周期。操作说明和界面示例见 [README](../README.md#使用方法)。

| 要追踪的操作 | 推荐读图顺序 |
| --- | --- |
| 打开文件、继续观看 | [界面导航](#4-启动与界面导航) → [续播判定](#41-断点续播) → [主循环时序](#31-主循环时序) |
| 网页选流、切画质 | [打开与取消](#51-网页打开与取消) → [画质切换](#52-画质切换的提交边界) → [网页定位](#73-网页点播的定位路径) |
| 切配音、字幕不同步 | [运行时选轨](#61-运行时选轨) → [字幕时间轴](#62-字幕来源与时间轴) → [快捷键与浮层](#111-快捷键与浮层) |
| 拖动后卡住、先出声后出画 | [定位路径选择](#72-seek-协议与音频恢复) → [音频放行与完成判定](#721-音频放行与完成判定) → [时钟](#8-时钟与音视频同步) |
| 停止录制、取消下载、关闭窗口 | [录制与下载](#121-录制与下载的资源边界) → [退出与循环](#1621-退出与循环) → [验证范围](#164-验证范围与建议) |

[构建与打包](#141-构建与打包) · [源码阅读入口](#15-阅读入口)。图中同一主线程上的对象分列是为了标明调用责任，并不表示每个对象各有一条线程。时序图的 `par` 表示两路可以并行推进，不保证先后顺序。

## 1. 一分钟看懂播放架构

FluxPlayer 的播放核心采用 C++17 和多线程架构。**主线程决定播什么、何时画；Worker 负责读包和解码；音频设备决定声音实际播到哪里。** 网页解析可启动独立的 yt-dlp 子进程。下图实线表示调用或数据传递，虚线表示时钟反馈，不是目录依赖图。

```mermaid
flowchart TB
    Entry["main：GUI / CLI"] --> H["PlaybackHost 主循环"]
    H -->|tick / finishTick| P["Player 会话门面"]
    UI["Controller / Lua 皮肤 / 快捷键"] -->|暂停、定位、变速等| Q[(CommandQueue)]
    Q -->|主线程逐批执行| P
    UI -->|选轨请求| P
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
| `src/main.cpp` | `main`、`playMediaCli`、`playMediaShared`、`startPlayback`、`runWithHistory` | 参数分派；共享启动策略、续播和最终进度提交 | 主线程；定期进度写入异步执行 |
| `ui/` | `UiContext`、`Window`、`PlaybackHost`、`PlaybackShortcuts`、`Controller`、各 Screen | 窗口循环、输入映射、绘制、截图与交换缓冲 | 主线程 |
| `ui/FluxUI/` | `Widget`/`Container`/`DrawCommand`、`IFluxUIBackend`、`ImGuiBackend` | 后端无关的保留式 UI 树与绘制命令；ImGui 是唯一渲染后端实现 | 主线程 |
| `ui/` 播放信息 | `DanmakuOverlay`、`PlaybackMetrics` | 按播放时间绘制弹幕，统计播放源流量、整机网络流量及进程资源占用 | 主线程绘制，弹幕在后台加载 |
| `ui/` 皮肤 | `SkinManager`、`LuaSkinLoader`、`LuaSkinRuntime`、`Skin`、`SkinRenderer`、`SettingsSchema`、`UiLanguage` | `<id>.lua` 皮肤发现/沙箱/热重载；`ui.getData` 数据注入与白名单 action 落地 | 主线程 + 热加载监听线程 |
| `core/` | `Player`、`PlaybackSession`、`SeekState`、`SeekCoordinator`、`VideoScheduler` | 生命周期、会话资源、单轮命令处理、定位与选帧决策 | 控制线程；另有设备回调与 Worker 进度报告 |
| `core/` | `CommandQueue`、各 `*Command` | UI→控制的串行化入口（Seek/Pause/Resume/Stop/变速/画质/录制） | 投递任意线程，执行主线程 |
| `core/` | `StateManager` | 状态机与状态变化回调 | 控制线程 |
| `core/` | `DemuxWorker`、`PacketQueue` | 读包、包路由、背压、seek 协议、直播重连、DASH 重启、录制分发 | demux 线程 |
| `core/` | `DecodeWorker`、`FrameQueue` | 每路独立解码循环；私有帧转换后按 serial/epoch 提交；keep-last 与消费凭证 | 视频/音频解码线程 |
| `core/` | `AVSync`、`ClockController`、`LiveLatencyTracker`、`PTSNormalizer` | 主时钟（音频/外部）、有效 PCM 覆盖插值、显式 seek 目标、直播 PTS 归一化 | 控制线程 + 回调线程（锁保护） |
| `core/` | `QueueManager`、`MediaInfo`、`RecordingService` | 四队列生命周期；只读媒体快照；录制请求、分发与写线程管理 | 控制线程 / demux / 写线程 |
| `decoder/` | `Demuxer`、`TrackInfo`、`TrackSelection`、`VideoDecoder`、`AudioDecoder`、`Frame` | 输入探测、轨道枚举与选择、解码和帧转换 | 活跃输入由 demux 线程独占；切轨候选拥有独立输入 |
| `renderer/` | `GLRenderer`、`VideoPipeline`、`Shader`、`RenderTarget`、`HardwareFrameInterop`、`DisplayGeometry`、`PictureSettings`、`ColorInfo` | 软件 YUV 上传与硬件零拷贝互操作；离屏合成（缩放/HDR/画质）；呈现几何 | 主线程（GL 上下文） |
| `audio/` | `AudioOutput` | 平台音频设备（macOS AudioQueue / Windows waveOut / Linux ALSA），S16 回调 | 设备回调或音频输出线程 |
| `subtitle/` | `SubtitleDecoder`、`SubtitleManager`、`ExternalSubtitle` | 内嵌文字轨与外挂文件分别建立时间索引 | 内嵌在 demux 线程解码；外挂由 Controller 加载；主线程查询 |
| `video/` | `FrameInterpolator` | 慢放中间帧生成 | 控制线程 |
| `recorder/` | `Recorder` | 转封装录制（AAC/.m4a、视频 remux、PCM/.mka） | 每个录制输出独立写线程 |
| `utils/` | `Config`、`Logger`、`HistoryStore`、`AtomicFile`、`PathUtils`、`Timer`、`FrameRateUtils` | 配置热重载、日志、历史、原子文件写入、路径与时间工具 | 任意（内部加锁） |
| `utils/` | `MediaSource`、`BrowserCapture`、`StreamExtractor`、`WebPlaybackDataParser`、`HlsStreamResolver`、`MediaSourceResolver`、`CookieStore`、`WebLogin`、`BrowserRefresh` | 来源判定；网页捕获与登录；yt-dlp 提取；HLS 主清单解析；过期地址刷新 | Opening 准备线程 / 浏览器线程 |
| `utils/` | `DashMerger` | DASH 分轨交错投递 AVPacket | 合并线程 |
| `utils/` | `Downloader`、`VideoMerger`、`VideoFramePreviewer` | 下载/实时保存；多文件合并；拖动预览解码 | 各自工作线程 |
| `utils/` | `VideoSuperResolutionExporter`、`RealESRGAN`、`SR*` | 离线超分：ONNX Runtime 推理、解码/色彩/音频/原子提交流水线 | 导出工作线程 |

### 核心对象所有权

先看谁控制生命周期，再看会话中的资源。`*--` 表示拥有，`..>` 表示借用或调用。`Player` 和 `PlaybackHost` 的双向调用不意味着相互拥有。

```mermaid
classDiagram
    direction LR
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
    Player *-- TrackCandidate : 切轨期间
    Player *-- QualityCandidate : 切画质期间
    Controller ..> Player : 发起请求和读取快照
    Controller *-- ExternalSubtitle : 外挂索引
    Controller *-- Downloader : 网络保存任务
```

**会话内的资源图**。下图是可能存在的资源全集，不是每个输入都创建所有分支。读包和解码 Worker 在启动时借用端口；替换端口指向的解码器或队列之前，必须先停止对应使用者。

```mermaid
classDiagram
    direction LR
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
    PlaybackSession *-- SubtitleDecoder
    PlaybackSession *-- SubtitleManager
    PlaybackSession *-- DashMerger : 分离轨输入
    PlaybackSession *-- PTSNormalizer

    ClockController *-- AVSync
    QueueManager *-- PacketQueue : 视频 / 音频各一
    QueueManager *-- FrameQueue : 视频 / 音频各一
    DemuxWorker ..> Demuxer : 独占读
    DecodeWorker ..> VideoDecoder : 视频路独占解码
    DecodeWorker ..> AudioDecoder : 音频路独占解码
    DemuxWorker ..> SubtitleDecoder : 同步解码
    DemuxWorker ..> RecordingService : 分发包引用
```

---

## 3. 线程模型

下图是完整音视频会话的五个执行角色，不是进程的固定线程数。纯音频不启动视频解码，无音频播放分支时不需要设备回调，静态图片不启动读包和解码 Worker。DASH 合并线程可直接为解复用供数；打开准备、下载、合并、超分等按需运行。

```mermaid
flowchart TB
    CQ[("CommandQueue")]

    subgraph MAIN["主线程（UI + 控制线程）"]
        UI["Controller / 快捷键 / 皮肤 action"]
        Pump["Player.tick<br/>pumpCommands 串行执行"]
        Render["PlaybackHost<br/>绘制、交换缓冲、轮询事件"]
    end
    UI -->|"暂停、定位、变速、画质、录制"| CQ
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
    Pump -->|"start / pause / pauseAndFlush"| AO
    SYNC -.->|"主时钟"| Render
```

上图是稳定播放时的常驻线程。下面两条是**按需创建的短期任务**，不与活跃的读包线程共用输入游标。

```mermaid
flowchart TB
    UI["主线程接收用户操作"] -->|直接调用| T["requestTrackSwitch"]
    UI -->|命令队列| Q["switchQualityInternal"]
    T --> TC["TrackCandidate 线程<br/>预开输入和音频、字幕解码器"]
    Q --> QC["QualityCandidate 线程<br/>准备输入和可选 DashMerger"]
    TC -->|done 后 join| TG{"定位代次仍匹配<br/>且无冲突操作？"}
    QC -->|done 后 join| QG{"当前请求仍 pending<br/>且 requestId 匹配？"}
    TG -->|是| TI["pollTrackCandidate<br/>核对格式和设备，按当前时钟安装"]
    QG -->|是| QI["pollQualityCandidate<br/>验证成功才进入 installQualityStream"]
    TG -->|否| Drop["仅销毁候选，不替换活跃输入"]
    QG -->|否| Drop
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

### 3.1 主循环时序

入口：[PlaybackHost::drive](../src/ui/PlaybackHost.cpp) → [Player::tick / pumpCommands](../src/core/Player.cpp)。下图只展开一轮；暂停时仍然要轮询事件、渲染界面并处理定位完成通知。

```mermaid
sequenceDiagram
    autonumber
    participant H as PlaybackHost
    participant P as Player
    participant Q as CommandQueue
    participant C as Controller
    participant W as Window / GLFW
    H->>P: tick()
    P->>Q: drain 取走当前批次
    Q-->>P: 本批命令，释放队列锁
    P->>P: 只合并相邻 Seek，按顺序执行其他命令
    P->>P: pollTrackCandidate → pollQualityCandidate
    P->>P: checkSeekProgress，处理失败与重试
    P->>P: 检查音频设备是否需要启动、各分支是否耗尽
    alt tick 返回 false
        P-->>H: 离开内层循环，不再访问本轮渲染资源
    else 本轮继续
        P-->>H: 可以绘制
        H->>H: 保存当前 Seek generation
        alt 纯音频
            H->>H: 清屏，绘制封面或缓存纹理
        else 视频或静态图片
            H->>P: selectVideoFrame 请求可呈现帧
            P-->>H: 帧引用或沿用旧画面
            H->>H: 绘制画面，记录是否为本代目标首帧
        end
        H->>C: renderCallback：processInput → render
        opt 皮肤产生播放命令
            C->>Q: post，等待下轮 drain
        end
        H->>W: swapBuffers
        opt 本轮确实绘制了定位目标帧
            H->>P: markPresented，核对绘制前的 generation
            P->>P: 仅当本代确认成功，再检查音频放行条件
        end
        H->>W: pollEvents，分发键盘与窗口事件
        H->>Q: 已到期的 SeekBatch 经 player.seek 投递
        H->>P: finishTick()
    end
```

**排查一帧延迟**：UI 命令在本轮 `drain` 之后到达，下轮才执行是预期行为。画面已绘制但设备仍未放行时，先检查是否发生了目标帧的 `swapBuffers` 和同代 `markPresented`，而不是只检查视频帧队列是否非空。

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
    Opening -->|"success"| Start["startPlayback<br/>匹配历史 → play → 可选 Seek → 记录历史"]
    CLI -->|"open 成功"| Start
    Start --> Play["Controller.init → runWithHistory<br/>PlaybackHost::run"]
    Play -->|"结束当前播放 / EOF / 关闭窗口"| Back["等待进度写入 → 最终更新 → 销毁 Controller → Player.close"]
    Back -->|"GUI 且共享窗口仍打开"| Home
    Back -->|"CLI 或窗口已关闭"| Exit
    Settings --> Home
    Merge --> Home
    SRUI -->|"返回 mediaPath"| Opening
```

GUI 下 `UiContext` 拥有窗口，`open(path, externalWindow)` 将借用的窗口交给 `PlaybackHost`；CLI 下宿主用 `ownedWindow_` 独占窗口。`main` 持有 `Controller`，宿主只借用。

### 4.1 断点续播

`HomeScreen` 通过 `history` 提供 `progressText` 和 `progress`。点击 `replayHistory` 只选路径，不能直接信任卡片上的时间。GUI 和 CLI 在媒体打开后统一用 [ResumePolicy](../include/FluxPlayer/utils/ResumePolicy.h) 核对当前媒体，再决定是否恢复。

```mermaid
flowchart TD
    Open["媒体已打开：有实际时长和来源信息"] --> Can{"可定位且时长有效？"}
    Can -->|否| Zero["起点为 0，不询问"]
    Can -->|是| Type{"当前来源"}
    Type -->|本地| File["普通文件：大小和修改时间<br/>旧记录用最后播放时间辅助核对"]
    Type -->|直链或网页| Web["确认点播标记和来源元数据<br/>网页必须有有效标题"]
    File --> Match{"同路径、同来源、内容匹配<br/>时长差不超过 0.5 秒？"}
    Web --> Match
    Match -->|否或没有记录| Zero
    Match -->|是| Range{"上次位置大于 10 秒<br/>且不超过全片 95%？"}
    Range -->|否| Zero
    Range -->|是| Mode{"resumeMode"}
    Mode -->|restart| Zero
    Mode -->|ask| Ask{"系统对话框：继续？"}
    Ask -->|否| Zero
    Ask -->|是| Resume["使用已核实的 lastPosition"]
    Mode -->|continue| Resume
    Zero --> Play{"play 成功？"}
    Resume --> Play
    Play -->|否| Fail["返回启动错误，不新增历史"]
    Play -->|是| Start["目标大于 0 才投递一次 Seek<br/>记录历史，随后安装 Controller"]
    Start --> Run["runWithHistory：进入播放循环"]
    Run -->|暂停边沿或约 30 秒到期| Save{"可定位、无待完成 Seek<br/>且上次写入已结束？"}
    Save -->|否| Run
    Save -->|是| Write["复制路径和有效位置<br/>异步 updatePosition"] --> Run
    Run -->|宿主返回| Wait["移除渲染回调，等待在途写入"]
    Wait --> Final{"自然结束或进度超过 95%？"}
    Final -->|是| Clear["最终位置写 0"]
    Final -->|否| Keep["写入有效当前位置，无效值归零"]
```

图中按判定条件分组；`restart` 实际在遍历旧记录前就能短路。保存任务只持有路径和时间值，不借用播放器对象。

1. **判断资格**：要求 `canSeekMedia()`、有效时长、上次位置大于 10 秒且不超过总时长的 95%。路径、来源类型必须一致，时长差不能超过 0.5 秒。
2. **确认内容**：本地普通文件比较大小与修改时间；没有 `fileStamp` 的旧记录只接受播放后未修改的文件。网络点播需两次都有 `vod` 标记，标题、上传者和平台匹配；网页标题为空或退化为路径时拒绝恢复。这是元数据匹配，不能识别同址、同时长、同标题的内容替换。
3. **投递一次**：`resumeMode=ask|continue|restart` 决定询问、继续或从头播放。询问发生在 `play()` 前；播放成功后，在安装 Controller 前投递一次普通 `SeekCommand`。不会在首帧回调中再次覆盖手动跳转。投递成功不等同于解码已定位。
4. **保存顺序**：`runWithHistory` 在进入暂停或距上次检查点 30 秒时尝试异步写入；定位期间不采样，同一时刻最多一个写入任务。退出时解除渲染回调、等待在途任务，再提交最终位置。`tick()` 在 demux 和有效输出均耗尽、无待完成定位且无读错误时设置 `reachedEnd_`，重启 Worker 时清除。自然结束或超过 95% 的记录归零，不用通用完成回调推断 EOF。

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

### 5.1 网页打开与取消

[OpeningScreen::run](../src/ui/OpeningScreen.cpp) 有两段独立等待：**选到可播放地址**不代表**媒体已经探测成功**。GUI 的等待界面由主线程持续绘制，后台任务不持有窗口。CLI 不经过这个 GUI 等待流程。

```mermaid
sequenceDiagram
    autonumber
    participant UI as OpeningScreen
    participant B as 内置网页
    participant E as 提取任务
    participant I as 输入准备任务
    participant P as Player
    opt 网页来源
        UI->>B: 登录或选择捕获结果
        B-->>UI: 已选媒体或提取意图
        alt 已选捕获媒体
            UI->>E: 复制 capturedStream，尝试补齐 HLS 档位
        else 使用提取路径
            UI->>E: StreamExtractor.extract
        end
        loop 等待 extractDone
            UI->>UI: 绘制 splash，轮询取消与关闭
            opt 请求停止
                UI-->>E: extractCancelled = true
            end
        end
        UI->>E: join 后检查结果
        break 已取消或提取失败
            UI-->>UI: 返回 OpeningResult，不进入安装阶段
        end
        UI->>P: 注入预提取的 ExtractedStream
    end
    UI->>P: beginOpenPreparation
    UI->>I: prepareOpenInput(mediaPath)
    loop 等待输入完成
        UI->>UI: 绘制打开阶段，继续处理窗口事件
        opt 请求停止
            UI->>P: cancelOpenPreparation，中断候选 I/O
        end
    end
    UI->>I: join，检查 prepared 和停止标记
    alt 已停止或准备失败
        UI-->>UI: 返回取消、窗口关闭或错误信息
    else 准备完成
        UI->>P: open(mediaPath, sharedWindow)
        P->>P: 路径匹配才接管预开输入，图片走独立入口
        P-->>UI: 已打开待播放，或安装失败
    end
```

#### 5.1.1 从网页候选列表到用户选流

[macOS](../src/utils/WebLogin_mac.mm) 与 [Windows](../src/utils/WebLogin_win.cpp) 分别负责原生窗口交互，共用 [BrowserMediaCatalog](../src/utils/BrowserMediaCatalog.h) 和 [BrowserPreviewService](../src/utils/BrowserPreviewService.cpp)。要区分三个对象：`cards` 是候选全集，`rows()` 是本次展示顺序，`pinned` 是用户选中的卡片槽位。不能把屏幕上的第几行直接当成流索引。

```mermaid
flowchart TD
    Browser["网页上报媒体请求、播放状态与可见性"] --> Receive["catalog.receive 更新候选卡片"]
    Receive --> Sort["rows 按 rank 稳定排序"]
    Sort --> Expanded{"列表已展开？"}
    Expanded -->|是| All["展示全部排序结果"]
    Expanded -->|否| Fold["保留最高排名和固定选择<br/>过滤其他同组重复、后台和低优先级项"]
    Fold -->|存在隐藏项| More["追加 more 入口"]
    More -->|点击展开| All
    All --> View["平台列表按槽位绘制标题、状态、预览"]
    Fold --> View
    View -->|用户选中| Pin["更新 pinned，选择实际卡片"]
    Pin -->|确认播放| Stream["返回 capturedStream<br/>交给打开流程，不直接接管播放"]
    Receive --> Preview["previews.tick 分配卡片 serial<br/>筛选符合预览条件的任务"]
    Preview --> Decode["后台读取并解码 112 × 63 预览"]
    Decode --> Apply{"任务身份仍匹配且卡片可用？"}
    Apply -->|否| Drop["丢弃过期结果"]
    Apply -->|是| Pixels{"有有效像素？"}
    Pixels -->|是| View
    Pixels -->|否| Failed["标为 Failed，不等同于播放失败"]
    Failed -->|符合条件的手动重试| Preview
```

同时播放且可见的媒体排名最高；仅可见、含档位的候选和后台资源依次按规则排序。**缩略图不是播放许可，也不是选流依据的唯一来源**。有无预览看卡片像素，不能把 `Waiting` 简单解释为从未完成预览。预览任务的 `serial` 与播放包队列的 `serial` 没有关系。

### 5.2 画质切换的提交边界

画质切换和同文件切轨都使用候选输入，但可回退的范围不同。下图的分界点是**停止旧设备并中断旧 Worker**，不是用户点击画质按钮的时刻。

```mermaid
flowchart TD
    Pick["Controller 选择 formatId"] --> Post["switchQuality → SwitchQualityCommand"]
    Post --> Prepare["后台 QualityCandidate<br/>提取或选择档位，打开新输入"]
    Prepare --> Old["准备期：原流仍可播放、暂停和定位"]
    Old -->|新画质请求| Replace["取消旧候选，更新请求 ID"] --> Prepare
    Old -->|手动 Seek| Retarget["保留档位和请求 ID<br/>取消旧位置的准备任务"] --> Prepare
    Old -->|任务完成| Check{"join 后未取消、仍 pending<br/>且 requestId 匹配？"}
    Check -->|否| Discard["丢弃过时结果，不覆盖新请求"]
    Check -->|是| Valid{"候选可用且仍在播放或暂停？"}
    Valid -->|否| Keep["不安装，保留原管线和画质标签"]
    Valid -->|是| Freeze["进入 installQualityStream<br/>保存播放意图、暂停时钟、门控设备"]
    Freeze --> Stop["停止旧音频输出，abort 并 join 旧 Worker"]
    Stop --> Pos{"以冻结后的播放位置重新定位"}
    Pos -->|单路点播| Single["候选输入 seek"]
    Pos -->|分离轨点播| Dual["按最终位置重建 DashMerger 并等待双轨就绪"]
    Pos -->|直播| Install["结束旧录制，释放旧渲染与解码资源<br/>替换输入并重新配置队列"]
    Single -->|成功| Install
    Dual -->|成功| Install
    Single -->|失败| Error["ERRORED：旧输入已中断，不再假装可回滚"]
    Dual -->|失败| Error
    Install --> Init{"解码器、渲染器和音频输出初始化可继续？"}
    Init -->|否| Error
    Init -->|是| Reset["resetQualityPlayback<br/>重建时钟、定位状态与媒体快照"]
    Reset --> Start["启动 Worker，按最终意图播放或暂停"]
    Start --> Publish["Controller 消费完成状态<br/>成功后更新画质标签和媒体信息"]
```

控制线程在 `pollQualityCandidate()` 消费后台结果。准备期的失败不拆原管线；进入安装后，普通暂停与恢复只更新 `qualityInstallWantsPlaying_`。当视频可用而音频设备不可用时，仍可能按仅视频模式继续，见 §10。

---

## 6. 播放数据流

```mermaid
flowchart TB
    Single["单输入 AVFormatContext<br/>av_read_frame"] --> Demuxer["Demuxer.readPacket"]
    Dash["分离轨 DashPacketSource<br/>已交错的压缩包"] --> Demuxer
    Demuxer --> DW["DemuxWorker 线程<br/>路由 · 背压 · seek · 重连"]

    DW --> VPQ[("video PacketQueue")]
    DW --> APQ[("audio PacketQueue")]
    DW --> SUB["字幕包同步解码<br/>SubtitleDecoder → SubtitleManager"] --> UI["Controller 按播放时间查询"]
    DW --> REC["RecordingService<br/>引用包入队"] --> Writer["独立线程串行写入 Recorder"]

    VPQ --> VDec["视频 DecodeWorker"]
    APQ --> ADec["音频 DecodeWorker"]

    VDec --> VFQ[("video FrameQueue<br/>keep-last")]
    ADec --> Tempo["AudioTempo · 保持音调变速"] --> AFQ[("audio FrameQueue")]

    VFQ --> Main["主线程选帧<br/>VideoScheduler → GLRenderer"]
    AFQ --> CB["平台音频回调<br/>renderAudio"]
```

关键语义：

- **serial / epoch 隔离时间线**：每次 flush（seek/重连）包队列 serial 自增、帧队列 epoch 自增。解码线程在格式转换前捕获 `outputTag`，提交时校验；消费侧用 `peekRef(frame, token)` 拿独立引用，`consume(token)` 在锁内校验身份——flush 后的旧凭证不能消费新队列。
- **EOF 停泊**：`demuxFinished_`、`videoDrainedEof_`、`audioDrainedEof_` 分别记录。demux 读到 EOF 向各包队列投 null 包；解码线程 drain 完残留帧后不退出，而是设标志停泊在 `PacketQueue::get()` 等 seek 唤醒。线程真正退出只发生在 abort/`shouldQuit_`，这也是 join 必须 abort 的原因。
- **背压**：两路独立解码，但共享一个读包线程。视频帧队列满时，音频仍可消耗已有缓存；若包积压触发 demux 的硬上限，读包也会停，音频就可能断供。软水位还要检查两路是否都有足够缓存。
- **直播追赶**：首包前丢弃 IDR 之前的视频包追到最新帧；`PTSNormalizer` 统一首帧基准、处理回绕与 reset，由两路解码线程共享（内部互斥）；`LiveLatencyTracker` 维护源时间域延迟。
- **静态图片 / 纯音频**：图片模式不建 Worker，首帧入队后靠 keep-last 常驻；纯音频模式不建视频 Worker，`hasVideoStream_=false` 参与 EOF/seek 判定。

---

### 6.1 运行时选轨

`Demuxer::findStreams` 建立 `TrackInfo` 列表。`selectTracks` 先检查显式选择，再按本地文件偏好、非评论轨、界面语言、容器默认标记、强制标记排序。不可解码的轨道及图形字幕保留在列表中但不可选。容器流索引不是菜单序号；`selectedAudioOrdinal()` 将其映射到 `MediaInfo` 的音频序号。

```mermaid
sequenceDiagram
    participant UI as Controller
    participant P as Player（主线程）
    participant C as TrackCandidate（后台）
    participant W as 当前 Worker / 音频设备
    UI->>P: requestTrackSwitch(selection)
    P->>C: 复制打开参数、目标位置和定位代次
    C->>C: 新建 Demuxer，指定轨道，初始化解码器并定位
    Note over W: 准备期间原管线继续运行
    C-->>P: done，pollTrackCandidate 等待线程退出
    alt 定位代次改变、操作冲突或候选失败
        P-->>UI: 丢弃候选，保留原轨
    else 候选可用
        P->>P: 核对视频与时长，必要时预开新音频设备
        P->>W: 暂停时钟，门控设备，停止并回收 Worker
        P->>P: 替换输入和音频、字幕解码器，刷新视频解码器
        P->>W: 按提交时位置预滚，恢复暂停或播放意图
        P-->>UI: 更新轨道快照和媒体信息
    end
```

这是主线程启动、在 `pumpCommands()` 中轮询的候选任务，**不是** `SwitchQualityCommand`。轨道 UI 只读 `snapshotMediaInfo()` 发布的副本，不跨线程访问活动的 `AVFormatContext`。相同 PCM 格式复用设备；格式改变时先检查新设备能否打开。候选准备失败与提交后设备故障是两条路径，后者走现有音频故障处理，不能承诺任意故障都回滚。

只接受可定位的单输入点播。直播、分离式 DASH、录音录像、定位或画质切换期间不启动换轨。网络 Seek 重新打开候选输入时显式传入当前音轨和字幕索引；本地偏好只用于签名匹配的同一文件。

### 6.2 字幕来源与时间轴

```mermaid
flowchart TD
    Tracks["Demuxer 枚举字幕轨"] --> Text{"支持文字解码？"}
    Text -->|否| Disabled["保留菜单项并禁用<br/>提示选择其他轨或外挂"]
    Text -->|选中可用轨| Decode["demux 线程：SubtitleDecoder"]
    Decode -->|SUBTITLE_TEXT| Plain["保留原文，不按逗号截取"]
    Decode -->|SUBTITLE_ASS| Ass["识别事件头，提取正文<br/>处理换行和控制标签"]
    Plain --> Internal[(SubtitleManager)]
    Ass --> Internal
    Sidecar["打开本地文件：同名匹配"] --> Load{"本地文件校验与解析成功？"}
    Drop["拖入文件或打开选择框"] --> Load
    Load -->|失败| Retain["不替换已有字幕，记录错误"]
    Load -->|成功| External[(ExternalSubtitle)]
    Frame["Lua 请求 subtitle 数据"] --> Enabled{"subtitleEnabled？"}
    Enabled -->|否| Empty["返回空文本"]
    Enabled -->|是| Time["查询时间 = 播放时钟 − 字幕延迟"]
    Time --> Which{"主动选用外挂且已加载？"}
    Which -->|是| ExtQuery["textAt：按时间检索，可反向跳转"]
    Which -->|否| IntQuery["getCurrentText：按当前内嵌轨查询"]
    External -.-> ExtQuery
    Internal -.-> IntQuery
    ExtQuery --> Paint["Lua 排版：字号、控制栏可见性、底部边距"]
    IntQuery --> Paint
```

**匹配不等于选中**：自动加载同名文件时，有内嵌字幕解码器或本地偏好明确关闭了字幕，就不自动切到外挂；手动加载成功会启用字幕。面板选择「关闭」只改变显示和本地偏好，不等同于立即停止 demux 解码线程。

| 来源 | 载入和查询 | 跳转与失败处理 |
| --- | --- | --- |
| 内嵌文本轨 | demux 线程解码。纯文本保留原文，ASS 按事件头解析正文，再去除样式标签。`SubtitleManager` 按时间查询。 | Seek 清除旧条目；换轨重建管理器。PGS、DVB 等位图轨显示为不可用。 |
| 外挂文件 | `Controller::setMediaInfo` 匹配同名文件；拖放和对话框选择由主线程处理。`ExternalSubtitle` 同步加载本地 SRT、ASS、SSA、WebVTT，使用内存 AVIO 和指定解复用器。 | 上限 8 MiB、10 万条；禁止嵌套打开。时间索引支持反向查询与重叠字幕，加载失败保留原字幕。 |

两条路径都按 `当前播放时间 − subtitleDelay_` 查询，正值表示推迟显示，不改变音视频时钟。Controller 将 `text`、`fontScale`、`bottomOffset` 和 `controlsVisible` 提供给 Lua 的 `subtitle` surface。字幕开关控制可见性，不要求重开媒体。延迟和边距属于当前 Controller；字号是持久设置。

## 7. 控制流与状态机

`open / play / run / close` 由宿主直接调用。播放期间，暂停、定位等请求进入 `CommandQueue`。`pumpCommands()` 取出一批命令，释放队列锁后串行执行，再依次检查选轨候选、画质候选、Seek 进度及错误。**入队不等于执行，更不等于画面已更新**；本轮取出后新投递的命令要等下一轮。下图只列入队请求，音量、静音、浮层和选轨另见 §11.1。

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

**先看是否真的需要重定位输入。** `seekInternal()` 先验证状态和目标，再判断已有解码结果或压缩包能否覆盖目标。下图中的时间范围只是快路径必要条件；不能仅凭时间差判断命中。

```mermaid
flowchart TD
    In["seekInternal：检查状态、直播、有限值和上界"] --> Valid{"有效且不是应忽略的重复目标？"}
    Valid -->|否| Drop["不推进定位代次"]
    Valid -->|是| Gate["有待切画质则取消旧位置候选<br/>回调锁内设置门控，锁外清设备缓存"]
    Gate --> Flush{"无设备或 pauseAndFlush 成功？"}
    Flush -->|否| Fail["不发布新目标，禁止旧 PCM 恢复"]
    Flush -->|是| Fast{"可复用连续前向窗口？<br/>正常速率、无录制、无未完成定位等"}
    Fast -->|是，向前不超过 2 秒| Frame{"不超过 250 ms，且音视频帧队列<br/>能共同定位到目标？"}
    Frame -->|是| Hit["frame-cache：复用已解码帧<br/>标记输入和帧就绪，仍需呈现确认"]
    Frame -->|否| Packet{"来源允许复用且两路所需的<br/>压缩包均覆盖目标？"}
    Packet -->|是| Advance["packet-cache：保留包序号和参考链<br/>刷新帧队列，前向解码并裁剪音频"]
    Packet -->|否| Full["完整定位：postSeek<br/>推进读包代次，刷新队列"]
    Fast -->|否| Full
    Full --> Source["demux 线程定位输入<br/>普通文件、HLS 或 DASH"]
    Source -->|定位成功| Align["按当前代次检查呈现与音频预滚"]
    Advance --> Align
    Hit --> Align
    Source -->|失败| Rollback["结束本次对齐，按来源处理回退或报错"]
```

三条路径都建立新的 Seek 身份。帧命中不意味着已经交换缓冲，包命中也不意味着可以复用旧 PCM。完整定位才走下面这张双轨点播成功时序图。`postSeek()` 由主线程同步调用，真正的输入定位在 demux 线程执行。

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
    P->>P: releaseAudioSeekGateLocked 设置 audioResumePending
    P->>Dev: tick 检查仍在播放后启动或恢复设备
    Dev-->>P: 首段有效 PCM 提交 → markSeekAudioAligned
    P->>P: checkSeekProgress → SeekCoordinator::evaluate
```

- **入队与呈现**：`videoAligned` 只表示目标帧已入队，`videoPresented` 才表示宿主已交换目标画面。`audioPrerolled` 表示已有可消费的 PCM，`audioAligned` 在正常播放路径上由有效提交确认。若把后者作为恢复设备的前提，设备将一直等不到第一次提交。
- **过期与失败**：`requestId` 标识定位请求，读包代际、包 serial 和帧 epoch 分别保护在途读取与队列内容。呈现确认也必须匹配当前代际。设备清缓存失败则进入 `ERRORED`，不发布新代际。
- **暂停与缺轨**：暂停时允许更新画面，保留待播 PCM，恢复播放后才放行。纯音频或视频已耗尽时不等画面；纯视频不等 PCM。音频先耗尽而视频仍在继续时，切换到外部时钟。已确认的流尾与暂时缺包分别处理。
- **测量边界**：`seekInternal()` 会预写 `lastRenderedPTS_`，不能用它证明画面已经更新。探针分别记录入队、交换缓冲与有效 PCM 提交，验收方法见 §16.4。

#### 7.2.1 音频放行与完成判定

`checkSeekProgress()` 先判断是否能让设备开始消费，再调用 [`SeekCoordinator::evaluate`](../src/core/SeekCoordinator.cpp) 判断本次定位是否完成。**第一关要求有 PCM 可播，第二关才要求 PCM 已提交**。如果第一关也等提交，设备永远没有机会消费第一段音频。

```mermaid
flowchart TD
    Snap["audioCallbackMutex 内取同代快照<br/>统计队列、提交区间和 EOF"] --> Tail["输入已就绪时补齐已耗尽分支的标志<br/>下一次快照可见"]
    Tail --> Gate{"设备仍被门控且已经清空<br/>canResumeAudio 满足？"}
    Gate -->|是| Release["更新音频时钟并解除门控<br/>设置 audioResumePending，本轮返回"]
    Release --> Tick["播放中的 tick 激活设备"]
    Tick --> Submit["设备提交有效 PCM<br/>markSeekAudioAligned"]
    Submit -.->|下一次检查| Snap
    Gate -->|否| Ready{"未退出、非直播且 demuxReady？"}
    Ready -->|否| Idle["Idle：本轮不判定超时"]
    Ready -->|是| Drain{"音频已耗尽，视频已呈现且未结束<br/>仍用音频时钟？"}
    Drain -->|是| Ext["AudioDrained：切外部时钟<br/>起点取画面与音频时钟较大值"]
    Drain -->|否| Both{"视频和音频分别满足完成条件？"}
    Both -->|是| Done["Completed：本次判定完成"]
    Both -->|否| Paused{"暂停且视频已就绪<br/>还有缓冲、待提交或未播完的 PCM？"}
    Paused -->|是| Wait["Waiting：等待下一次检查"]
    Paused -->|否| Deadline{"对齐超时？"}
    Deadline -->|否| Wait
    Deadline -->|是| Timeout["TimedOut：保持门控、abort 队列<br/>释放锁后暂停设备和时钟，进入 ERRORED"]
```

| 条件 | 必要证据 | 不足以证明 |
| --- | --- | --- |
| 放行设备 | 有音频、非暂停、非直播、未退出、输入就绪、音频已预滚；视频不存在、已结束或已入队且已呈现 | 仅 `audioQueueSize > 0` |
| 视频完成 | 无视频分支、视频已耗尽，或 `videoReady && videoPresented` | 仅 `lastRenderedPTS_` 等于目标值 |
| 音频完成 | 无音频分支、音频已对齐，或双轨媒体中音频已耗尽 | 仅 `audioPrerolled` 或帧队列为空 |

### 7.3 网页点播的定位路径

**HLS**：`HlsStreamResolver` 在后台解析点播清单。可验证的静态清单可以从目标分片构建候选输入，复用初始化段并校验时间轴。直播、滑动窗口和不支持的清单不能套用这个索引。`HlsSeekDeadline` 限制准备与恢复耗时，失败时由控制路径决定重试或回到原生定位。

**HLS 的回退顺序**见下图。每一层都有资格检查；`forceSourceRefresh_` 会跳过旧地址的常规尝试，已被新代次抢占的工作不会继续安装。图中的「失败」包括该层不适用。

```mermaid
flowchart TD
    Start["进入 HLS 定位，记录目标和读包代次"] --> Force{"必须刷新来源？"}
    Force -->|否| Index{"点播索引存在，目标分片可验证？"}
    Index -->|是| Prime["构造目标播放列表，复用初始化段<br/>核对流参数并 primeHlsSeek"]
    Prime -->|成功| Install["复核代次，安装候选并发布定位结果"]
    Prime -->|失败| Native
    Index -->|否| Native{"原输入允许原生定位且状态可用？"}
    Native -->|是| Reuse["原输入 seek，必要时校验首包"]
    Reuse -->|成功| Ready["hls-reuse：沿用当前输入"]
    Reuse -->|失败| Update
    Native -->|否| Update["有更新的静态清单时再尝试索引"]
    Update -->|成功| Install
    Update -->|仍失败且允许重开| Reopen["新开候选，带入当前轨道选择<br/>快速探测失败时可重新完整探测"]
    Reopen -->|兼容且定位成功| Install
    Reopen -->|不可定位且确认滑动窗口| Reject["保留原输入，不强行当作静态点播"]
    Reopen -->|其他失败| Refresh
    Force -->|是| Refresh{"非 Direct、未确认滑动窗口<br/>且预算未耗尽？"}
    Refresh -->|是| Resolve["refreshForSeek 更新来源<br/>尝试新索引或重新打开兼容输入"]
    Resolve -->|成功| Install
    Resolve -->|失败| Reject
    Refresh -->|否| Reject
    Reject --> Rollback["用已提交的音频或视频时钟回退 UI 位置<br/>取消本次对齐，按需解除音频门控"]
```

**DASH**：分离轨按以下顺序尝试复用，前一条不满足时才重建输入。

1. `Player` 尝试在已排队的帧或压缩包覆盖范围内前跳。`DashPacketSource::rewind` 还能从当前输入的连续历史中回放，要求视频关键帧、DTS 和音频覆盖同时成立。
2. `DemuxWorker` 创建私有候选。`DashMerger` 并行打开两轨、定位并读取首包，保留原时基；`DashSeekIndex` 的平坦 sidx v0/v1 只作提示，首包 PTS 和独立访问点不匹配时按原目标重新定位。
3. 视频先就绪时，已验证的压缩包可交给原 `DecodeWorker` 预滚。`PacketQueue` 暂缓目标帧提交，直到双轨验证通过；候选失败、被抢占或停止时使临时代次失效。已预送的包仍经过历史与录制路径，不重复送解码器。
4. 同一媒体会话可复用网络资源，但不共享 AVIO 游标和解封装上下文。`DashPacketSource` 直接投递 `AVPacket`，无需中间 MKV 或 IPC 管道。

| 层次 | 作用与边界 |
| --- | --- |
| `DashHttpPool` | macOS / Windows 上符合条件的直连 HTTPS 点播按轨维护两个连接槽。初始探测和定位优先槽 0，视频续读优先槽 1。代理及不支持的请求回退 FFmpeg。 |
| `DashRangeStream` | 每个读取器一个在途窗口。已知总长时按完整的 32 KiB 块交付，最后一块等待请求成功。新定位期间旧播放暂缓读取，取消或失败后解除等待。 |
| `Mp4RangeCache` | 每轨 32 MiB，最多保护四个定位区间，每个不超过 4 MiB，保护区计入原预算。URL、请求头或 Cookie 改变时不复用旧会话缓存。 |
| `DashPacketSource` | 候选间不共享包队列。历史保留最多 2048 包、12 MiB，与网络压缩块缓存独立。 |
| `HotGop` / `HardwarePreroll` | 短尾解码结果与压缩块是不同层次。压缩数据全部命中仍可能需要恢复参考链。AVC 预滚仅在确认目标前非参考切片时省略提交，保留完整回放链，不据耗时切换软硬解。 |

排查回跳先看 `DASH_GOP` 的 `full` 和 `fetched`，再对比 `SEEK_PROFILE` 的 `packetWaitMs` 与 `hardwareMs`。`DASH_HTTP` 包括后台续读，不能直接相加为定位耗时。详见[探针与对照方法](../tests/integration/README.md)。

#### 7.3.1 DASH 候选与缓存复用

入口分别是 [ExtractedStream::canCacheDashSeek](../include/FluxPlayer/utils/MediaSource.h)、[DemuxWorker::restartDashMerger](../src/core/DemuxWorker.cpp) 和 [DashMerger](../src/utils/DashMerger.cpp)。**来源允许缓存、会话允许复用、目标字节实际命中**是三个不同问题。浏览器捕获和 yt-dlp 走相同资格判断。

```mermaid
flowchart TD
    Start["完整 DASH 定位请求"] --> History{"已读包历史满足关键帧、DTS<br/>和音频覆盖条件？"}
    History -->|命中| Replay["在当前输入重放历史包"]
    History -->|未命中| Candidate["新建候选 DashMerger<br/>复制轨道描述，独立读游标和包队列"]
    Candidate --> Eligible{"首次尝试且可缓存？<br/>非直播、有时长、Native DASH<br/>Browser 或 YtDlp"}
    Eligible -->|是| Match{"双轨 URL、请求头和 Cookie<br/>与上个会话匹配？"}
    Match -->|是| Share["允许沿用缓存块，缺失部分再请求"]
    Match -->|否| Fresh["不复用旧会话数据"]
    Eligible -->|否| Fresh
    Share --> Open["并行准备视频与音频输入"]
    Fresh --> Open
    Open --> V["视频：验证时间与独立访问点<br/>满足条件时可先预滚"]
    Open --> A["音频：验证定位与首包"]
    V --> Both{"waitReady：双轨都可提交？"}
    A --> Both
    Both -->|否| Retry{"未被抢占且还有预算和尝试次数？"}
    Retry -->|是| Candidate
    Retry -->|否| Reject["结束旧候选，不提交其临时结果"]
    Both -->|是| Current{"锁内复核 seekGeneration、requestId<br/>和 shouldQuit"}
    Current -->|过期或停止| Reject
    Current -->|仍有效| Install["commitPreparedStream，发布媒体会话<br/>替换包源，通知旧 merger 停止"]
    Install --> Retire["锁外回收旧 merger"]
    Replay --> Consume["当前代次继续解码与呈现"]
    Retire --> Consume
```

`seekGeneration_` 保护读包操作，`SeekState::generation()` 保护整次用户定位。候选等待完成后仍可能有新请求到达，所以提交前要在 `audioCallbackMutex_` 和 `seekMutex_` 保护下再次核对。缓存命中只能减少网络读取，不能免除双轨验证和呈现确认。

**重试耗尽与过期不是同一种失败**：重试耗尽后保留旧管线，读包线程通过 `failedDashSeekSerial_` 报告包序号；`pumpCommands()` 仅在当前队列序号仍匹配且播放器未退出时提示失败。过期结果不应给新的 Seek 弹出错误提示。

#### 7.3.2 读包失败、重试与真正的 EOF

定位失败和正常播放中断流不是同一条路径。下面从 [DemuxWorker::run](../src/core/DemuxWorker.cpp) 的读包结果分支开始。新定位请求或退出信号可以抢占恢复过程；图中省略了每个等待点重复的取消检查。

```mermaid
flowchart TD
    Read["读包未取得新包"] --> Class{"返回值及来源"}
    Class -->|Again| Again["等待 10 ms，继续读包"]
    Class -->|DASH 队列结束| Dash{"生产端也成功结束？"}
    Dash -->|否| Error["视为读取错误，不伪装 EOF"]
    Dash -->|是| Eof["正常 EOF：发空包并等待解码排空"]
    Class -->|普通点播 EOF| Eof
    Class -->|非 EOF 错误| Error
    Class -->|非 DASH 直播中断| Retry["退避等待，可被退出或待处理 Seek 打断"]
    Error --> Web{"非直播且不是 Direct 来源<br/>仍有网页恢复次数？"}
    Web -->|是，DASH| D["标记 dashRecoveryPending<br/>控制线程重新发起定位"]
    Web -->|是，单路| S["按当前主时钟投递 Seek<br/>优先处理符合条件的 HLS 瞬断"]
    D --> Pending{"已收到新的 Seek？"}
    S --> Pending
    Pending -->|是| Seek["转入定位流程，不再按旧错误重试"]
    Pending -->|否| Transient{"非 DASH 直播或定位后暂态读错误？"}
    Web -->|否| Transient
    Transient -->|是| Retry
    Transient -->|否| Fatal["记录 inputReadFailure，退出读包循环"]
    Retry -->|重试耗尽| Fatal
    Retry -->|还有预算| Reopen{"直播、每第 3 次失败<br/>且有重开地址？"}
    Reopen -->|否| Next["下一轮读包"]
    Reopen -->|是| Replace["结束旧录制，重开输入<br/>非直链可尝试刷新地址"]
    Replace -->|成功| Reset["刷新包帧代次，重新等待首个关键帧"] --> Next
    Replace -->|未成功且未取消| Next
```

| 预算 | 所属操作 | 超出时的含义 |
| --- | --- | --- |
| 网页点播最多 2 次恢复，距上次恢复超过 60 秒重置 | 非直链点播的读包错误 | 不再为该轮错误继续发起网页恢复，转后续错误判定 |
| 最多 30 次重试，退避上限 3000 ms | 非 DASH 直播或定位后的暂态读取错误 | 上报输入失败，不触发正常播放完成回调 |
| 30 秒总预算 | `restartDashMerger` 的候选准备 | 终止该次 DASH 重建，不与前两种计数器混用 |

### 7.4 长 GOP 定位与倍速追赶

点播定位需要从可解码的位置向前解码。`VideoDecoder::canSkipDuringSeek()` 仅对具有有效 PTS、远离目标的 H.264/HEVC 非关键包允许跳过非参考帧；目标前至少保留 0.5 秒的正常解码区间。未到目标的画面在格式转换前丢弃。预解码 PTS 持续推进时，`DecodeWorker` 可在有限时间内重置对齐计时器。对齐预算不是端到端耗时上限，参考帧密集或网络读取慢时仍需等待。

倍速播放不重新定位输入。音频解码线程按 `playbackRate_` 处理 PCM，视频调度按主时钟选择到期画面。点播快放持续落后时，解码线程可通过 `PacketQueue::skipToKeyframe()` 从已缓存的关键帧追赶，不移动音频位置。慢放可由 `FrameInterpolator` 生成中间帧。

开启**循环播放**后，`handleLoopRestart()` 回收旧线程并清空队列。普通输入直接定位到起点，DASH 点播则[重建两路输入](网页视频播放技术方案.md#dash-点播循环播放)。用户停止时 `userStopped_` 会阻止自动重播。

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
flowchart TB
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

首页、播放底栏、字幕、设置等常规界面由 Lua surface 描述。轨道面板由 `Controller::renderTracks()`、快捷键帮助由 `PlaybackHost::renderShortcutHelp()` 直接使用 ImGui 绘制，两套皮肤共享；续播询问使用系统对话框。

```mermaid
flowchart TB
    Lua["<id>.lua 单文件皮肤"] --> Loader["LuaSkinLoader<br/>静态 token → SkinSnapshot"]
    Loader --> SM["SkinManager<br/>三层搜索 · 原子快照 · 热加载"]
    SM --> RT["LuaSkinRuntime<br/>沙箱 VM · surface 执行"]
    RT --> W["FluxUI Widget 树<br/>emit DrawCommand"]
    W --> BE["IFluxUIBackend"]
    BE --> ImGui["ImGuiBackend<br/>DrawList · 输入快照 · BackendEvent"]
    ImGui --> Host["C++ 宿主<br/>HomeScreen / Controller / ..."]
    Host -->|"ui.getData 注入数据"| RT
    Host -->|"handleLuaAction 白名单"| Schema["SettingsSchema<br/>校验 → Config 写入"]
    Host --> Panels["共享 ImGui 窗口：轨道 / 快捷键帮助"]
```

- `SettingsSchema` 是「键名 → 类型 + read + write + 副作用」的注册表；新增设置只改这张表，不碰绘制代码。
- 皮肤操作（切换/重载）在 surface 渲染回调里只登记意图，本帧结束、`luaMutex_` 释放后才落地，避免非递归锁自死锁。
- `UiLanguage` 维护 en/zh 文案（`Config::uiLanguage`），内置中文字体随资源分发。
- `Controller` 暴露给播放侧的是 `Player&` + 只读快照；播放开始后通过 `renderCallback_` 每帧 `processInput() + render()`。

---

### 11.1 快捷键与浮层

```mermaid
flowchart TD
    Event["GLFW 键盘事件：key、action、mods"] --> Filter{"按下或重复，且未使用<br/>Alt / Ctrl / Super？"}
    Filter -->|否| Ignore["不触发播放器快捷键"]
    Filter -->|是| Focus{"正在输入文本，或重复事件不是左右键？"}
    Focus -->|是| Ignore
    Focus -->|否| Key{"KeyMap.intentFor"}
    Key -->|左右键| Can{"canSeekByKey？"}
    Can -->|否| Warn["显示不可定位提示"]
    Can -->|是| Batch["累加 SeekBatch 目标<br/>到期后再次校验并投递 Seek"]
    Key -->|空格| Play["暂停或恢复命令"]
    Key -->|上下键或 M| Volume["直接设置音量或静音"]
    Key -->|浮层和返回| Panel["交给主线程管理界面状态"]
```

**浮层与返回键**：`T`、`?` 和 `Esc` 不需要等待下一批播放命令。`T` 与鼠标点击最终进入同一个面板入口；下图只展开按键的消费顺序。

```mermaid
flowchart TD
    Key{"界面按键"} -->|问号| Help["切换共享帮助面板"]
    Key -->|T| Tracks["关闭帮助"]
    Lua["皮肤按钮 toggleTracks"] --> Panel["Controller.toggleTracks"]
    Tracks --> Panel
    Panel --> Guard{"设置页正在显示？"}
    Guard -->|否| Toggle["切换轨道面板"]
    Guard -->|是| Keep["保留设置页，不叠加轨道面板"]
    Key -->|Esc| Top{"帮助已打开？"}
    Top -->|是| Dismiss["本次只关闭一层"]
    Top -->|否| Overlay{"dismissOverlay 消费了按键？"}
    Overlay -->|是| Dismiss
    Overlay -->|否| Full{"窗口全屏？"}
    Full -->|是| Leave["恢复窗口模式"]
    Full -->|否| Quit["player.quit：结束当前会话"]
```

- `Window` 将键值、动作和修饰键交给 `PlaybackHost`。`KeyMap::intentFor` 区分按下、重复、Shift 和文本输入状态；`T` 与两套皮肤的 `toggleTracks` 汇入同一入口，`?` 面板即使控制栏隐藏也可以显示。
- `SeekBatch` 累加方向键目标，空闲 90 ms 或首个请求后 300 ms 提交，提交前再次检查可定位性。短跳为 5 或 16 秒，Shift 固定 30 秒。这里的按键合并和控制线程的连续命令合并是两层机制。
- Esc 先关帮助，再调用 `Controller::dismissOverlay()` 处理轨道、设置、亮度、Lua 菜单、媒体信息和统计；没有浮层时才退出全屏，最后才 `quit()`。`SkinManager::dismissPlaybackMenu()` 每次只清除一个菜单状态，不能在持有 Lua 渲染锁的动作回调中重入。
- `Window::setSubtitleDropCallback` 在播放时接管文件拖放，销毁 Controller 时恢复先前回调。共享窗口返回首页后不应再向旧 Controller 投递文件。

视觉稿：[首页](../source/UI/skins/cyberpunk-neon/mockup_home.svg) · [播放底栏](../source/UI/skins/cyberpunk-neon/mockup_player.svg) · [续播设置](../source/UI/skins/cyberpunk-neon/mockup_playback_settings.svg) · [轨道与字幕](../source/UI/skins/cyberpunk-neon/mockup_tracks.svg) · [快捷键](../source/UI/skins/cyberpunk-neon/mockup_shortcuts.svg)。后两份为共享窗口的局部视图，不是新增 Lua surface。

## 12. 旁路子系统

内嵌字幕解码仍在 demux 线程执行。录制在该线程分发包引用，写盘移到每个输出的独立线程；下载和离线导出也有各自的执行路径。

```mermaid
flowchart TB
    Home["HomeScreen"] -->|打开媒体| P["播放会话"]
    P --> Sub["内嵌字幕<br/>demux 线程解码 → SubtitleManager → UI 按播放时间查询"]
    P --> Rec["录制<br/>有界 FIFO → 写线程转封装，不重编码"]
    P --> Dl["下载<br/>Downloader 独立线程（VOD / 直播保存）"]
    Home --> Mg["合并<br/>VideoMerger 工作线程 + 帧预览线程"]
    Home --> Sr["超分<br/>VideoSuperResolutionExporter（ONNX）"]
    CLI["命令行 --sr-export"] --> Sr
    P --> Main["startPlayback / runWithHistory"] --> Hist["观看历史<br/>HistoryStore JSON（LRU 10）"]
```

### 12.1 录制与下载的资源边界

**录像和录音跟着播放输入走，下载另开输入。** 前者需要在替换输入之前封口，后者按保存任务的网络状态和文件状态决定是否续写。两条路径都不能仅凭按钮变成「停止」就判定文件已保存。

```mermaid
sequenceDiagram
    autonumber
    participant C as 主线程
    participant S as RecordingService
    participant D as DemuxWorker
    participant W as 每路独立 Writer
    participant F as Recorder / 文件
    C->>S: 处理录制命令，登记开始请求和路径
    D->>S: processPendingRequests，传当前输入描述
    S->>W: 为录像或录音创建对应写线程
    loop 接受录制包期间
        D->>S: 分发压缩包，播放解码使用另一份引用
        S->>W: enqueue 包引用与流索引
        alt 写入进度正常
            W->>F: 按顺序转封装写入
        else 超过预算或写入失败
            W-->>S: 该路停止接收并报告错误
            S-->>C: 主线程消费错误并通知 UI
        end
    end
    alt 用户正常停止
        C->>S: 登记停止请求
        D->>S: 处理请求，停止对应输出接收
    else 旧输入即将替换
        D->>S: 直播重开前结束录制
        Note over C,S: 画质替换时由控制线程在旧 Worker 退出后执行
    end
    S->>W: 正常停止时排空剩余包
    W->>F: 封口并关闭，检查结果
    W-->>S: 发布最终状态或错误
```

下图对应 [Downloader::downloadLoop](../src/utils/Downloader.cpp)。网络重连只恢复保存任务，不切换播放器正在消费的队列。

```mermaid
flowchart TD
    Start["Downloader.start：复制当前媒体会话"] --> Open["独立线程打开单路或分离轨输入<br/>必要时刷新地址并检查兼容性"]
    Open --> Output["识别 VodDownload / LiveSave<br/>创建临时文件并写文件头"]
    Output --> Loop["runWriteLoop：写包并更新进度"]
    Loop -->|点播暂停| Pause["关闭连接，等待恢复"]
    Pause -->|恢复| Reconnect["重开并定位续写位置"]
    Loop -->|可恢复的网络故障| Reconnect
    Reconnect -->|兼容且成功| Loop
    Loop -->|结束、取消、停止或写入失败| Close["写文件尾，关闭输入和输出"]
    Reconnect -->|恢复失败| Close
    Close --> OK{"写入、封口、关闭均成功？"}
    OK -->|否| Fail["通知失败，清理未提交的临时文件"]
    OK -->|是| Cancel{"点播且已取消？"}
    Cancel -->|是| Remove["通知已取消，删除临时文件"]
    Cancel -->|否：自然结束或直播停止| Rename{"不覆盖已有文件地提交最终路径"}
    Rename -->|失败| Fail
    Rename -->|成功| Done["保留最终文件，报告保存成功"]
```

---

## 13. 配置、资源与日志

- **配置**：`fluxplayer.ini`（`fluxplayer.ini.sample` 为模板），`Config` 单例内部互斥；`checkAndReload()` 检测 mtime 热重载；写回走 `AtomicFile` 防写坏。
- **资源定位**：`Config::getResourcePath()` 相对可执行文件查找着色器、字体、皮肤和模型。macOS / Windows 的 `StreamExtractor` 单独定位可执行文件旁的 `yt-dlp-runtime/`。CMake、Xmake 和发布脚本均须保留目录结构、`_internal` 和可执行权限。
- **提取器预热**：`main.cpp` 在 GUI 首页循环外创建 `ExtractorWarmup`，后台执行 `--ignore-config --no-plugin-dirs --version`。成功后在 `Config::getAppDataDir()` 写入 `yt-dlp-warmup`，按入口路径、入口与 `base_library.zip` 的修改时间判定是否重跑。退出时取消并回收线程。它不连接视频网站，与打开 DASH 后首段 GET 建立连接是两件事。
- **历史封面**由 `PlaybackHost` 提供播放画面，`HistoryThumbnail` 在后台缩放并编码，`HistoryStore` 将 JPEG 保存到应用缓存目录的 `thumbnails/`。已有封面可直接复用。
- **观看与操作偏好**：`getAppDataDir()` 下的 `history.json` 最多保存 10 条历史；`tracks/` 以本地规范路径、大小、修改时间的 SHA-256 摘要为文件名，保存轨道索引；`shortcut-step.txt` 单独保存短跳步长，`resumeMode` 在 `fluxplayer.ini`。删除历史与删除选轨偏好是不同操作。网络历史仍按原输入地址记录，轨道文件名的摘要不保护历史中的 URL。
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

### 14.1 构建与打包

在仓库根目录使用 CMake 3.16+ 或 Xmake 2.9.x。两者共享 `build/bin/`，不要并发向同一目录构建。切换生成器、编译器或架构时使用独立的 CMake 构建目录。

| 平台 | 环境与依赖 |
| --- | --- |
| macOS Apple Silicon | Xcode Command Line Tools、系统 libcurl，使用仓库内的 FFmpeg 预编译库 |
| Windows x64 | MinGW-w64、Ninja；可用 `setup_env.ps1` 初始化环境。CMake 需要与工具链匹配、启用 TLS 的 libcurl；Xmake 初次配置需联网获取静态库 |
| Linux | 使用发行版 FFmpeg、ALSA、libcurl 等开发包。Debian 系列需要 `libavformat-dev libavcodec-dev libavfilter-dev libavutil-dev libswscale-dev libswresample-dev libasound2-dev`；Fedora 对应 `ffmpeg-devel alsa-lib-devel` |

```sh
# Xmake
xmake f -m release
xmake build FluxPlayer
xmake run FluxPlayer

# 或 CMake（macOS / Linux）
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --target FluxPlayer --parallel
./build/bin/FluxPlayer
```

```powershell
# Windows PowerShell：MinGW + Ninja
cmake -S . -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build/cmake --target FluxPlayer --parallel
.\build\bin\FluxPlayer.exe
```

- **诊断**：调试构建使用 `xmake f -m debug` 或 `-DCMAKE_BUILD_TYPE=Debug`。TCP 日志是可选编译功能：`xmake f --tcp_log=y` 或 `-DENABLE_TCP_LOG=ON`，仅在受信环境启用。文件日志、端口和目录设置见 [配置示例](../fluxplayer.ini.sample)。
- **运行时布局**：macOS / Windows 分别从 `third_party/yt-dlp/macos/`、`third_party/yt-dlp/windows-x64/` 部署整个 `yt-dlp-runtime/`，保留入口程序、执行权限及 `_internal/base_library.zip`。不要只拷贝可执行文件。FFmpeg 的维护与验证见 [FFmpeg 构建指南](../scripts/ffmpeg/README.md)；超分依赖见 [ONNX Runtime 说明](../source/onnxruntime/README.md)。
- **打包**：macOS 运行 [`./scripts/package_macos.sh`](../scripts/package_macos.sh) 生成 DMG；Windows 使用 Inno Setup，运行 [`scripts/package_windows.ps1`](../scripts/package_windows.ps1) 生成安装程序。产物在 `dist/`。分发前核对第三方许可与对应源码要求，特别是 [央视模块](../third_party/cctv_h5e/README.md)。
- **专项文档**：[Lua 皮肤系统](v0.8.5%20Lua皮肤系统技术方案.md) · [网页视频播放](网页视频播放技术方案.md) · [硬件解码](硬件加速解码技术文档.md) · [纯音频](纯音频播放技术方案.md) · [倍速](播放速度技术方案.md) · [截图](截图技术方案.md) · [视频合并](视频合并技术方案.md) · [离线超分](v0.9.2超分技术方案.md)。早期方案的规划内容以当前实现为准。

## 15. 阅读入口

| 文件 | 重点 |
| --- | --- |
| `src/main.cpp` / `include/FluxPlayer/utils/ResumePolicy.h` | GUI、CLI 启动，续播资格与历史保存顺序 |
| `src/decoder/TrackSelection.cpp` / `src/core/Player.cpp` | 轨道排序、偏好、候选准备与安装 |
| `src/subtitle/ExternalSubtitle.cpp` / `src/ui/Controller.cpp` | 外挂载入、时间查询、显示和切换 |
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

#### 16.2.1 退出与循环

`tick()` 返回 `false` 只是退出本轮播放循环，**不是自然播完的证据**。播放器把「是否播放完」「是否还要循环」「何时释放资源」分开处理。

```mermaid
flowchart TD
    Eof["demuxFinished，启用分支已排空<br/>无待完成 Seek，非图片"] --> EndFlag["无读错误才设置 reachedEnd"]
    EndFlag --> Exit["离开内层播放循环"]
    User["退出播放、停止或关闭窗口"] --> Stop["设置用户停止意图，禁止自动循环"] --> Exit
    Fault["读取错误或播放故障"] --> Exit
    Exit --> Read{"inputReadFailure 非零？"}
    Read -->|是| Error["转 ERRORED，主线程报告输入错误"]
    Read -->|否| Notify["非错误状态且注册了回调<br/>调用 playbackFinishedCallback"]
    Error --> Shutdown["shutdownWorkersAfterRun"]
    Notify --> Restart{"handleLoopRestart：循环已开、未手动停<br/>时长有效、非直播、资源可用且无错误？"}
    Restart -->|是| Join["中止队列并回收旧 Worker"]
    Join --> Dash{"DASH 分离流？"}
    Dash -->|否| Seek["在原输入上定位到 0 秒"]
    Seek -->|成功| Again["重启 Worker，回到外层循环"]
    Seek -->|失败| Error
    Dash -->|是| Reopen["启动前投递 0 秒定位请求<br/>新读包线程重建音视频输入"]
    Reopen -->|成功| Resume["从首帧恢复播放"]
    Reopen -->|重试耗尽| Error
    Restart -->|否| Shutdown
    Shutdown --> Cancel["撤销画质准备，先停止音频回调"]
    Cancel --> Workers["中断输入，abort 队列<br/>依次 join 读包、视频、音频 Worker"]
    Workers --> Return["宿主返回，runWithHistory 等待写入并保存最终位置"]
    Return --> Close["销毁 Controller，player.close 回收会话、录制和渲染资源"]
    Close --> Gui{"GUI 共享窗口仍打开？"}
    Gui -->|是| Home["回到首页"]
    Gui -->|否| Term["结束程序"]
```

排查停止后卡住时，按顺序看：音频回调是否退出、阻塞 I/O 是否收到中断、队列是否 `abort` 唤醒了 EOF 停泊线程、录制写线程是否仍在封口。`close()` 也允许不经过 `run()` 单独调用，不能依赖下一轮命令泵完成清理。

### 16.3 录制背压和暂停

- **播放中**：每个输出按顺序写包，预算包含正在写的包。默认上限为 32 MiB、4096 包、每轨 16 秒，任一项超过上限即停止该路录制并告警，不静默丢包。点播缓存充足时可在半水位先放慢读取。
- **录制中暂停且没有定位请求**：直播继续向录制分发，跳过播放分支，恢复时等可用关键帧，并非时移回放；点播停在当前位置，写线程仍可排空积压。定位请求不受这一暂停分流规则阻挡。
- **停止**：先停止接收，再排空和关闭。无进展超时依赖协作中断，不保证强制结束阻塞的系统调用。写入耗时统计默认关闭。

### 16.4 验证范围与建议

`ResumeTests` 覆盖阈值、同路径替换和网络内容匹配，`TrackSelectionTests` 覆盖排序及无效候选，`SubtitleTests` 覆盖文本、外挂解析和时间边界，`PlaybackShortcutsTests` 覆盖输入焦点、步长、按键合并与返回顺序。以上用例不能替代设备和窗口验证。

真实切轨探针使用专门的测试副本，需至少两条可解码音轨、两条文字字幕，且目标字幕在 3.3 秒之后有可显示的内容。探针会保存该文件的选轨偏好。分别准备同格式音轨、不同采样率或声道、纯音频样本；需要可初始化的图形会话和音频设备。

```sh
cmake --build build-core-tests --target FluxPlayerProbe --parallel
./build/bin/FluxPlayerProbe /path/to/multi-track.mkv --tracks
```

探针先暂停并切轨，再恢复、跳到 3 秒、读取字幕并重开文件。`PROBE tracks step=5` 表示完成播放阶段，**还需退出码为 0** 才表示重新打开后的音轨、字幕索引也匹配。续播另测：播放超过 10 秒后退出，重开分别选继续和从头，验证自然结束清零、立即手动 Seek 以及全屏多层 Esc。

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
