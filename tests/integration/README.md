# 播放回归探针

macOS 和 Windows 首次启动：连续运行两次 `build/bin/FluxPlayerProbe --yt-dlp-warmup`（Windows 使用 `.exe`）。
第一次仅调用随包目录版的离线 `--version`，第二次应命中同一部署的标记。随后使用相同用户缓存目录
打开网页，对比 `StreamExtractor: yt-dlp elapsedMs`、`PROBE opened` 及首帧日志。分别记录未预热、
预热后和新进程的结果；不要把预热时间计作已消除的开销。

先按 [媒体样本说明](../media/README.md) 生成 `/tmp/fp-p0-media`。需要图形会话与真实音频设备。
`FLUX_SEEK_PROBE` 只由 `FluxPlayerProbe` 定义，不会给正式播放器增加事件记录或故障开关。

## 单片段剪切导出

在临时目录中生成一段 24 fps 的视频。以下命令在仓库根目录运行，输入和输出请使用尚不存在的文件名。

```sh
ffmpeg -f lavfi -i testsrc2=s=320x180:r=24 -t 3 -c:v libx264 -g 72 -sc_threshold 0 trim-source.mp4
build/bin/FluxPlayerProbe trim-source.mp4 --trim-test trim-result.mp4
```

探针检查空列表被拒绝，再导出 1.125 至 1.875 秒的单个片段。预期输出为 `PROBE trim frames=18 seconds=0.750`。验证后可删除两个测试文件。

## Windows / macOS 网络 Seek 回归

使用媒体样本生成器中的 hls/index.m3u8、video.mp4 和 audio.m4a，通过支持 HTTP Range 的测试服务器提供文件。两端执行相同的探针命令（Windows 使用 FluxPlayerProbe.exe）：

```sh
build/bin/FluxPlayerProbe http://127.0.0.1:8000/hls/index.m3u8 --web-hls --paused 7.8 3
build/bin/FluxPlayerProbe http://127.0.0.1:8000/video.mp4 --dash-audio=http://127.0.0.1:8000/audio.m4a --source-duration=12 --paused 7.8 3
build/bin/FluxPlayerProbe http://127.0.0.1:8000/video.mp4 --dash-audio=http://127.0.0.1:8000/audio.m4a --source-duration=12 --muted --loop
```

网页 HLS 模式注入浏览器来源的媒体地址，DASH 模式注入已解析的独立音视频地址。两种模式均进入正式播放器的打开与定位流程。循环测试应输出 `PROBE loop ends=2 first_frames=2`，确认两轮都解出了视频首帧并自然结束。定位测试验收时确认每次 TRACE 的 target/queued/presented 一致，最终 PROBE result=ok，并记录 t4-t0、HLS reopen 和 DASH 首包 耗时。两端均需在各自原生图形/音频环境运行。

## Seek 呈现与声音恢复

`--sync --seek-pixels` 对照测试：每个版本单独保存日志，同一组使用相同素材、后端和目标序列。
`SEEK_PROFILE` 按视频包 serial 关联 `TRACE`；`packetWaitMs` 从首包之后累计，`hardwareMs` 是
`HardwarePreroll::process` 的墙钟时间，不包含普通 FFmpeg 路径的 `sendMs`/`receiveMs`。
这些指标与 `decodeAlignMs` 有重叠，不能相加。统计脚本输出均值、P50、P95 和目标帧哈希；
`INCONSISTENT` 表示同一目标的呈现时间或像素不一致，需要复查。

```sh
build/bin/FluxPlayerProbe https://www.bilibili.com/video/BV1114y1k7MC --muted --app-config --sync --seek-pixels 165 15 115 45 190 5 165 15 115 45 190 5 > build/bili.log 2>&1
build/bin/FluxPlayerProbe https://v.geilicdn.com/video/live-00b7000001933d2768ce0a2315ef_1920_1080.mp4 --muted --app-config --sync --seek-pixels 32 5 23 9 36 2 32 5 23 9 36 2 > build/mp4.log 2>&1
python3 tests/integration/seek_profile.py build/bili.log
python3 tests/integration/seek_profile.py build/mp4.log
```

