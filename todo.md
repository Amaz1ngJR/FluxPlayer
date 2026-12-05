# 待办

## P2：同步 Windows FFmpeg 预编译库与验证流程

当前仅交付和验证 macOS，此项留待 Windows 环境可用时处理，不阻塞 macOS。

[README 的 Windows 复验命令](README.md#L512) 指向仓库自带的 `avformat-61.dll`，但[验证器](scripts/ffmpeg/verify_ffmpeg_windows.c#L131) 已要求 MOV 解复用器支持 `.fmp4`，旧 DLL 尚未包含该补丁。因此，现有命令不能用于复验该旧 DLL。

- [ ] 在匹配的 Windows x64 构建环境中按[当前补丁序列](scripts/ffmpeg/patches/series)重建 `avformat-61.dll`，保留配套头文件、导入库和其他 DLL。
- [ ] 在 Windows 上对候选 DLL 运行隔离验证，确认 `.fmp4` 和既有 FLV 回归通过；补验不连续的字节范围录像在换 MAP、解码参数变化和跨段 seek 时能正确解码。
- [ ] 验证通过后更新仓库 DLL、`build-info.json` 和 README 命令。若继续分发旧 DLL，明确区分旧版兼容性复验与新候选 DLL 验证，避免让旧 DLL 跑新版必过项。
