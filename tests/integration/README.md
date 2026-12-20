# 播放回归探针

先按 [媒体样本说明](../media/README.md) 生成 `/tmp/fp-p0-media`。需要图形会话与真实音频设备。
`FLUX_SEEK_PROBE` 只由 `FluxPlayerProbe` 定义，不会给正式播放器增加事件记录或故障开关。

## Seek 呈现与声音恢复

`--muted` 隐藏测试窗口并静音，但仍使用实际图形上下文和音频设备。`--sync` 用于目标位置仍有双轨的素材，等待每次画面交换及实际 PCM 提交后再跳转。`--paused` 和 `--burst` 仅要求最后的有效请求恢复出声。

**前向队列复用**：用至少 10 秒、PTS 与 DTS 相同的双轨长 GOP MP4 测试：

```sh
build/bin/FluxPlayerProbe sample.mp4 --muted --sync 6.1 7.5 8.6 9.9 6.1 6.2
```

对照 `TRACE` 的 `serial`、`epoch`、`presented` 和 `audio`。命中 `seek reused packet queues` 时包序号不变，解码输出代际推进；命中 `seek reused decoded frames` 时两者均不变。向后跳转和任一轨覆盖不足时应回到普通 Seek。`--seek-pixels` 需读取解码输出，因此不选已解码帧复用路径。比较时使用相同的解码后端。

**网络缓存**：将文件换成可 Range 定位的 HTTP(S) MP4，用同一进程重复一组跳转。对照 `MP4 beforeSeek` 的累计 `fetchedBytes` 和 `DECODE` 的 `wait`；耗时用 `TRACE` 的 `t4 - t0`。短片（不超过 120 秒、32 MiB）可跳到中后段并用 `--hold=16` 留出空闲补齐时间，再核对退出时的 `MP4 cache` 读入量与文件长度。`fetchedBytes` 只统计提交到缓存的字节，不是网卡流量。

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