**DASH 直送对照**：macOS、Windows 均使用原始 yt-dlp 网页 URL，不要用 `--dash-audio` 替代。
用相同解码设置运行 `FluxPlayerProbe <网页URL> --muted --app-config --sync 165 15 115 45 190 5`，记录 `Seek timing` 的 `path`，比较 `totalMs`、
`demuxMs`、`firstPacketMs` 和 `decodeAlignMs`。另加 `--seek-pixels` 对照目标帧哈希；用 `0` 验证零秒定位仍直送，
用 `--burst`、`--paused`、靠近片尾的 `--eof` 分别检查抢占、暂停和正常排空。

**DASH 冷定位**：每轮重启探针，不重复目标。使用 `--muted --app-config --sync --seek-pixels`
和 `165 15 115 45 190 5 135 75 180 30 95 55` 测试分片边界；另用 `162.6 11.4 117.2 43.6 193.2 7.5`
检查片内定位。只统计 `path=dash-direct` 的请求，不能把 `dash-history` 或前跳命中混入冷定位。
`DASH_INDEX matched=1` 表示候选首包通过 AVC/HEVC IDR 或 AV1 显示关键帧与 PTS 校验，未匹配时按原目标定位。
支持平坦的 v0/v1 sidx。`DASH_TRACK` 分轨统计定位到首包耗时；`DASH_AHEAD` 是等待音频时沿当前连接
补入目标分片的 32 KiB 压缩块数（最多 16 块）。每轨共用原有 32 MiB 缓存，优先保留最近四个定位区间，
每个至多 4 MiB，未驻留部分仍按需读取。用 `165 15 115 45 162.6 11.4 117.2 43.6 162.6 11.4 117.2 43.6`
区分边界、片内与跨区回跳，勿把整组平均值当作冷定位耗时。
`DASH_PREROLL submitted` 是音频定位期间提前送交原视频解码器的连续包数；`DASH_FRAME holdMs`
表示目标帧已经解码完成、在等待双轨提交的时间，并非端到端节省量。音频先到或无法验证独立
访问点时走普通交织路径。对比时同时检查 `PIXELS`、`--sync`、连续抢占和失败后的旧代次隔离。
`DASH_RANGE` 只记录新连接、重定位和慢块，不是累计下载字节数。对照 `keyPTS`、`packetWaitMs`、
`demuxMs` 和 `totalMs`，并逐项比对 `PIXELS`。此优化不改变音轨定位时间。

**跨区间回跳**：使用上述 12 项混合序列，最后四项可再重复若干轮。每轮重启探针；
`python3 tests/integration/seek_profile.py --gop --warmup 8 run1.log run2.log` 只汇总回跳。
`DASH_GOP` 以首个关键包（音频为首包）所在块到首次 DTS 覆盖目标的包末尾为范围，`cached/blocks`
按候选打开时的 32 KiB 块快照统计，`full=1` 表示全覆盖。`revisit` 仅指关键包位置仍在四个保护窗口内，
`windowEvicted` 表示置换窗口元数据而非实际删除块。`evictions` 是同期该轨共享缓存的块淘汰数。
`duplicateBytes` 为重复提交已驻留块的字节，`reloadBytes` 为重新下载最近 4096 次淘汰中出现过的块，
两者仅计完整提交块，不含取消的残片；`fetched` 包含已交付的预读。`DASH_CACHE` 是整条会话的累计值，
包括后台续读，不受 `--warmup` 影响。不要把整条会话的流量或 `readIoMs` 当作解码线程等待时间。
检查 `packetWaitMs` 与 `hardwareMs`，区分压缩包等待及硬件预滚；`hotGopHits` 是另一层解码帧缓存。

