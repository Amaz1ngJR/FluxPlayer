# FFmpeg prebuilt dependencies

```text
ffmpeg/
├── macos-arm64/     # macOS arm64: include/, lib/, build-info.json
└── windows-x64/     # Windows x64: include/, lib/ import libraries, bin/ DLLs
```

Both platforms use source commit `5a1f107b4c78318f318897900acad1b6c6aa3f9d`.
Build/patch instructions and validation limits are in [scripts/ffmpeg/README.md](../../scripts/ffmpeg/README.md).
Do not share or overwrite generated headers between platforms. This directory consolidation
does not change binary contents beyond the Windows avformat rebuild described below.

CMake and xmake select the platform subdirectory by default; `FFMPEG_ROOT` can point
to a complete candidate prefix for isolated CMake validation. Explicit overrides
must point to a platform subdirectory or complete candidate prefix, not this parent directory.
Deployment output layouts next to the executable are unchanged.

Build provenance is in each platform's `build-info.json`. Both include FLV compatibility,
the `.fmp4` MOV extension and the discontinuous byte-range recording fix, built from the
same patch series. Windows retains the original matching codec/util/filter/scale/resample
DLLs, headers and import libraries; only avformat was rebuilt there on 2026-12-05 and
validated in isolation with `verify_ffmpeg_windows.py --self-test`. GUI playback and
D3D11VA hardware decoding still require scenario acceptance on Windows.
Keep upstream licensing and corresponding-source obligations when distributing the libraries.
