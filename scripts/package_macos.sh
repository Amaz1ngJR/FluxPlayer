#!/bin/bash
# macOS 打包脚本：生成 FluxPlayer.app 并打包为 FluxPlayer.dmg
#
# 依赖：
#   - cmake        构建系统（需预先安装）
#   - sips         图片缩放（系统工具）
#   - iconutil     .iconset -> .icns 转换（系统工具）
#   - hdiutil      创建 .dmg 磁盘镜像（系统工具）
#   - otool / lipo / codesign   检查依赖、裁剪架构和本地签名
#
# 图标优先级：
#   1. source/pic.icns（已有则直接使用）
#   2. source/pic.png（自动转换为 .icns）
#
# 用法：
#   ./scripts/package_macos.sh
#
# 输出：
#   dist/FluxPlayer-<版本号>.dmg

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$SCRIPT_DIR/.."
# CMake 中间文件固定放在 build/cmake，最终运行产物统一放在 build/bin。
# 输出目录由 CMakeLists.txt 配置；这里分别保存路径，避免打包脚本依赖旧布局。
BUILD_DIR="$ROOT/build/cmake"
BIN_DIR="$ROOT/build/bin"
APP_NAME="FluxPlayer"
# 从 CMakeLists.txt 读取版本号，发版只需改那一处
VERSION=$(grep -m1 'project(FluxPlayer VERSION' "$ROOT/CMakeLists.txt" | grep -oE '[0-9]+\.[0-9]+\.[0-9]+')
DMG_OUT="$ROOT/dist/$APP_NAME-$VERSION.dmg"
FFMPEG_LIB_DIR="$ROOT/third_party/ffmpeg/macos-arm64/lib"
YTDLP="$ROOT/third_party/yt-dlp/macos"
ORT_LIBRARY="$ROOT/source/onnxruntime/macos-arm64/libonnxruntime.1.23.2.dylib"

for required in "$FFMPEG_LIB_DIR/libavformat.dylib" "$YTDLP/yt-dlp_macos" "$YTDLP/_internal/base_library.zip" \
    "$ROOT/source/pic2.png" "$ROOT/source/video/video_01.mp4" \
    "$ROOT/source/UI/skins/cyberpunk-neon/cyberpunk-neon.lua" \
    "$ROOT/source/models/realesrgan/realesr-general-x4v3.onnx" \
    "$ROOT/source/models/realesrgan/LICENSE" "$ROOT/source/models/realesrgan/README.md" \
    "$ORT_LIBRARY"; do
    if [ ! -f "$required" ]; then
        echo "Missing packaging input: $required" >&2
        exit 1
    fi
done

# 固定发行运行库的来源/散列；不能将同名的本机自编译库混入安装包。
printf '%s  %s\n' 'd306d2bc768540766c7ed8a1e0ff05d2870c77a934ebeee4a7bafa1b732ef299' "$ORT_LIBRARY" | shasum -a 256 -c -

# ── 1. CMake 构建（Release 模式）──────────────────────────────────────────────
cmake -S "$ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --config Release --parallel

# ── 2. 全新暂存目录，打包成功后才替换原产物 ───────────────────────────────
STAGE="$(mktemp -d "$BUILD_DIR/package.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT
APP_BUNDLE="$STAGE/$APP_NAME.app"
MACOS="$APP_BUNDLE/Contents/MacOS"
RESOURCES="$APP_BUNDLE/Contents/Resources"
mkdir -p "$MACOS"
cp "$BIN_DIR/$APP_NAME" "$MACOS/"
if [[ "$(lipo -archs "$MACOS/$APP_NAME")" != arm64 ]]; then
    echo "Expected an arm64 executable matching the bundled runtime" >&2
    exit 1
fi

# 和 Windows 共用发布清单，从源码取资源，避免增量 build/bin 中的嵌套副本。
cmake --install "$BUILD_DIR" --config Release --component PlayerResources --prefix "$STAGE/assets"
mv "$STAGE/assets/resources" "$RESOURCES"
mv "$STAGE/assets/"{fonts,shaders,licenses} "$RESOURCES/"
cmp "$ORT_LIBRARY" "$RESOURCES/onnxruntime/macos-arm64/$(basename "$ORT_LIBRARY")"
# MacOS 下的普通文件会被当作可执行代码验签。用相对链接兼容按 exe 目录查找的逻辑。
for name in fonts shaders yt-dlp-runtime; do
    ln -s "../Resources/$name" "$MACOS/$name"
done

# 从当前声明的 FFmpeg 目录复制完整依赖闭包，避免共享 build/bin 中的旧库混入发布包。
# dylib 内部使用 @loader_path，版本别名为相对符号链接，两者都要求库与 exe 同级。
cp -R "$FFMPEG_LIB_DIR/." "$APP_BUNDLE/Contents/MacOS/"