**DASH HTTP 分阶段计时**：用 `python3 tests/integration/seek_profile.py --http run1.log run2.log` 汇总。
macOS/Windows 的网页捕获和 yt-dlp 直连 HTTPS DASH 点播（`.mp4`/`.m4s`）从首次打开起共用会话内的音视频独立连接池。
两轨并行请求文件头，首个 128 KiB Range 同时探测总长、填充压缩缓存和预热连接，不另发 HEAD。
首次探测须完整接收 206；其后先验证 206 和 Content-Range 的偏移、长度及文件总长，再按 32 KiB
完整块发布，末块（含 EOF 短块）等待传输成功。中断不会发布半块，已完成的前缀仍可复用。
代理、未支持的请求头及失败回退仍走 FFmpeg。`DASH_STREAM window` 为请求字节数，`delivered` 为首次
读取返回的可用前缀，`early=1` 表示首次返回不足整窗。缓存命中不单独产生交付日志。
同会话 Seek 准备期间，旧播放暂缓发起新的池化请求，并在接收回调让路（`yielded=1`），不阻塞新候选。
旧流取消或 Seek 失败后退出等待。让路时间计入旧请求的下载耗时，不代表网络吞吐变化。
`phase=open` 是首次探测，`prepare` 是提交前读取，`play` 是提交后的连续播放。文件头及 Seek 优先使用槽 0，
视频续读优先使用槽 1，槽忙时尝试另一槽。检查首跳时应从首次 `restartDashMerger: seekTime=` 开始统计，
排除仍在执行的 `phase=play` 续读；按轨核对首个 `phase=prepare` 的 `connects`、`tcpMs` 和 `tlsMs`。
`DASH_HTTP` 按实际请求记录，不含纯缓存命中，包含播放续读；`valid=1 connects=0` 表示此请求没有
新建连接，`endpointHit` 只代表复用已验证的 CDN 地址。`rc=42` 为中断（包括超时或新 Seek 抢占）。
`dnsMs/tcpMs/tlsMs` 是 libcurl 的解析、连接、握手阶段差值，`ttfbMs` 是发起到首字节的累计时间，
`waitMs` 为预传输完成到首字节，`downloadMs` 为首字节到传输结束。重定向时 libcurl 累计各次传输的
计时，`redirectMs` 是其中重定向用时；不要将上述所有字段直接求和。HTTP 汇总不受 `--warmup` 影响。

**H.264 / B 帧与 DASH 会话回放**：使用上面的 B 站 URL 和 `--muted --app-config --sync --settle --seek-pixels`。
长跳序列用 `165 15 115 45 190 5 165 15 115 45 190 5 6.8 8.6 10.4`，局部往返用
`100 101.8 103.6 105.4 107.2 109 106 107.8 109.6 106 107.8 109.6`。分别记录硬解、
显式 `--software-video` 参考运行的 `PIXELS`、`TRACE`，并核对各自的 `PROBE hardware`。
`DECODE skipped-gop=1` 表示已验证整段早于目标且下一个 IDR 可独立解码；用 `--fail-native-seek 6.8`
检查失败重放。`packet-cache` 保留解码器和 serial，`dash-history` 从当前会话的已读包恢复，
`dash-direct` 创建独立候选。命中取决于当时两轨的实际覆盖，不应仅凭 URL 或请求距离推断。

`--muted` 隐藏测试窗口并静音，但仍使用实际图形上下文和音频设备。`--sync` 用于目标位置仍有双轨的素材，等待每次画面交换及实际 PCM 提交后再跳转。`--paused` 和 `--burst` 仅要求最后的有效请求恢复出声。

**前向队列复用**：用至少 10 秒、PTS 与 DTS 相同的双轨长 GOP MP4 测试：

```sh
build/bin/FluxPlayerProbe sample.mp4 --muted --sync 6.1 7.5 8.6 9.9 6.1 6.2
```

对照 `TRACE` 的 `serial`、`epoch`、`presented` 和 `audio`。命中 `seek reused packet queues` 时包序号不变，解码输出代际推进；命中 `seek reused decoded frames` 时两者均不变。向后跳转和任一轨覆盖不足时应回到普通 Seek。`--seek-pixels` 需读取解码输出，因此不选已解码帧复用路径。比较时使用相同的解码后端。

**网络缓存**：将文件换成可 Range 定位的 HTTP(S) MP4，用同一进程重复一组跳转。对照 `MP4 beforeSeek` 的累计 `fetchedBytes` 和 `DECODE` 的 `wait`；耗时用 `TRACE` 的 `t4 - t0`。短片（不超过 120 秒、32 MiB）可跳到中后段并用 `--hold=16` 留出空闲补齐时间，再核对退出时的 `MP4 cache` 读入量与文件长度。`fetchedBytes` 只统计提交到缓存的字节，不是网卡流量。

`build/bin/FluxPlayerProbe <视频> --muted --expect-decode=hardware` 检查首帧前状态、硬解及零拷贝。改为 `software` 关闭硬解，要求无警告。对 FFV1 或本机不支持零拷贝显示的 4:4:4 片源使用 `fallback`，要求软解、CPU、禁用零拷贝并显示警告。测试会在打开视频后反转内存中的开关，验证当前会话不会误读下一次播放的设置。

`build/bin/FluxPlayerProbe <本地视频> --preview-switch` 在同一预览器中切换硬解开关，成对请求相同时间点，验证预览缓存和解码器复用不会串用模式。在能硬解的片源上，20 次请求应有 10 次硬解。

