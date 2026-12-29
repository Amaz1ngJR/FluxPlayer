# FluxPlayer

![平台](https://img.shields.io/badge/平台-macOS%20%7C%20Windows%20%7C%20Linux-blue)

<div align="center">
  <img src="source/pic2.png" width="720" alt="FluxPlayer" />
</div>

[![FluxPlayer 首页，左侧打开文件或网址，右侧显示观看历史与已看进度](source/UI/skins/cyberpunk-neon/mockup_home.svg)](source/UI/skins/cyberpunk-neon/mockup_home.svg)

FluxPlayer 是一款面向 macOS、Windows 和 Linux 的桌面播放器。可以直接打开本地视频、音乐和网络流，也可以从上次停止的位置继续观看，切换原声与配音，或加载自己的字幕。

**刚下载源码？** 直接看 [构建与运行](#构建与运行)，按平台选择 [macOS](#macos-快速启动)、[Windows](#windows-快速启动) 或 [Linux](#linux-快速启动)。已经安装播放器的用户可以从[开始播放](#开始播放)读起。

[功能特性](#功能特性) · [支持格式](#支持格式) · [跨平台支持](#跨平台支持)

[开始播放](#开始播放) · [控制按钮](#ui-控制按钮) · [快捷键](#快捷键) · [断点续播](#断点续播) · [音轨与字幕](#音轨与字幕) · [弹幕](#弹幕) · [网页视频](#网页视频) · [保存与编辑](#保存与编辑) · [设置](#设置) · [常见问题](#常见问题)

[环境依赖](#环境依赖) · [构建与运行](#构建与运行) · [核心测试](#核心测试) · [打包环境搭建](#打包环境搭建) · [打包安装包](#打包安装包)

[配置文件](#配置文件) · [TCP 远程日志](#tcp-远程日志) · [文件日志](#文件日志) · [测试流地址](#测试流地址) · [项目结构](#项目结构) · [Lua 皮肤系统](#lua-皮肤系统) · [开发文档](#开发文档)

## 功能特性

- 🌏 支持简体中文和英文，两套内置皮肤均可在 **设置 → 外观** 中即时切换界面语言。
- 🎬 支持主流视频格式（MP4、MKV、AVI、FLV、MOV、WebM、MPEG-TS 等），详见[支持格式](#支持格式)。
- 🎵 支持纯音频播放（MP3、FLAC、WAV、AAC、M4A、OGG 等），自动展示内嵌专辑封面。
- 📂 支持拖放打开本地视频、音频和图片，也可在启动时直接指定文件路径或网络地址。
- 🖼️ 支持图片查看（JPG、PNG、YUV I420、NV12）。
- 🌐 支持网络点播、直播及摄像头视频流（RTSP、RTMP、HTTP/HTTPS、HLS、DASH）。
- 📡 支持网络自适应缓冲与断流重连，进度条显示已缓存区间。
- 🌍 支持哔哩哔哩、YouTube 等[网页视频播放](#网页视频)，可通过内置浏览器预览并选择视频流，也可使用已有登录信息自动查找视频。
- 🎯 支持网页视频画质切换（360P、480P、720P、1080P 等），实际档位由片源提供，切换时尽量保持播放位置和暂停状态。
- 🔒 支持 HTTP / SOCKS5 网络代理，可分别配置代理地址和端口。
- ⚡ 支持硬件加速解码（macOS VideoToolbox / Windows D3D11VA），默认开启，兼容设备支持零拷贝播放。
- 🖥️ 支持 GPU 画面渲染，自动适配 BT.601、BT.709、BT.2020 色彩空间。
- 🌈 支持 HDR 色调映射（PQ / HLG），改善 HDR 视频在 SDR 显示器上的高光和色彩表现。
- 📐 支持等比适应、铺满裁切、拉伸和原始像素显示，拖动窗口时可锁定视频宽高比。
- 🔍 支持 Lanczos3（默认）、Bicubic、Bilinear 三种画面缩放方式，播放中可实时切换。
- ☀️ 支持播放亮度调节（0.25～2 倍），点击底栏亮度按钮即可展开调节滑条。
- 🎛️ 支持色温（4000～10000 K）、伽马、饱和度及去色带强度调节。
- 🔊 支持跨平台音频输出（macOS AudioToolbox / Windows WinMM / Linux ALSA）和音画同步。
- ⏩ 支持 0.5～16 倍速播放、默认倍速设置、慢放插帧及高倍速智能抽帧，可用档位随设备性能和视频分辨率调整。
- 🔁 支持本地文件和可定位的网络点播循环播放，包括音视频分离的 DASH 视频。
- ⏱️ 支持拖动进度条预览目标位置，暂停时也可跳转；长按左右方向键可连续快进或后退。
- 🕒 支持观看历史，两套皮肤均可查看最近 10 条记录、已看时长和进度条，点击标题即可重新播放。
- ▶️ 支持[断点续播](#断点续播)，可选择每次询问、总是继续或总是从头播放，适用于本地音视频及可定位的网络点播。
- 🎧 支持多音轨切换，按 `T` 查看语言、名称、编码和声道，选择原声或配音，本地文件可记住选轨偏好。
- 💬 支持内嵌文字字幕（SRT、ASS / SSA、WebVTT、mov_text），可在播放或暂停时切换字幕轨或关闭字幕。
- 📄 支持[外挂字幕](#音轨与字幕)（SRT、ASS、SSA、VTT），可自动匹配同名文件、拖入播放窗口或手动加载。
- 💭 支持 B 站视频和本地同名 XML [弹幕](#弹幕)，按 `D` 开关，可调整显示区域、密度、不透明度、字号和速度。
- ⌛ 支持字幕延迟微调（±10 秒）、底部边距、字号和自定义字体设置。
- ⌨️ 支持[快捷键](#快捷键)帮助（`?`），左右键可选 5 秒或 16 秒步长，按住 `Shift` 跳转 30 秒，`Esc` 逐层关闭浮层、退出全屏和结束播放。
- 📸 支持截图（`P`），可保存为 PNG、JPEG、YUV I420 或 NV12，支持截图通知、闪光和提示音。
- 🎥 支持录像，直接保存原始音视频流，无需重新编码。
- 🎙️ 支持单独录音，按音频格式自动选择 M4A 或 MKA 容器。
- 📥 支持[网络媒体保存](#下载点播与保存直播)，点播可暂停和恢复，直播停止后保留已录内容，分离的音视频可合并保存。
- ✂️ 支持[合并/剪切视频](#合并剪切视频)，可单独导出一个片段，也可从同一视频或多个视频中选取片段，拖动排序后合并。
- 🔎 支持[离线视频超分](#离线视频超分)，可选择内置或外部模型，设置输出分辨率、处理设备及音频保留方式。
- 📊 支持媒体信息（`I`）和实时播放统计（`S`），可查看帧率、丢帧数、码率、缓冲情况、解码方式、显卡及零拷贝状态。
- 🎨 内置 Cyberpunk Neon（霓虹）与 Minimal（极简）两套皮肤，支持自定义皮肤、播放中切换和热重载。
- ⚙️ 支持通过设置面板和 [INI 配置文件](#配置文件)管理播放、画面、字幕、代理、录制及界面偏好。
- 📝 支持[文件日志](#文件日志)和 [TCP 远程日志](#tcp-远程日志)，可调整日志级别，按日期和文件大小自动分卷。

## 跨平台支持

| 功能 | macOS | Windows | Linux |
| --- | --- | --- | --- |
| 本地视频、音乐、图片与网络流 | 支持 | 支持 | 支持 |
| 观看历史、断点续播、选轨、外挂字幕、快捷键 | 支持 | 支持 | 支持 |
| 硬件视频解码 | VideoToolbox | D3D11VA | 以软件解码为主 |
| 内置网页捕获与选流 | 支持 | 支持 | 暂不提供内置捕获窗口 |
| 离线视频超分 | Apple Silicon | Windows x64 | 暂不提供 |

> 表中列出各平台提供的功能，不代表所有设备均已实测。硬件解码和可用画质还受显卡、驱动、片源及网站权限影响。

## 构建与运行

**下载的是源码 ZIP，而不是安装包？** 先解压整个目录，在包含 `CMakeLists.txt`、`xmake.lua` 和 `third_party/` 的文件夹中打开终端。不要只复制 `src/`。如果是通过 Git 获取源码，先执行：

```sh
git clone https://github.com/Amaz1ngJR/FluxPlayer.git
cd FluxPlayer
```

以下三组命令**只需选择自己的平台**。默认使用 CMake，习惯 Xmake 的用户可以直接跳到 [Xmake 构建](#方式二xmake)。本机运行无需先制作安装包。

### 方式一：CMake

#### macOS 快速启动

适用于 Apple Silicon Mac。需要 Xcode Command Line Tools 和 CMake 3.16+。没有安装命令行工具时先执行 `xcode-select --install`，等待安装完成。CMake 可从[官网](https://cmake.org/download/)安装，或使用 Homebrew：`brew install cmake`。

```sh
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --target FluxPlayer --parallel
./build/bin/FluxPlayer
```

#### Windows 快速启动

Windows x64 推荐使用 **PowerShell + MSYS2 MinGW-w64 + Ninja**。未安装工具时，先按 [Windows 依赖](#windows-依赖) 准备编译器、CMake、Ninja 和 libcurl。以下示例使用 MSYS2 默认安装位置；如果安装在其他目录，请替换第一行。

```powershell
$mingw = 'C:\msys64\mingw64'
$env:Path = "$mingw\bin;$env:Path"
cmake -S . -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ "-DCURL_ROOT=$mingw"
cmake --build build/cmake --target FluxPlayer --parallel
.\build\bin\FluxPlayer.exe
```

如果使用的 libcurl 安装在其他位置，请将 `CURL_ROOT` 指向它的安装根目录。遇到 `Could NOT find CURL`，先确认安装的是 **MinGW x64 开发包**，而不是只有 `curl.exe` 的命令行程序。也可改用下方的 Xmake 方式自动获取该依赖。

#### Linux 快速启动

先安装 [Linux 依赖](#linux-依赖)。以下命令适用于使用系统 FFmpeg 的 X11 桌面环境；自行安装到其他目录时，请相应修改 `FFMPEG_ROOT`。

```sh
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release -DFFMPEG_ROOT=/usr
cmake --build build/cmake --target FluxPlayer --parallel
./build/bin/FluxPlayer
```

### 方式二：Xmake

使用 Xmake 2.9.x。macOS 在仓库根目录执行：

```sh
xmake f -m release
xmake build FluxPlayer
xmake run FluxPlayer
```

Windows 安装好 MSYS2 MinGW-w64 和 Xmake 后，在仓库根目录的 PowerShell 中运行初始化脚本。脚本会配置 MinGW 工具链；首次配置需要联网获取依赖。

```powershell
.\setup_env.ps1
xmake build FluxPlayer
xmake run FluxPlayer
```

### 构建成功后怎么用

不带参数启动会打开首页。将视频拖到窗口即可播放。也可以在启动时传入本地文件或网络地址，直接进入播放界面。路径含空格时加引号。

```sh
# macOS / Linux
./build/bin/FluxPlayer "./video.mp4"

# 使用 Xmake 启动
xmake run FluxPlayer "./video.mp4"
```

```powershell
# Windows PowerShell
.\build\bin\FluxPlayer.exe "D:\Videos\My Movie.mkv"
```

下次启动直接运行 `build/bin/` 里的程序即可，无需重复编译。**不要单独移动可执行文件**，应保留同目录的动态库、字体、皮肤、模型和网页视频运行时。要分发给其他电脑，请使用[打包安装包](#打包安装包)。

### 网页视频运行时（macOS / Windows）

仓库已内置 yt-dlp 目录版，正常构建时会一并复制，不需要另装 Python 或系统版 yt-dlp。

| 平台 | 仓库来源 | 相对播放器可执行文件的入口 |
| --- | --- | --- |
| macOS | `third_party/yt-dlp/macos/` | `yt-dlp-runtime/yt-dlp_macos` |
| Windows x64 | `third_party/yt-dlp/windows-x64/` | `yt-dlp-runtime/yt-dlp.exe` |

若提示缺少运行时，请检查整个 `yt-dlp-runtime/` 目录、`_internal/base_library.zip` 和 macOS 下的执行权限。Windows 内置网页还需要 WebView2 Runtime 和随程序提供的 `WebView2Loader.dll`。

### 常用构建选项

| 用途 | Xmake | CMake |
| --- | --- | --- |
| 配置调试版本 | `xmake f -m debug` | `cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Debug` |
| 启用 TCP 远程日志 | `xmake f --tcp_log=y` | `cmake -S . -B build/cmake -DENABLE_TCP_LOG=ON` |
| 增量构建播放器 | `xmake build FluxPlayer` | `cmake --build build/cmake --target FluxPlayer --parallel` |

重新配置后需要再次构建。CMake 会沿用第一次配置的生成器和编译器；更换工具链时请换一个构建目录。

### 构建目录约定

```text
build/
├── cmake/      # 上述 CMake 命令的缓存和中间文件
├── windows/    # Windows 初始化脚本配置的 Xmake 中间文件
└── bin/        # 播放器、动态库、运行时及资源
```

CMake 和 Xmake 的中间文件分开存放，但最终都写入 `build/bin/`。后执行的构建会覆盖同名产物，不要同时使用两套工具构建。

### 核心测试

核心测试无需打开播放器窗口或准备媒体文件。完成上面的环境配置后，选择一种方式运行。

**CMake + CTest**（在仓库根目录执行）：

```sh
cmake -S . -B build/cmake -DBUILD_TESTING=ON
cmake --build build/cmake --target FluxPlayerCoreTests --parallel
cd build/cmake
ctest --output-on-failure
cd ../..
```

**Xmake**：

```sh
xmake build FluxPlayerCoreTests
xmake run FluxPlayerCoreTests
```

两套构建系统均提供 `FluxPlayer`（播放器）、`FluxPlayerCore`（核心库）、`FluxPlayerCoreTests`（核心测试）、`FluxPlayerProbe`（播放探针）和 `FluxPlayerRecordProbe`（录制探针）。实际播放、定位、选轨和录制验证见[集成测试指南](tests/integration/README.md)与[验证范围](docs/ANALYSIS.md#164-验证范围与建议)。

## 使用方法

### 开始播放

| 想做什么 | 操作 |
| --- | --- |
| 打开本地视频或音乐 | 把文件拖到首页，或点击「打开本地文件」（Open Local File） |
| 播放网络流 | 将视频链接或网络流地址粘贴到首页输入框，点击旁边的播放按钮 |
| 重新观看 | 霓虹皮肤下，点击首页右侧「播放历史」中的封面或标题。小窗口可从顶部切换到「播放历史」。极简皮肤从首页的历史按钮进入 |
| 切换语言或外观 | 点击齿轮 → 外观，切换简体中文、英文或内置皮肤，不用中断播放 |
| 定位到某个片段 | 按住进度条拖动，查看目标时间，松开后跳转。灰色区段表示已缓存的内容 |
| 改变播放速度 | 点击底栏的倍速按钮。可用档位随设备和视频分辨率变化，最高支持 16 倍速 |

也可以从终端直接打开文件或网址，跳过首页。例如：`FluxPlayer "我的影片.mkv"`。完整的文件扩展名、编码和协议见[支持格式](#支持格式)。

### 本地文件与纯音频

打开没有视频画面的音频文件时，播放器自动进入纯音频模式。MP3、FLAC、M4A 等文件如果包含封面，会直接显示封面；没有封面时显示默认图片。暂停、跳转、倍速和断点续播同样可用。

### 进度条与跳转

进度条分别显示播放位置和已确认的缓存范围。拖动时先查看目标时间，松开后才跳转；暂停时也能定位。网页视频跳到未缓存的区间，可能需要等待片刻。直播或其他不可定位的来源会提示无法跳转。

## UI 控制按钮

以下以霓虹皮肤为例。移动鼠标可以唤出自动隐藏的控制栏，部分按钮只在当前媒体支持时显示。悬停可查看功能和快捷键。窗口变窄时，点击 **…** 可以找到收起的操作。

[![播放控制栏、媒体信息和播放统计，倍速与亮度面板已展开](source/UI/skins/cyberpunk-neon/mockup_player.svg)](source/UI/skins/cyberpunk-neon/mockup_player.svg)

| 按钮 | 功能 |
| --- | --- |
| ▶ / ⏸ | 开始播放、暂停或继续播放 |
| ⏹ | 停止当前播放 |
| 轨道（调节杆图标，`T`） | 选择音轨、关闭或切换字幕、加载外挂字幕 |
| 弹幕 | 位于画质按钮左侧，点击或按 `D` 显示或隐藏弹幕 |
| 摄像机 | 开始或停止录像，录制时显示时长和文件大小 |
| 麦克风 | 开始或停止录音 |
| 下载（左侧向下箭头） | 保存网络点播或直播。下载时再次点击可查看任务详情、暂停或取消 |
| 信息（`I`） | 查看封装格式、时长、本地文件大小、音视频编码与码率、画幅、位深、色彩、当前音轨和内嵌字幕数量 |
| 统计（`S`） | 查看本机网络曲线、播放器内存与 CPU 占用、整机硬解及硬编活跃率、媒体网速、缓冲时长、帧率、码率、丢帧和硬件解码状态 |
| 画质 / 当前清晰度 | 在来源提供的清晰度之间切换，例如 360P、720P、1080P |
| 倍速 / 当前速度 | 切换播放速度，选择 `1x` 恢复正常速度 |
| 亮度 | 点击设置左侧的亮度按钮，拖动竖向滑条。100% 为原始亮度 |
| 齿轮 | 打开[设置菜单](#设置菜单) |
| 扬声器 / 音量滑块 | 按 `M` 或点击扬声器切换静音。静音时灰色滑块显示记住的音量 |
| 全屏（最右侧四角图标） | 点击或按 `F` 进入或退出全屏 |

按 `I` 查看媒体信息。视频区的帧率来自源文件，估算的总帧数带有 `~` 标记。音频区显示当前音轨序号与总数，可按 `T` 切换。未提供的参数会自动省略。

按 `S` 打开或关闭播放统计。霓虹皮肤中的橙线显示本机上行，蓝线显示本机下行，每秒采样一次，保留近 30 秒的数据。两条线共用对数刻度，方便在下载高峰后观察较小的波动。左侧标注的是纵轴刻度，峰值取这段时间内上行和下行的最高速率。峰值不足 10 KB/s 时，图表上限固定为 10 KB/s 并标为「刻度上限」。下方两行显示最近一次采样的速率，读数会自动换算单位（1 MB/s = 1000 KB/s）。

本机流量包含其他应用，虚拟网络和隧道可能影响统计。媒体网速只统计当前播放源的读取量，命中缓存时可以为零。HLS 等无法直接取得分片字节数的来源会标注「估算网速」，按媒体包大小估算。本地文件显示「本地文件」。

内存显示 FluxPlayer 进程当前的常驻内存（RSS）。CPU 以单个逻辑核心为 100%，多线程运行时可能超过 100%。队列中的两个数字依次是视频帧数和音频帧数。

“整机媒体引擎”分别显示硬解和硬编的活跃时间占比，包含其他程序。统计栏打开时约每秒刷新一次，首次采样或缺少计数器时显示 `--`。底栏的硬解、硬编标记仍只反映当前播放链路。

- Apple Silicon 通过可选的系统 IOReport 计数器估算解码与编码设备的非空闲时间。引擎持续开启时可能达到 100%，此时仍有可能处理更多帧。该接口未公开，系统版本、芯片和沙箱权限都可能影响可用性。
- Windows 使用 GPU Engine 性能计数器，Linux 使用可选的 NVIDIA NVML。存在多个设备或引擎时，各项取支持该指标的设备或引擎中的最高值。

## 断点续播

打开上次未看完的影片时，默认会询问是否继续。例如上次看到 **32:18**，选择「是」从 32:18 继续，选择「否」从头播放。

在 **设置 → 播放 → 断点续播** 中，可以改为「每次询问」「总是继续」或「总是从头播放」。

[![播放设置中的断点续播选项](source/UI/skins/cyberpunk-neon/mockup_playback_settings.svg)](source/UI/skins/cyberpunk-neon/mockup_playback_settings.svg)

- 播放历史最多保留最近 10 条。播放时约每 30 秒保存进度，暂停和退出时也会保存。
- 最近播放的内容排在最前面。霓虹皮肤下可滚动浏览，悬停后点击右侧的 `×` 删除单条，也可在列表顶部点击「清空」并确认。删除历史不会删除媒体文件。
- 播放器从播放画面生成 320 × 180 的 JPEG 封面，保存在应用缓存目录的 `thumbnails/` 下。已有封面会复用，旧记录在下次播放时补图。删除、清空或自动淘汰历史时会一起删除对应封面。
- 前 10 秒、超过全片 95% 或已自然播放完毕的内容，下次从头开始。
- 支持本地视频、纯音频和可定位的网络点播。直播、无法定位的来源、已被替换的本地文件，以及无法确认是同一内容的网页视频，不自动续播。

## 音轨与字幕

播放时按 **`T`**，或点击底栏的 **轨道 [T]**。可以根据语言、名称、声道和默认标记选择原声、配音或字幕，也可以单独关闭字幕。本地文件会记住选轨偏好。

[![选择音轨、加载外挂字幕、调整延迟和底部边距](source/UI/skins/cyberpunk-neon/mockup_tracks.svg)](source/UI/skins/cyberpunk-neon/mockup_tracks.svg)

- **加载字幕**：将 `.srt`、`.ass`、`.ssa` 或 `.vtt` 文件拖入播放窗口，或在轨道面板选择「加载外挂字幕」。单个文件最大 8 MiB。
- **同名匹配**：把 `Midnight_Train.mkv` 和 `Midnight_Train.srt` 放在同一目录。若影片已有内嵌字幕，可按 `T` 改选同名外挂。
- **字幕早了或晚了**：早出现半秒就把延迟调到 `+0.50 s`，晚出现半秒则调到 `−0.50 s`。可以一键重置延迟和底部边距。字号和字体在 **设置 → 字幕** 中调整。
- **字幕显示为不支持**：PGS、DVB 等图形字幕暂不能显示，请切换文字轨或添加外挂字幕。ASS 以文字显示，不还原特效和复杂排版。

播放或暂停时均可切轨。录制、跳转或切换画质期间，请等待当前操作结束。直播和音视频分离的 DASH 来源暂不支持播放中换轨。

## 弹幕

打开 B 站 BV 或 av 视频页（支持 `?p=分P序号`），或将 B 站格式的弹幕文件与本地视频放在同一目录，例如 `电影.mp4` 和 `电影.xml`。点击播放栏的**弹幕**按钮或按 **`D`** 切换。每次打开视频时默认关闭，首次开启时才加载。没有弹幕时显示「暂无弹幕」，加载失败可以再次点击重试。

在 **设置 → 弹幕** 调整显示区域、密度、不透明度、字号和速度。修改即时生效并保存。支持普通滚动、反向滚动、顶部和底部固定弹幕，暂停、跳转和倍速播放时跟随视频。在线弹幕取自公开 XML，可能少于网页显示的数量。直播弹幕和特殊脚本弹幕暂不支持。

## 快捷键

按 **`?`**（`Shift` + `/`）查看快捷键面板，也可以在这里把左右键的步长从 5 秒改为 16 秒。

[![快捷键帮助与左右键跳转步长](source/UI/skins/cyberpunk-neon/mockup_shortcuts.svg)](source/UI/skins/cyberpunk-neon/mockup_shortcuts.svg)

| 快捷键 | 操作 |
| --- | --- |
| `Space` | 播放 / 暂停 |
| `←` / `→` | 后退 / 前进，默认 5 秒 |
| `Shift` + `←` / `→` | 后退 / 前进 30 秒 |
| `↑` / `↓` | 增大 / 减小音量 |
| `M` | 静音 / 取消静音 |
| `T` | 音轨与字幕 |
| `D` | 显示或隐藏[弹幕](#弹幕)，首次开启时加载 B 站视频弹幕或本地同名 XML 文件 |
| `F` | 进入 / 退出全屏 |
| `P` | 截图 |
| `I` / `S` | 媒体信息 / 播放统计 |
| `H` | 固定显示控制栏 / 恢复自动隐藏 |
| `?` | 快捷键帮助和跳转步长 |
| `Esc` | 每按一次返回一层：先关浮层，再退全屏，最后结束当前播放 |

例如，在全屏下打开轨道面板后，第一次按 `Esc` 关闭轨道面板，第二次退出全屏，第三次结束播放。若还有其他面板打开，每次只关闭一层。输入文字时，播放快捷键不会抢占按键。

## 网页视频

在 macOS 和 Windows 上，可以粘贴哔哩哔哩、YouTube 等网站的视频页面地址。网页是否能播放、有哪些清晰度，取决于网站和当前账号的访问权限。

1. 在首页粘贴网页地址并打开。在弹出的网页中登录（如有需要），点击网页里的播放按钮。
2. 在底部列表中核对预览和清晰度，选中目标视频，点击「播放捕获视频」。如果出现多个结果，注意区分正片和广告。
3. 也可以选择「完成登录」或「使用已有 Cookie 继续」，让播放器自动查找视频。播放后，若来源提供多个画质，可从底栏切换。

[![解析网络视频时显示当前步骤、已用时间和取消按钮](source/UI/skins/cyberpunk-neon/mockup_opening.svg)](source/UI/skins/cyberpunk-neon/mockup_opening.svg)

### 选择视频与清晰度

| 来源 | 使用提示 |
| --- | --- |
| 哔哩哔哩 | 在网页中选中要看的分集并开始播放，再从捕获结果中选择正片。部分清晰度需要登录或相应的会员权限 |
| YouTube | 先在网页里播放目标视频。可选画质可能少于原网页，某些视频无法交给外部播放器播放 |
| 央视直播与点播 | 部分频道和节目支持原生播放。捕获列表中出现「央视原生」时可选择该项；并非所有频道或节目都支持 |
| HLS 多画质来源 | 同一分辨率可能有多个码率。网络不稳定时可优先选择较低码率；若来源只有单一画质，则无法切换 |

切换点播画质时，播放器会尽量保留观看位置及播放或暂停状态。新画质准备期间仍可操作原视频。如果直播地址或登录状态已过期，可重新打开网页并选择视频。

**隐私提醒**：登录信息可能保存在本机，播放历史也会保留输入的原始地址。在共享设备上，请避免输入带有账号、密码或临时凭据的链接。清空播放历史不等于退出网站账号。

## 保存与编辑

| 功能 | 使用方法 |
| --- | --- |
| 截图 | 按 `P`。可选 PNG、JPEG、YUV 或 NV12。部分硬件解码模式无法直接截图，遇到提示时可关闭硬件解码后重新打开影片 |
| 录像与录音 | 点击摄像机或麦克风开始录制，图标变红，再次点击保存。截图和录制目录可在设置中查看或修改 |
| 保存网络媒体 | 点击左侧下载箭头。点播支持暂停和恢复，取消会删除未完成文件；直播点击停止后保留已保存部分。请仅保存有权使用的内容 |
| [合并/剪切视频](#合并剪切视频) | 添加一个视频，设置起点和终点后点击「导出片段」。添加多个片段后，点击「开始合并」按列表顺序导出 |
| [离线视频超分](#离线视频超分) | 首页选择 `Video Super Resolution`，导入本地视频并预览增强效果。当前支持 Apple Silicon Mac 和 Windows x64。导出前请确认输出设置，额外音轨、字幕和章节不会一并保留 |

### 截图、录像与录音

日常分享建议选择 PNG 或 JPEG。需要查看原始画面数据时，可选择 YUV（I420）或 NV12，截图旁会生成同名 `.txt` 文件，记录宽度、高度和像素格式。截图通知、闪光和提示音可以分别开关。

录像尽量保留片源的原始画质，不会把播放器的菜单和统计面板录进去。只想保留声音时选择 `Rec A`，录音会按音频格式保存为 M4A 或 MKA。停止录制后，等保存完成再关闭播放器。

### 下载点播与保存直播

先选好画质，再点击底栏左侧的下载箭头。点播任务显示完成百分比、速度、大小和预计剩余时间。暂停后可继续；**取消会删除未完成的文件**。音视频分离的来源会合并为 MKV。

直播保存时显示 `LIVE SAVE` 和已保存时长，点击停止后保留录制内容，不必等直播结束。网络中断时播放器会尝试重新连接。如果原地址已过期且无法恢复原画质，请重新打开网页并选择视频。

### 合并/剪切视频

从首页打开「合并/剪切视频」（Merge / Trim），点击「添加文件」或将视频拖入窗口。

**剪切一个视频**时，拖动时间轴两端的手柄，保留起点和终点之间的内容，点击「导出片段」。极简皮肤可用起点和终点两个滑块设置秒数。输出文件保存在录制目录，原视频保留不变。

**合并多个片段**时，按以下步骤操作。

1. 添加多个视频，或在霓虹皮肤中点击「复制片段」，从同一视频中截取多段。
2. 在霓虹皮肤中，拖动片段可调整合并顺序。点击 `×` 删除单个片段，点击「清空」并确认可移除全部片段。
3. 选中片段，拖动时间轴的青色入点和紫色出点，保留两者之间的画面。点击入点或出点时间可检查对应画面。
4. 在「输出设置」中选择保留原分辨率、统一为首段规格或自定义宽高和关键帧间隔。转码时，解码沿用「设置 → 播放 → 硬件解码」，硬件编码可独立开关。小窗口可通过顶部标签切换列表、裁剪和输出设置。
5. 点击「开始合并」。合并队列显示各片段的状态，统一转码时可能有两个片段同时处理。取消合并会保留编辑列表。
6. 输出文件保存在录制目录。兼容的整段视频可直接流拷贝为 `.mkv`，裁剪或转码后生成 `.mp4`。点击「再次合并」可以继续编辑。

> 如果部分片段没有音频，播放器会提示并输出纯视频。需要保留声音时，请在开始前确认每个片段都有音轨。

| 片段排序与截取 | 合并队列与进度 |
| --- | --- |
| [![片段排序与截取](source/UI/skins/cyberpunk-neon/mockup_merge.svg)](source/UI/skins/cyberpunk-neon/mockup_merge.svg) | [![合并队列与进度](source/UI/skins/cyberpunk-neon/mockup_merge_merging.svg)](source/UI/skins/cyberpunk-neon/mockup_merge_merging.svg) |

## 离线视频超分

在首页选择「视频超分辨率」，打开或拖入一个本地视频。拖动时间轴选帧，等待模型生成预览后，左右拖动分隔线比较原片和增强画面。点击时间轴右侧的放大按钮可展开对比。预览只处理选中的一帧，不会写入视频文件。

[![离线超分设置与单帧效果对比](source/UI/skins/cyberpunk-neon/mockup_super_resolution.svg)](source/UI/skins/cyberpunk-neon/mockup_super_resolution.svg)

1. **选择模型与分辨率**：可直接使用内置的 4 倍增强模型，也可选择兼容的外部 ONNX 模型。模型倍率不等于最终文件分辨率，默认输出尺寸与原片一致；需要更大画面时请另选输出分辨率。
2. **选择处理设备和编码方式**。AI 推理可选自动或 CPU。独立的「硬件编码」默认开启，优先用硬件导出 H.264，初始化失败时自动回退到 libx264。关闭后固定使用 libx264（CRF 18）。解码跟随「设置 → 播放 → 硬件解码」。
3. **选择音频处理方式**：默认保留原音轨，也可选择转换为 AAC。输出根据兼容性保存为 MP4 或 MKV。额外音轨、字幕和章节不会随文件导出。
4. **开始超分**。处理页显示当前增强画面、进度、设备和播放器进程的 CPU 与内存占用。CPU 每占满一个逻辑核心计为 100%。取消任务会清理临时文件，原片保持不变。
5. **检查结果**。完成页从保存的成片读取画面，可与原片对比或直接播放。输出位置与录制和合并目录一致，不会覆盖已有文件。若保存失败但保留了完整的 `.part.mp4` 或 `.part.mkv`，可在「查看诊断信息」中复制路径。

| 超分处理进度 | 导出结果与原片对比 |
| --- | --- |
| [![超分处理进度](source/UI/skins/cyberpunk-neon/mockup_super_resolution_processing.svg)](source/UI/skins/cyberpunk-neon/mockup_super_resolution_processing.svg) | [![导出结果与原片对比](source/UI/skins/cyberpunk-neon/mockup_super_resolution_result.svg)](source/UI/skins/cyberpunk-neon/mockup_super_resolution_result.svg) |

支持的 HDR 素材会转换为 SDR，导出文件不保留 HDR。Dolby Vision 暂不支持。Windows x64 用户若无法启动超分，请检查是否已安装 Microsoft Visual C++ v14 x64 Redistributable。

## 支持格式

**文件扩展名和编码不是一回事。** 例如，同为 `.mkv` 的文件可以包含不同的视频、音频和字幕。遇到有画面没声音、字幕不显示或硬件解码未启用时，按 `I` 查看媒体信息，按 `T` 检查可用轨道，按 `S` 查看实际解码方式。

[视频编码](#视频编解码) · [音频编码](#音频编解码) · [纯音频文件](#纯音频文件播放) · [容器](#容器与封装格式) · [网络协议](#网络流协议) · [字幕](#字幕) · [图片](#图片与原始画面)

### 视频编解码

| 视频编码 | 播放支持 | 硬件加速与常见用途 |
| --- | --- | --- |
| H.264 / AVC | 支持 | macOS、Windows 可用硬件解码；常见于 MP4、直播和摄像头录像 |
| H.265 / HEVC | 支持 | macOS、Windows 可用硬件解码；常见于 4K、HDR 视频 |
| VP8 | 支持 | 软件解码，常见于较早的 WebM 视频 |
| VP9 | 支持 | 软件解码，常见于 YouTube 和 WebM |
| AV1 | 视安装版本而定 | 软件解码，常见于新一代网络视频 |
| MPEG-2 | 支持 | 软件解码，常见于 DVD 和电视节目录像 |
| MPEG-4 Part 2 | 支持 | 软件解码，常见于较早的 AVI 文件 |

### 音频编解码

| 音频编码 | 播放支持 | 常见用途 |
| --- | --- | --- |
| AAC | 支持 | MP4、M4A、网络视频 |
| MP3 | 支持 | 音乐、有声书、播客 |
| FLAC | 支持 | 无损音乐 |
| Opus | 支持 | WebM、Ogg、网络语音 |
| Vorbis | 支持 | Ogg、WebM |
| PCM | 支持 | WAV、AIFF 等未压缩音频 |
| AC-3 / E-AC-3 | 视安装版本而定 | 电影、电视节目的多声道音轨 |
| DTS | 部分支持 | 部分影片可改选 AAC 等其他音轨 |
| WMA | 支持 | Windows Media Audio |

### 纯音频文件播放

| 文件格式 | 常见扩展名 | 说明 |
| --- | --- | --- |
| MP3 | `.mp3` | 支持显示内嵌专辑封面 |
| FLAC | `.flac` | 无损音频，支持内嵌封面 |
| WAV | `.wav` | 常见于录音及未压缩音频 |
| AAC / M4A | `.aac`、`.m4a` | M4A 支持内嵌封面 |
| Ogg | `.ogg` | 常见音轨为 Vorbis 或 Opus |
| WMA | `.wma` | Windows Media 音频 |
| AIFF | `.aiff` | 常见于未压缩音频 |
| APE | `.ape` | 部分支持，取决于安装版本 |
| Matroska Audio | `.mka` | 可包含多条音轨 |

### 容器与封装格式

| 格式 | 常见扩展名 | 说明 |
| --- | --- | --- |
| MP4 | `.mp4`、`.m4v` | 通用视频，可包含文字字幕 |
| Matroska | `.mkv`、`.mka` | 常用于多音轨、多字幕影片及音频文件 |
| AVI | `.avi` | 经典 Windows 视频格式 |
| MOV | `.mov` | Apple QuickTime 视频 |
| FLV | `.flv` | 标准 FLV；macOS 另支持部分 H.265 和增强型 FLV 片源 |
| WebM | `.webm` | 常见组合为 VP8、VP9 配合 Opus、Vorbis |
| MPEG-TS | `.ts`、`.mts` | 广播电视、摄像机录像 |
| 3GP | `.3gp` | 早期移动设备视频 |
| Windows Media | `.wmv` | Windows Media 视频 |

### 网络流协议

| 协议或来源 | 支持情况 | 使用说明 |
| --- | --- | --- |
| RTSP | 支持 | 常用于摄像头、监控和实时视频流 |
| RTMP | 支持 | 按直播播放，不支持任意跳转 |
| HTTP / HTTPS | 支持 | 可直接打开媒体链接；跳转和续播取决于服务器及媒体本身 |
| HLS（`.m3u8`） | 支持 | 直播和点播；有多个画质时可选择清晰度 |
| DASH | 支持已识别的音视频分离来源 | 可播放网页中识别的分离音视频；直接打开 `.mpd` 的能力取决于安装版本 |
| RTP | 基础支持 | 部分来源可播放 |
| SRT 传输协议 | 暂不支持 | 与下方的 `.srt` 字幕文件无关 |
| WebRTC | 暂不支持 | 不支持直接打开实时通话流 |

### 字幕

| 字幕格式 | 内嵌字幕 | 外挂文件 | 说明 |
| --- | --- | --- | --- |
| SubRip | 支持 | `.srt` | 常用文字字幕 |
| ASS / SSA | 支持 | `.ass`、`.ssa` | 显示正文和换行，不还原特效与复杂样式 |
| WebVTT | 支持 | `.vtt` | 常见于网页视频 |
| mov_text | 支持 | 不适用 | MP4 内嵌文字字幕 |
| PGS / DVB | 暂不显示 | 不支持 | 图形字幕，请改选文字轨或加载外挂文件 |

多条内嵌文字字幕可按 `T` 选择。外挂文件支持同名匹配、拖入和手动选择，详见[音轨与字幕](#音轨与字幕)。

### 图片与原始画面

| 格式 | 查看 | 截图保存 | 适用场景 |
| --- | --- | --- | --- |
| JPEG / JPG | 支持 | 支持 | 体积较小，方便分享 |
| PNG | 支持 | 支持 | 无损截图，适合文字和画面细节 |
| YUV（I420） | 支持 | 支持 | 原始画面，查看时需要正确的宽高和像素格式 |
| NV12 | 支持 | 支持 | 原始画面，可参考截图旁的同名说明文件 |

## 设置

### 设置菜单

从首页或播放底栏点击齿轮。两套皮肤都可以在播放过程中调整设置。

默认皮肤 Cyberpunk Neon 将设置分成基础、播放、功能和高级四组。小窗口用顶部下拉菜单切换页面。字幕字号和弹幕效果可以直接预览，底栏显示自动保存结果。选择「恢复本页默认值」并确认后，只会重置当前页。

[![外观设置中的界面语言、皮肤与热重载选项](source/UI/skins/cyberpunk-neon/mockup_skin_settings.svg)](source/UI/skins/cyberpunk-neon/mockup_skin_settings.svg)

| 设置页 | 可以调整的内容 |
| --- | --- |
| 常规 | 启动窗口大小、控制栏显示 |
| 播放 | 循环播放、断点续播、音量、默认倍速、慢放插帧、硬件解码 |
| 画面 | 画面比例、缩放、色彩和 HDR 显示 |
| 字幕 | 显示开关、字号和字体 |
| 弹幕 | 显示区域、弹幕密度、不透明度、弹幕字号、弹幕速度 |
| 代理 | 网络代理开关及地址 |
| 录制与截图 | 保存目录、截图格式、提示与闪光效果 |
| 面板 | 媒体信息和播放统计 |
| 日志 | 日志级别和保存位置 |
| 外观 | 界面语言和皮肤 |

## 配置文件

### 配置文件与保存目录

优先通过设置面板修改选项。需要备份设置或查找已保存的文件时，可以打开以下默认目录：

| 平台 | 默认目录 |
| --- | --- |
| macOS | `~/Library/Caches/FluxPlayer/` |
| Windows | `%LOCALAPPDATA%\FluxPlayer\` |
| Linux | `~/.cache/FluxPlayer/`，自定义缓存位置时以系统设置为准 |

`fluxplayer.ini` 保存常用设置，`Screenshot` 存放截图，`Record` 存放录像、录音、合并和超分结果。若已修改保存位置，以「设置 → 录制与截图」为准。重要文件建议另存到个人媒体目录，避免清理系统缓存时误删。

### 配置示例

首次运行后，在上表所列目录中查找 `fluxplayer.ini`。Windows 可在资源管理器地址栏输入 `%LOCALAPPDATA%\FluxPlayer`，macOS 可在访达中按 `⌘ + Shift + G`，输入 `~/Library/Caches/FluxPlayer/`。手动修改前建议退出播放器并备份原文件。

下面列出各配置分组、默认值和常用取值。完整示例见 [fluxplayer.ini.sample](fluxplayer.ini.sample)。已有配置建议只修改需要的项目，不要覆盖自己的保存路径和代理地址。

```ini
[Audio]
# 音量：0.0～1.0
volume=1.0

[Log]
# 日志级别、TCP 端口、文件日志开关及基础路径；路径留空使用默认目录
logLevel=INFO
tcpLogPort=9999
logFileEnabled=false
logFilePath=

[Window]
# 启动时的窗口宽、高（像素）
windowWidth=960
windowHeight=600

[UI]
# 启动时显示控制栏、媒体信息和播放统计
uiVisible=true
showMediaInfo=false
showStats=false
# 内置皮肤：cyberpunk-neon / minimal-lua；语言：en / zh-CN
skinId=cyberpunk-neon
uiLanguage=en
skinHotReload=true

[Playback]
# 循环播放；续播模式：ask 每次询问 / continue 总是继续 / restart 总是从头
loopPlayback=false
resumeMode=ask

[Speed]
# 默认倍速：0.5 / 0.75 / 1.0 / 1.25 / 1.5 / 2.0 / 4.0 / 8.0 / 16.0
# 实际可选档位受设备性能和视频分辨率限制
playbackSpeed=1.0
frameInterpolation=true

[Screenshot]
# 可改成自定义目录；截图格式：png / jpg / yuv / nv12
screenshotDir=Screenshot
screenshotFormat=png
# 截图通知、闪光和提示音
screenshotToast=true
screenshotFlash=true
screenshotSound=true

[Record]
# 录像、录音、合并/剪切视频及离线超分的保存目录
recordDir=Record

[Decoder]
# 硬件解码，对新打开的媒体、新生成的预览和浏览器缩略图、新启动的合并及离线超分任务生效
hwaccel=true

[Subtitle]
# 字幕开关、字号缩放（1.0～2.5）；自定义字体路径留空使用默认字体
subtitleEnabled=true
subtitleFontScale=1.4
subtitleFontPath=

[Proxy]
# 使用本地代理时请核对实际监听地址和端口；不需要代理时可关闭
proxyEnabled=true
httpProxy=http://127.0.0.1:7890
socksProxy=socks5://127.0.0.1:7890

[Picture]
# 画质档位：off / standard / high / custom
picturePreset=standard
# 显示比例：fit 等比适应 / fill 铺满裁切 / stretch 拉伸 / pixel 像素显示
aspectMode=fit
# 缩放滤波：bilinear / bicubic / lanczos3
pictureScaler=lanczos3
lockAspectOnResize=true
# HDR 色调映射及目标峰值亮度（80～400 尼特）
hdrToneMap=true
targetPeakNits=200
# 色温 4000～10000 K；伽马 1.8～2.8；饱和度与去色带强度 0～2
colorTemperature=6500
pictureGamma=2.2
pictureSaturation=1.0
pictureDither=1.0
```

**其他本地数据**：`history.json` 保存观看历史和进度，`tracks/` 保存本地文件的选轨偏好，`shortcut-step.txt` 保存快捷键面板中选择的短跳秒数。只备份 `fluxplayer.ini` 不会包含这些数据。播放历史可能包含完整网络地址，请勿直接公开分享。

## TCP 远程日志

需要在另一台设备查看实时日志时，选择以下一种构建方式启用 TCP 日志。只在可信网络中使用，不要把日志端口暴露到公网。

```sh
# Xmake
xmake f --tcp_log=y && xmake build FluxPlayer

# 或 CMake
cmake -S . -B build/cmake -DENABLE_TCP_LOG=ON
cmake --build build/cmake --target FluxPlayer --parallel
```

启动播放器，在查看日志的设备上用 `nc` 连接播放器所在电脑。例如，播放器 IP 为 `192.168.1.20`，端口使用默认值 `9999`：

```sh
nc 192.168.1.20 9999
```

在「设置 → 日志」修改 TCP 端口后需重启播放器。若连接失败，请检查当前安装版本是否启用了 TCP 日志、两台设备是否互通，以及防火墙是否允许该端口。

## 文件日志

在「设置 → 日志」开启写入文件，或在配置文件的 `[Log]` 分组中设置：

```ini
logFileEnabled=true
```

默认日志文件按本地日期命名，序号从 `0` 开始：

| 平台 | 默认文件路径 |
| --- | --- |
| macOS | `~/Library/Caches/FluxPlayer/fluxplayer-YYYY-MM-DD.0.log` |
| Windows | `%LOCALAPPDATA%\FluxPlayer\fluxplayer-YYYY-MM-DD.0.log` |
| Linux | `~/.cache/FluxPlayer/fluxplayer-YYYY-MM-DD.0.log` |

`logFilePath` 填写基础路径，不需要手动填写日期。例如 `/logs/player.log` 会生成 `/logs/player-YYYY-MM-DD.0.log`。父目录自动创建，请选择有写入权限的位置。日志为纯文本，不包含终端颜色码。

- **按天保存**：跨天后的第一条日志写入新日期文件。
- **按大小分卷**：每个文件上限为 128 MiB，写入后将超出限制时改用 `.1.log`、`.2.log` 等新文件。单条超大日志保持完整，不拆分。
- **重启继续追加**：优先使用当天最新的未满文件，不覆盖已有内容。
- **自动清理**：启用文件日志及轮转时，保留今天及前 29 天的日志，同时最多保留 30 个分卷。超过限制后先删除最旧文件。
- **清理范围**：只清理同目录、同基础文件名及扩展名、日期和序号有效的分卷。无关文件、目录、符号链接和旧版 `fluxplayer.log` 不会自动删除。

提交问题时，请附上操作步骤、发生时间和相应时段的日志，并先遮盖账号、私人路径、链接中的凭据等敏感信息。

### Windows 控制台日志

- 从 PowerShell、cmd 或 Windows Terminal 启动时，日志显示在启动终端中。
- 从资源管理器双击启动时，不会额外弹出控制台窗口。
- 文件日志不依赖控制台；双击启动也可通过 `logFileEnabled=true` 记录日志。

## 测试流地址

将下列地址粘贴到首页的网络地址栏。公开测试流可能因网络、地区或服务变更而失效，建议先用本地文件和本地推流排除网络因素。

### HTTP 点播

在只包含测试素材的目录中放置 `test.mp4`，运行以下命令，在同一台电脑上打开 `http://127.0.0.1:8000/test.mp4`。这个例子用于验证 HTTP 打开和播放，任意跳转还取决于服务器是否支持分段读取。

```sh
python3 -m http.server 8000 --bind 127.0.0.1
```

### RTMP

| 说明 | 地址 |
| --- | --- |
| Al Sharqiya 电视台（原公开测试地址，可用性未验证） | `rtmp://ns8.indexforce.com/home/mystream` |

### HLS 直播与点播

| 说明 | 地址 |
| --- | --- |
| Apple HLS 测试流（HEVC） | `https://devstreaming-cdn.apple.com/videos/streaming/examples/bipbop_adv_example_hevc/master.m3u8` |
| Apple HLS 测试流（H.264） | `https://devstreaming-cdn.apple.com/videos/streaming/examples/bipbop_4x3/bipbop_4x3_variant.m3u8` |

### 本地推流测试

准备 [MediaMTX](https://github.com/bluenviron/mediamtx)、可从终端调用的 FFmpeg 和有权使用的本地测试文件。播放器内置的解码库不等于 `ffmpeg` 命令行工具。

1. 在第一个终端启动 MediaMTX：

   ```sh
   ./mediamtx
   ```

2. 在第二个终端选择一种协议，循环推送本地视频：

   ```sh
   # RTSP
   ffmpeg -re -stream_loop -1 -i test.mp4 -c copy -f rtsp rtsp://localhost:8554/stream

   # 或 RTMP，建议使用 H.264 + AAC 素材
   ffmpeg -re -stream_loop -1 -i test.mp4 -c copy -f flv rtmp://localhost:1935/stream
   ```

3. 在播放器中打开对应的 `rtsp://localhost:8554/stream` 或 `rtmp://localhost:1935/stream`。测试结束后，在两个终端分别按 `Ctrl+C` 停止推流和服务。

## 框架概览

FluxPlayer 使用 FFmpeg 播放本地和网络媒体，使用 OpenGL 显示画面。两套内置皮肤共享播放、录制、下载与导出功能。只想编译运行的读者请直接看[构建与运行](#构建与运行)；需要了解播放器内部如何工作，请看[架构分析](docs/ANALYSIS.md)。

## 技术栈

| 组件 | 技术 |
| --- | --- |
| 语言 | C++17、Lua 5.4.8 |
| 音视频 | FFmpeg，macOS 和 Windows 使用各自平台的预编译库 |
| 硬件解码 | macOS VideoToolbox、Windows D3D11VA |
| 图形与窗口 | OpenGL 3.3+、GLFW、GLAD、GLM |
| 界面与皮肤 | Lua、FluxUI、Dear ImGui |
| 音频输出 | macOS AudioToolbox、Windows WinMM、Linux ALSA |
| 网页视频 | 内置浏览器、yt-dlp、libcurl |
| 离线超分 | ONNX Runtime、Real-ESRGAN |
| 构建与分发 | Xmake、CMake、macOS DMG、Windows Inno Setup |

## 总体架构图

```mermaid
flowchart LR
    Files[本地视频与音乐] --> Player[播放与定位]
    Web[网页视频] --> Select[预览与选择画质]
    Select --> Player
    Stream[网络点播与直播] --> Player
    Player --> Picture[画面与字幕]
    Player --> Sound[音频输出]
    Player --> Capture[截图、录像与录音]
    Player <--> History[观看历史与续播]
    Select --> Save[网络媒体保存]
    Stream --> Save
    Files --> Tools[片段合并与离线超分]
    Tools --> Export[导出新文件]
```

## 技术要点

| 场景 | 播放器的处理方式 | 如何查看或调整 |
| --- | --- | --- |
| 硬件加速 | 优先使用可用的硬件解码，兼容设备可减少画面在显存和内存之间的复制 | 按 `S` 核对实际解码方式和零拷贝状态，不能只看设置开关 |
| 画面显示 | 保持画面比例，按片源处理色彩和 HDR 高光；缩放时可在清晰度和性能之间取舍 | 设置 → 画面；想看完整画面选「适应」，不介意裁边可选「铺满」 |
| 音画同步 | 有可用音频时以声音进度为准；无音频的视频仍可独立播放 | 按 `I` 检查音频信息，按 `T` 更换音轨 |
| 暂停与定位 | 暂停时也可拖动进度条查看目标画面，无需先恢复播放 | 短距离回听用方向键，长距离定位用进度条 |
| 高倍速播放 | 根据设备和片源分辨率提供可用档位，必要时减少显示帧数以跟上进度 | 若画面不够连贯，降低倍速并按 `S` 查看帧率和丢帧 |
| 网络流 | 点播可利用已有缓存加快跳转，直播遇到暂时断流会尝试重连 | 长时间缓冲时可切换低码率来源，并检查网络与代理设置 |

播放控制、解码线程、音画同步和定位流程的详细架构图见 [docs/ANALYSIS.md](docs/ANALYSIS.md)。

## 项目结构

```text
FluxPlayer/
├── src/                        # 播放器源代码
│   ├── main.cpp                # 程序入口
│   ├── audio/                  # 音频输出与变速
│   ├── core/                   # 播放控制、定位、音画同步与录制管理
│   ├── decoder/                # 媒体读取、音视频解码和选轨
│   ├── recorder/               # 录像、录音与文件保存
│   ├── renderer/               # 画面渲染、硬件加速与画质处理
│   ├── subtitle/               # 内嵌字幕与外挂字幕
│   ├── video/                  # 视频后处理
│   ├── ui/                     # 窗口、首页、播放界面、快捷键、皮肤与设置
│   │   └── FluxUI/             # 界面控件和绘制工具
│   └── utils/                  # 网页捕获、下载、合并、超分、配置与日志
├── include/FluxPlayer/         # 各模块头文件
├── assets/shaders/             # 画面渲染资源
├── source/                     # 随播放器发布的资源
│   ├── UI/skins/               # 内置皮肤、图标与 SVG 视觉稿
│   ├── models/                 # 离线超分模型
│   └── onnxruntime/            # 超分运行库与许可说明
├── docs/                       # 架构分析与各功能专题文档
├── tests/
│   ├── core/                   # 核心测试
│   ├── integration/            # 播放、定位和录制回归测试
│   └── media/                  # 测试素材生成脚本与说明
├── third_party/                # FFmpeg、GLFW、ImGui、Lua、yt-dlp 等依赖
├── scripts/
│   ├── ffmpeg/                 # FFmpeg 构建、打包与验证工具
│   ├── package_macos.sh        # macOS 安装包脚本
│   ├── package_windows.ps1     # Windows 安装包脚本
│   └── package_windows.iss     # Inno Setup 安装配置
├── build/bin/                  # 编译后生成的播放器及运行资源
├── dist/                       # 打包后生成的安装文件
├── fluxplayer.ini.sample       # 完整配置示例
├── setup_env.ps1               # Windows MinGW + Xmake 初始化
├── CMakeLists.txt              # CMake 构建入口
└── xmake.lua                   # Xmake 构建入口
```

## Lua 皮肤系统

在「设置 → 外观」中选择 [Cyberpunk Neon](source/UI/skins/cyberpunk-neon/) 或 [Minimal](source/UI/skins/minimal-lua/)。切换时不必重新打开当前媒体。

### 皮肤入口与资源

每套皮肤有独立目录，入口文件与目录同名。SVG 是视觉参考图，直接修改 SVG 不会改变运行中的界面。

```text
source/UI/skins/
├── cyberpunk-neon/
│   ├── cyberpunk-neon.lua
│   ├── logo.png
│   └── mockup_*.svg
└── minimal-lua/
    └── minimal-lua.lua
```

安装自定义皮肤时，将整个皮肤文件夹放入[配置目录](#配置文件)下的 `skins/`，例如 `skins/my-theme/my-theme.lua`。目录名、入口文件名和皮肤 ID 需一致。出现同名皮肤时，优先使用用户目录，其次是当前工作目录的 `source/UI/skins/`，最后是随程序发布的内置皮肤。

### 安全与热重载

只安装可信来源的皮肤。开启「设置 → 外观 → 热重载」后，保存当前皮肤的修改即可预览，不会重置播放进度。若加载失败，播放器会保留上一份有效界面，可查看外观页状态栏中的错误，修正后点击 `RELOAD NOW`。详细目录规范见 [皮肤使用说明](source/UI/README.md)。

## 环境依赖

下列依赖用于**从源码构建**。使用已打包的播放器不需要安装编译器、CMake、Xmake 或 Lua。

- 支持 C++17 的编译器，建议 GCC 8+ 或 Clang 10+，以及支持 OpenGL 3.3 或更高版本的显卡和驱动。
- [CMake 3.16+](https://cmake.org/download/) 或 [Xmake 2.9.x](https://xmake.io/)，日常编译任选一种。制作安装包使用 CMake。
- 仓库已内置 Lua 5.4.8、GLFW、GLAD、Dear ImGui 等依赖，无需单独安装 Lua。
- macOS 和 Windows 各自提供 FFmpeg 预编译库，不要在平台之间混用头文件、导入库或动态库。需要自行构建时参考 [FFmpeg 构建与维护](scripts/ffmpeg/README.md)。

### macOS 依赖

仓库提供 Apple Silicon 版本的 FFmpeg，位于 `third_party/ffmpeg/macos-arm64/`。网络功能使用系统 libcurl。安装 Xcode Command Line Tools 后，另行安装 CMake 或 Xmake。

```sh
xcode-select --install
# 已安装命令行工具时，检查本机工具版本
clang++ --version
cmake --version
```

如果使用 Homebrew，可按需选择 `brew install cmake` 或 `brew install xmake`。Intel Mac 不能直接使用仓库中的 ARM64 动态库。下一步：[macOS 快速启动](#macos-快速启动)。

### Windows 依赖

Windows x64 的 FFmpeg 位于 `third_party/ffmpeg/windows-x64/`，无需额外安装。推荐使用 [MSYS2](https://www.msys2.org/) 的 **MINGW64** 工具链，避免混用 MSYS、UCRT64 和 MinGW64 的库。

1. 安装 MSYS2，默认路径为 `C:\msys64`。打开 **MSYS2 MINGW64** 终端，执行以下命令。若更新提示关闭终端，重新打开后再执行安装命令。

   ```sh
   pacman -Syu
   pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-curl
   ```

2. 在 PowerShell 中将 `C:\msys64\mingw64\bin` 加入当前会话的 `PATH`，确认 `gcc`、`g++`、`cmake` 和 `ninja` 均能找到。

   ```powershell
   $env:Path = "C:\msys64\mingw64\bin;$env:Path"
   Get-Command gcc, g++, cmake, ninja
   ```

3. CMake 需要与工具链匹配、启用 TLS 的 libcurl 7.61+，推荐静态 Schannel 版本。若使用动态库，分发时需同时提供对应 DLL 及依赖。按 [Windows 快速启动](#windows-快速启动) 配置、编译并运行。

**使用 Xmake 时**，安装 Xmake 2.9.x，并确认 `xmake.exe` 位于 `C:\Xmake\` 或可从 `PATH` 找到。仓库的 [setup_env.ps1](setup_env.ps1) 用于配置已有工具链，不是编译器安装程序。脚本默认使用 `C:\msys64\mingw64`，构建中间目录为 `build/windows`。启动步骤见 [Xmake 构建](#方式二xmake)。

如果出现 `not found main script: .../.xmake0/.../core/_xmake_main.lua`，说明已找到 `xmake.exe`，但单文件版的临时脚本缓存不完整。先关闭其他 Xmake 进程，再按报错中的实际版本号重命名对应缓存目录，最后重新运行初始化脚本。例如：

```powershell
Rename-Item -LiteralPath "$env:TEMP\.xmake0\2.9.9+dev.a6af349ad" -NewName "2.9.9+dev.a6af349ad.backup-$(Get-Date -Format yyyyMMddHHmmss)"
.\setup_env.ps1
```

如果问题反复出现，请检查临时目录清理和安全软件记录，或改用完整安装版 Xmake。

### Linux 依赖

Linux 使用系统提供的 FFmpeg、ALSA、OpenGL 和 X11 开发包。以下为常见发行版的安装示例，具体包名及 FFmpeg 可用性取决于发行版和软件源。

```sh
# Ubuntu / Debian
sudo apt update
sudo apt install build-essential cmake pkg-config libgl1-mesa-dev xorg-dev \
  libavformat-dev libavcodec-dev libavfilter-dev libavutil-dev \
  libswscale-dev libswresample-dev libasound2-dev libcurl4-openssl-dev

# Fedora
sudo dnf install gcc-c++ cmake make pkgconf-pkg-config mesa-libGL-devel \
  libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
  ffmpeg-devel alsa-lib-devel libcurl-devel
```

下一步：[Linux 快速启动](#linux-快速启动)。

## 打包环境搭建

只想在本机播放视频，可跳过本节。准备发布安装包时，请先确认普通的 Release 构建可以启动，并保留仓库里的资源和第三方运行库。

### macOS

| 工具 | 用途 | 获取方式 |
| --- | --- | --- |
| Xcode Command Line Tools | 编译器与系统 SDK | `xcode-select --install` |
| CMake 3.16+ | 配置和构建 Release 版本 | [官网下载](https://cmake.org/download/) 或 `brew install cmake` |
| `sips` | 缩放 PNG 图标 | 系统自带 |
| `iconutil` | 将 `.iconset` 转为 `.icns` | 系统自带 |
| `hdiutil` | 创建 `.dmg` 磁盘镜像 | 系统自带 |
| `otool`、`lipo`、`codesign` | 核对依赖、提取 arm64 架构、签名与校验 | macOS 和 Xcode Command Line Tools |

检查工具是否可用：

```sh
command -v cmake sips iconutil hdiutil otool lipo codesign
```

### Windows

| 工具 | 下载地址 | 说明 |
| --- | --- | --- |
| CMake 3.16+ | [CMake](https://cmake.org/download/) | Release 构建 |
| MSYS2 MinGW-w64、Ninja、libcurl | [MSYS2](https://www.msys2.org/) | 使用上面的 [Windows 依赖](#windows-依赖) 安装步骤 |
| Inno Setup 6 | [Inno Setup](https://jrsoftware.org/isdl.php) | 生成安装程序，必须安装 |
| ImageMagick | [Windows 下载](https://imagemagick.org/script/download.php#windows) | 从 PNG 生成 ICO，已有 ICO 时可跳过 |

安装 ImageMagick 时勾选 **Add application directory to your system path**，重开终端后用 `magick -version` 检查。也可直接提供 `source\pic.ico`，省去转换步骤。

若 PowerShell 提示禁止运行脚本，先确认脚本来源并检查组织的执行策略。允许调整时，可仅为当前 PowerShell 窗口设置：

```powershell
Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope Process
```

### 图标制作

打包脚本优先使用 `source/pic.icns`（macOS）或 `source/pic.ico`（Windows），不存在时尝试由 `source/pic.png` 转换。源图建议使用 512×512 或 1024×1024 的正方形 PNG。

手动制作 macOS 图标：

```sh
# 如果只有 ICO，可先转成 PNG；已有 PNG 时跳过这一步
sips -s format png source/pic.ico --out source/pic.png

# 生成各尺寸图标并合成 ICNS
mkdir -p build/AppIcon.iconset
for size in 16 32 64 128 256 512; do
    sips -z "$size" "$size" source/pic.png --out "build/AppIcon.iconset/icon_${size}x${size}.png"
    sips -z "$((size*2))" "$((size*2))" source/pic.png --out "build/AppIcon.iconset/icon_${size}x${size}@2x.png"
done
iconutil -c icns build/AppIcon.iconset -o source/pic.icns
```

手动制作 Windows 图标：

```powershell
magick source/pic.png -define icon:auto-resize="256,128,64,48,32,16" source/pic.ico
```

## 打包安装包

在仓库根目录执行对应平台的脚本。打包脚本使用 `build/cmake` 和 `build/bin`，打包期间不要同时运行其他构建任务。

两个平台共用 CMake 的 `PlayerResources` 发布清单。字体和着色器直接取自 `assets/`，ONNX Runtime 只安装目标平台的库及许可。内置皮肤只分发 Lua 入口、首页 Logo 和已声明的预览图。新增皮肤运行时文件时，请同步更新 `CMakeLists.txt` 的清单。

### macOS（生成 .dmg）

```sh
./scripts/package_macos.sh
# v1.0.0 输出示例  dist/FluxPlayer-1.0.0.dmg
```

脚本构建 Apple Silicon 版应用，在临时目录中将 yt-dlp 及其依赖裁剪为 arm64，校验重复文件后恢复 Python.framework 的相对链接。字体、着色器和 yt-dlp 放在 `Contents/Resources/` 下，通过相对链接保留原有访问路径。复制应用时请保留符号链接。

脚本检查动态库依赖、yt-dlp 提取器加载和本地临时签名，生成 ULMO 压缩的 DMG，校验镜像通过后更新产物。公开分发前仍需 Developer ID 签名和 Apple 公证。安装时打开磁盘镜像，将 FluxPlayer 拖入「应用程序」。

### Windows（生成安装程序 .exe）

```powershell
.\scripts\package_windows.ps1
# v1.0.0 输出示例  dist\FluxPlayer-1.0.0-Setup.exe
```

脚本准备图标、执行 CMake Release 构建并调用 Inno Setup 生成安装程序。安装时可选择创建桌面快捷方式。如果工具不在默认目录，可显式指定路径：

```powershell
.\scripts\package_windows.ps1 -InnoSetup "D:\InnoSetup6\ISCC.exe" -CMake "C:\msys64\mingw64\bin\cmake.exe"
```

每次打包都会重建 `dist\staging\yt-dlp-runtime`，避免旧版 Python 依赖混入安装包。脚本使用 MinGW 的 `strip.exe` 和 `objdump.exe` 精简 `avformat-61.dll`，核对导入表、导出表并运行 DLL 加载测试。仅替换暂存目录中的副本，保留仓库原件和开发构建。安装程序使用 `lzma2/ultra64` 固实压缩，打包时需要更多内存。

卸载时会关闭播放器及其子进程，并删除安装目录中生成的 `imgui.ini` 和 `FluxPlayer.exe.WebView2` 网页登录数据目录。配置、日志和录制文件是否删除由卸载提示决定。请先备份要保留的媒体文件。

## 常见问题

**为什么看不到历史进度条？** 只有符合续播条件的记录才显示已看时间和进度条。直播、刚打开就退出的文件以及已看完的内容仍可出现在历史列表中。

**网页打开了，却没有视频可选？** 先在网页里实际播放正片，必要时完成登录。仍然没有结果时，可尝试自动查找方式。某些网站只允许在原网页中播放。

**画面卡顿或没有声音怎么办？** 按 `S` 查看播放状态，按 `T` 检查音轨，并确认没有静音。可以降低网络视频画质，或在「设置 → 播放」切换硬件解码后重新打开文件。

---

## 开发文档

- **播放核心**：[架构分析](docs/ANALYSIS.md) · [硬件加速解码](docs/硬件加速解码技术文档.md) · [播放速度](docs/播放速度技术方案.md)
- **界面与交互**：[Lua 皮肤系统](docs/v0.8.5%20Lua皮肤系统技术方案.md) · [字幕](docs/字幕功能技术方案.md) · [观看历史](docs/v0.7.0观看历史技术方案.md)
- **媒体功能**：[网页视频播放](docs/网页视频播放技术方案.md) · [纯音频播放](docs/纯音频播放技术方案.md) · [合并/剪切视频](docs/视频合并技术方案.md) · [截图](docs/截图技术方案.md) · [离线超分](docs/v0.9.2超分技术方案.md)
- **构建与验证**：[FFmpeg 构建与维护](scripts/ffmpeg/README.md) · [集成测试](tests/integration/README.md) · [录制测试](tests/integration/RecordProbe.md) · [测试素材](tests/media/README.md)