# 发布前检查每个 Mach-O 引用：系统库允许外链，其他依赖必须已在包内。
for binary in "$APP_BUNDLE/Contents/MacOS/$APP_NAME" "$APP_BUNDLE/Contents/MacOS/"*.dylib \
    "$APP_BUNDLE/Contents/Resources/onnxruntime/macos-arm64/"*.dylib; do
    [ -e "$binary" ] || { echo "Broken bundled library: $binary" >&2; exit 1; }
    # otool -L 也会列出 dylib 自身的 LC_ID_DYLIB，它不是需要解析的外部依赖。
    install_name="$(otool -D "$binary" | awk 'NR == 2 { print; exit }')"
    otool -L "$binary" | awk 'NR > 1 { print $1 }' | while IFS= read -r dependency; do
        [ "$dependency" != "$install_name" ] || continue
        case "$dependency" in
            @loader_path/*|@executable_path/*)
                if [[ "$dependency" == @loader_path/* ]]; then
                    dependency_path="$(dirname "$binary")/${dependency#*/}"
                else
                    dependency_path="$APP_BUNDLE/Contents/MacOS/${dependency#*/}"
                fi
                [ -e "$dependency_path" ] || {
                    echo "Missing dependency for $binary: $dependency" >&2
                    exit 1
                }
                ;;
            /System/*|/usr/lib/*) ;;
            *) echo "Unbundled dependency for $binary: $dependency" >&2; exit 1 ;;
        esac
    done
done

# 仅修改暂存副本。仓库中的 Python.framework 包含展开的别名，
# 先检查文件内容一致，再重建相对链接，避免依赖升级时误删不同文件。
runtime="$RESOURCES/yt-dlp-runtime"
ditto "$YTDLP" "$runtime"
framework="$runtime/_internal/Python.framework"
versions=("$framework"/Versions/[0-9]*)
if [[ ${#versions[@]} -ne 1 || ! -f "${versions[0]}/Python" ]]; then
    echo "Unexpected Python.framework layout" >&2
    exit 1
fi
restore_alias() {
    local path="$1" target="$2"
    diff -qr "$path" "$(dirname "$path")/$target"
    rm -rf "$path"
    ln -s "$target" "$path"
}
restore_alias "$framework/Versions/Current" "$(basename "${versions[0]}")"
restore_alias "$framework/Resources" Versions/Current/Resources
restore_alias "$framework/Python" Versions/Current/Python
restore_alias "$runtime/_internal/Python" Python.framework/Python

# 仅保留与主程序一致的架构。保留 PyInstaller 启动器的嵌入数据并实际启动验证。
find "$runtime" -type f \
    \( -name '*.so' -o -name '*.dylib' -o -name Python -o -name yt-dlp_macos \) \
    -print0 > "$STAGE/mach-o.list"
while IFS= read -r -d '' binary; do
    if [[ "$(lipo -archs "$binary")" != arm64 ]]; then
        lipo "$binary" -thin arm64 -output "$binary"
    fi
done < "$STAGE/mach-o.list"
codesign --force --sign - "$framework"
codesign --verify --strict "$framework"
"$MACOS/yt-dlp-runtime/yt-dlp_macos" --ignore-config --list-extractors > "$STAGE/extractors"
test -s "$STAGE/extractors"

# ── 3. 图标处理 ───────────────────────────────────────────────────────────────
ICNS_OUT="$APP_BUNDLE/Contents/Resources/AppIcon.icns"
if [ -f "$ROOT/source/pic.icns" ]; then
    # 已有 .icns，直接使用
    cp "$ROOT/source/pic.icns" "$ICNS_OUT"
else
    # 从 source/pic.png 生成 .icns
    # iconutil 要求 iconset 目录包含各尺寸 PNG，命名格式固定
    ICONSET="$BUILD_DIR/AppIcon.iconset"
    mkdir -p "$ICONSET"
    for size in 16 32 128 256 512; do
        sips -z $size $size "$ROOT/source/pic.png" --out "$ICONSET/icon_${size}x${size}.png" >/dev/null
        sips -z $((size*2)) $((size*2)) "$ROOT/source/pic.png" --out "$ICONSET/icon_${size}x${size}@2x.png" >/dev/null
    done
    iconutil -c icns "$ICONSET" -o "$ICNS_OUT"
    rm -rf "$ICONSET"
fi

# ── 4. Info.plist（告知 macOS 如何启动 .app）─────────────────────────────────
cat > "$APP_BUNDLE/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>             <string>FluxPlayer</string>
    <key>CFBundleExecutable</key>       <string>FluxPlayer</string>
    <key>CFBundleIdentifier</key>       <string>com.fluxplayer.app</string>
    <key>CFBundleVersion</key>          <string>$VERSION</string>
    <key>CFBundleShortVersionString</key><string>$VERSION</string>
    <key>CFBundleIconFile</key>         <string>AppIcon</string>
    <key>CFBundlePackageType</key>      <string>APPL</string>
    <key>NSHighResolutionCapable</key>  <true/>
</dict>
</plist>
EOF

# ── 5. 本地临时签名及 ULMO 压缩镜像 ──────────────────────────────────────
# 此处仅保证本地签名完整性。外部分发仍需 Developer ID 签名与公证。
codesign --force --sign - "$APP_BUNDLE"
codesign --verify --deep --strict "$APP_BUNDLE"
hdiutil create -volname "$APP_NAME" -srcfolder "$APP_BUNDLE" \
    -format ULMO "$STAGE/$APP_NAME.dmg"
hdiutil verify -quiet "$STAGE/$APP_NAME.dmg"

mkdir -p "$ROOT/dist"
rm -rf "$BIN_DIR/$APP_NAME.app"
mv "$APP_BUNDLE" "$BIN_DIR/"
mv -f "$STAGE/$APP_NAME.dmg" "$DMG_OUT"
echo "Done: $DMG_OUT"