`build/bin/FluxPlayerProbe --seek-input` 用 ImGui 无窗口模拟悬停、拖动、释放、移出及面板禁用输入，验证仅释放时提交跳转。

`python3 tests/integration/web_preview.py build/bin/FluxPlayerProbe` 验证网页点播进度条。需要图形会话和带 libx264、libvpx-vp9 的 ffmpeg 命令。脚本生成三段纯色视频，通过本机 HTTP 服务校验 Referer、Cookie 和 Range 读取。探针注入网页解析结果，等主画面显示后，从控制器上传的 OpenGL 纹理读回像素，检查跨段往返时的颜色、软解回退提示和主播放跳转次数。覆盖 MP4、带查询参数的无扩展名地址、WebM、DASH 分轨和 MPD、HLS 主清单和 TS/fMP4 分段。慢请求场景还要求新目标在旧请求返回前出图。可在命令尾部添加 `master.m3u8` 或 `stream?delay` 等用例名来单独执行。此测试不访问外部站点，也不运行浏览器提取流程。

`build/bin/FluxPlayerProbe <本地视频> --preview-local` 交错取 20 张关键帧预览，包含回到零秒。对比同一片源的逐张 RGBA 哈希、实际硬解帧数和总耗时（含轮询、校验，不含 UI 节流）。主播放与进度条预览均遵循硬解总开关。缩略图以每次请求时的设置为准，回退独立提示。

`build/bin/FluxPlayerProbe <本地MP4> --preview-cache`：使用不超过 32 MiB 的视频，在关闭原输入后通过独立内存游标解码缩略图。按 100 个等距时间点统计预览请求数，预览路径使用不可打开的 `memory-only:` 协议，防止误回源。该模式不测正式 Seek 延迟。

`--preview-fill`：以同一个多 GOP 样本只预读首块，保留共享 I/O 线程。预览仍使用 `memory-only:` 路径；探针要求预览期间实际补入缺块，且主输入游标保持不变。

**热点与像素回归**：`--settle` 在两次请求之间留出 400 ms 播放时间，便于完整解码到下一关键帧。以 30 fps、每 250 帧一个关键帧的无重排 HEVC 样本为例：

```sh
build/bin/FluxPlayerProbe sample.mp4 --muted --sync --settle 8.1 24.8 8.1 24.8 8.1 24.8
build/bin/FluxPlayerProbe sample.mp4 --muted --sync --settle --seek-pixels 8.5 9.9 8.1 24.8 8.1 24.8 33.1
```

`hot-gop=1` 表示逐包比对通过，复用目标到下一关键帧前的完整解码结果。仅保留最近两段，每段最多 8 帧，未及时凑齐下一关键帧时走正常解码。用第二条命令分别追加 `--software-video`、`--fail-native-seek`、`--software-video --packet-pipeline`，按顺序比较 `PIXELS` 行。强制流水使用软解时只能验证流水控制，不能代替 Windows D3D11VA 真机测试。

Windows/macOS 使用相同目标：CMake 开启 `BUILD_TESTING=ON` 后执行 `cmake --build build --target FluxPlayerCoreTests FluxPlayerProbe FluxPlayerRecordProbe`，或逐个执行 `xmake build <目标>`。默认输出在 `build/bin`，两种构建依次执行，避免同名产物覆盖后混测。

无重排 HEVC MP4 长 GOP：用 `--muted --sync 8.1 24.8 33.1 8.5` 验证目标画面和音频。Windows D3D11VA 使用 FFmpeg 反压流水送包，macOS 使用 VideoToolbox 异步提交。`--software-video` 强制软解，`--no-preroll` 关闭长 GOP 快路径，`--no-native-seek` 仅关闭硬件专用路径。`--packet-pipeline --software-video` 在两平台复测流水控制，不等同于 D3D11VA 驱动验收。`--packet-pipeline` 未实际进入流水或 `--fail-native-seek` 未实际注入故障时探针失败。

`--seek-pixels` 对目标帧可见区域按 Y + 交错 UV 顺序计算校验值，支持 CPU YUV420P/NV12、D3D11 回读和 VideoToolbox，P010 保留原位深。必须比较各次输出的 `PIXELS` 与参照，成功退出仅代表完成读取，不代表与参照相等。回读不计入测速。

