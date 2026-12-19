# P0 本地媒体样本

`hdr_pq_test.mp4` 是随仓库保留的 HDR/PQ 测试素材，不参与启动测速或安装包分发。下面的脚本生成独立的回归素材，`av.mp4` 等生成文件无需复制到 `source/video/`。

需要 Python 3.6+ 和 PATH 中同一套 `ffmpeg`、`ffprobe`（FFmpeg 4，启用
lavfi、libx264、AAC 和 PNG）。在仓库根目录执行；Homebrew 的 `ffmpeg@4`
未加入 PATH 时先执行第一行：

```sh
export PATH="$(brew --prefix ffmpeg@4)/bin:$PATH"
python3 tests/media/generate.py /tmp/fp-p0-media
```

使用专用空目录，重复执行会覆盖同名文件，不清理其他文件。素材全部由本地
测试图和 440 Hz 正弦波生成，不下载外部资源，不要提交输出目录。

| 文件 | 预期内容 |
| --- | --- |
| `av.mp4` | 12 秒 H.264 + AAC，640×360，25 fps，含 B 帧，GOP 100 帧（4 秒） |
| `audio.m4a` | 仅复制原音轨，48 kHz |
| `video.mp4` | 仅复制原视频轨 |
| `audio-early.mp4` | 视频仍为 12 秒，音频在约 6 秒结束，不补静音 |
| `still.png` | 原视频首帧 |
| `hls/index.m3u8`、`hls/part*.ts` | 原音视频转封装为本地点播 HLS，目标分片时长 4 秒 |

脚本用 ffprobe 检查各动态视频的 300 帧、关键帧位置和 B 帧存在性。
`manifest.json` 的 `media` 记录实测时长（秒）、各轨平均帧率 `avg_frame_rate`、
起始 `start_pts`（乘 `time_base` 得秒）、`start_time`（秒）和视频关键帧序号
`key_frames`（从 0 开始）、间距 `gop_frames`（帧）。静态图没有播放时长，
非视频轨的帧率无意义；探测不到的字段可能缺省或为 null。HLS 起始时间可能
不为零。`sha256` 和终端输出覆盖媒体、播放列表及其引用的分片，编码器或
版本不同可能导致校验值变化。

在单独终端仅向本机提供 HTTP 服务：

```sh
cd /tmp/fp-p0-media && python3 -m http.server 8000 --bind 127.0.0.1
```

用播放器打开 `http://127.0.0.1:8000/hls/index.m3u8`，测试后按 Ctrl+C 停止服务。