macOS 无重排 HEVC MP4 长 GOP：用 `--muted --sync 8.1 24.8 33.1 4.2` 跑正式 Seek，再加 `--no-native-seek` 做 FFmpeg 对照。`DECODE native=1` 表示 VideoToolbox 异步追帧，elapsed 从首包出队算起，wait 是期间的后续取包等待（均为 ms），端到端仍看 TRACE t4−t0。`--fail-native-seek` 在第 32 包后强制回退并重放；`--seek-pixels` 读取 NV12 像素校验，单独用于正确性检查，不计入测速。

```sh
p=build/bin/FluxPlayerProbe
m=/tmp/fp-p0-media
"$p" "$m/av.mp4" --muted --sync 4.7 1.9 8.2
"$p" "$m/av.mp4" --muted --sync --paused 4.7 1.9
"$p" "$m/av.mp4" --muted --sync --burst 2 5 1 8 3
"$p" "$m/av.mp4" --muted --sync --4x 2 6.3 1
```

`PREROLL` 表示首段目标 PCM 入队；`TRACE` 中 `t3` 是目标画面入队，`t4` 是交换缓冲区完成，`ta` 是首段有效 PCM 提交。双轨正常定位必须满足 `ta >= t4`，并不要求音频比视频晚解码。时间戳不能代替物理屏幕和扬声器的延迟测量。

## P2–P5 补充验收（macOS arm64 / Release）

```sh
p=build/bin/FluxPlayerProbe
m=/tmp/fp-p0-media
"$p" "$m/video.mp4" --headless   # 不创建窗口，模拟输出消费 5 张递增 PTS 的帧
"$p" "$m/av.mp4" --loop         # 独立窗口，两次自然结束
"$p" "$m/av.mp4" --cycles       # 同一实例和借用窗口，50 次 open/play/seek/run/close
```

三项均通过。重开探针此前第 2 次就会执行上轮残留的 StopCommand。修复后 50 次均实际交换目标帧，借用窗口未关闭。抽样第 22/31/41 轮 RSS 为 100464/99872/98672 KiB，`ps -M` 输出行数为 22/26/26（含表头）；短期抽样不是泄漏证明。

所有权及退出：Player 持有 PlaybackSession 和 PlaybackHost。取消并回收画质候选 → 设置退出标志 → 停止音频设备回调 → 中断输入、唤醒队列并 join Worker（不持音频回调锁）→ 结束录像 → 在当前 GL 上下文解绑按键、释放渲染器及自有窗口 → 释放解码器、字幕、输入与合流器、清空帧队列和定位状态。Worker 只借用按用途划分的 ports 和进度接口。循环重播保留输入和渲染资源；借用窗口不销毁。

独立 `-fsanitize=address` 与 `-fsanitize=thread` 构建（复制 shaders，使用现有 FFmpeg 动态库）各执行 `av.mp4 5 2` 通过，无检测器报告；不代表外部库已插桩。普通、暂停、连续定位、纯音频与自然结束探针均通过。`DRAW` 记录渲染提交，`TRACE t4` 记录交换后时间，探针检查 t3 ≤ draw ≤ t4。

固定序列 VideoToolbox 三组均 32/32，实际硬件帧、零拷贝开启。每组去掉两次预热后，t4−t0 p50/p95 分别为 1381.34/1561.50、215.70/1545.72、231.55/401.37 ms；ta−t0 分别为 59.14/73.93、67.88/85.48、58.10/78.01 ms。前两组慢在 t2→t3，复测期间系统负载较高，尚未排除性能回退，不能只采用最快组。未做真实首页交互、截图动画、手动 ESC、拖窗及跨平台验收。

录制三组对照和策略边界见 [RecordProbe.md](RecordProbe.md)。

### P5 改造期间的定位对照

同一台机器、同一素材、Release，A 为本轮开始前保留的 P3/P4 探针，B 为加入异步写入和暂停分流后的探针，不开启录制。ABBA 各 32/32，硬件帧和零拷贝均为 1。每组去掉两次预热，单位 ms：

| 组 | t2→t3 p50/p95 | t0→t4 p50/p95 |
|---|---|---|
| A1 | 247.37/604.59 | 329.18/692.28 |
| B1 | 192.45/526.70 | 259.33/596.30 |
| B2 | 192.37/601.21 | 257.04/666.48 |
| A2 | 210.27/924.29 | 273.91/984.34 |

该对照未观察到本轮改造使定位变慢。A 已含 P3，没有可重放的 P1 二进制，所以不能排除 P3 相对 P1 的回退，也不能将波动全部归因于系统负载。

```sh
cmake -S . -B build-core-tests -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-core-tests --target FluxPlayer FluxPlayerProbe FluxPlayerCoreTests -j6
ctest --test-dir build-core-tests -R '^FluxPlayerCore' --no-tests=error --output-on-failure
# 下面按当前 macOS 构建的 FLUXPLAYER_RUNTIME_OUTPUT_DIR 举例
p=build/bin/FluxPlayerProbe
m=/tmp/fp-p0-media
python3 tests/integration/seek_baseline.py "$p" "$m/av.mp4" /tmp/flux-seek-run.log
"$p" "$m/av.mp4" --burst 5 8 2
"$p" "$m/av.mp4" --paused --hold=10 5
"$p" "$m/av.mp4" --fail-flush 5
"$p" "$m/audio.m4a" --audio-only 6 2
"$p" "$m/video.mp4" 5 2
"$p" "$m/audio-early.mp4" 5 --eof
"$p" "$m/av.mp4" --stall-input 5
"$p" "$m/av.mp4" --eof
# 启动样本说明中的 HTTP 服务后
"$p" http://127.0.0.1:8000/hls/index.m3u8 6 2
```

`TRACE` 的 id 为本进程发布序号，serial/epoch 来自实际入队的视频帧。t0、t1、t2、t3、t4、ta
分别是请求、命令执行、输入就绪、视频入队确认、交换缓冲返回、有效 PCM 提交的单调纳秒时间。
时间为 0 表示未观察到；PTS 为 -1 表示未记录。纯音频只等有效提交，不虚构视频呈现。
`--burst` 允许前面请求被覆盖，最后一次必须呈现。`--fail-flush` 和 `--stall-input` 以预期的错误状态为成功，
分别验证清缓存失败不发布请求、输入就绪后无包且无 EOF 不伪造对齐。脚本探针禁用键盘操作，不验证 UI 快捷键。

基线脚本专用于上述 25 fps 固定素材：先定位 5、2 秒预热，再交替定位 6、2 秒共 30 次。
使用最近秩百分位，日志文件须不存在。失败、缺失事件、目标 PTS 不符或软解回退会拒绝整组结果。
不要用该脚本对 VFR 或任意媒体套用精确 PTS 相等条件。

## 本次本机证据

基础提交 `9796f85`，含已有未提交重构；macOS 14.8.2 arm64，Release，VideoToolbox。
基准是增加观测后的工作区，不是干净提交。`av.mp4` SHA-256 为
`b3de6027f15ceb3df6f7ac8f8cbe356831ae01f84c7cbf30c75d2b6c0ee2522c`。

| 阶段 | 有效/预热 | t4−t0 p50/p95 (ms) | ta−t0 p50/p95 (ms) | 失败/覆盖 |
| --- | --- | --- | --- | --- |
| P1 身份校验前 | 30/2 | 245.56 / 461.81 | 62.30 / 71.89 | 0/0 |
| P1 身份校验后 | 30/2 | 216.89 / 316.24 | 62.16 / 72.75 | 0/0 |

只记录单组结果，不能推断稳定提速。原先探针倒退到 2 秒时曾将 6.016 秒报告为已到达，旧结果不用于比较。
屏障用例在旧接口上复现 A 将 C 的目标 3.0 改为 1.04；修复后 A/B 均被拒绝。
无包测试原先在 t2 后退出却仍为 PLAYING，修复后为 ERRORED。直接 HTTP MPD 测试不等同于
分离音视频的 DashMerger、直播重连或快速切换画质验收；这些仍需单列。未验证 Windows、Linux。

### HLS 网络定位复测

在现有构建目录运行以下命令，将 URL 参数替换为可用的网页入口。测试使用播放器当前配置，静音并隐藏窗口，逐次检查目标首帧和音频提交。

```text
build/bin/FluxPlayerProbe <URL> --app-config --muted --sync --settle 517.187808 210.198710 232.338864
```

添加 `--refresh-hls-once` 可在首次 HLS 点播跳转时强制重新解析网页。直接测试已提取的 M3U8 时，可使用 `--web-hls --page-url=<URL> --source-duration=864` 提供原网页及实际时长。分享日志前请移除签名地址和请求头。

对比时记录清单分片数量及 `path`。同一网页每次可能返回不同封装。`hls-keyframe` 表示分片内按关键帧定位，`hls-index` 表示按分片定位。`Seek source refresh` 单独报告网页解析耗时，该时间已计入 `demuxMs`。
