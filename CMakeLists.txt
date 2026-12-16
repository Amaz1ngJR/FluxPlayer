# CMake 最低版本要求。3.16 起支持预编译头（target_precompile_headers）
cmake_minimum_required(VERSION 3.16)

# 声明项目名称、版本，启用 C 和 C++ 两种语言
project(FluxPlayer VERSION 0.10.2 LANGUAGES C CXX)

# macOS 上需要 Objective-C++ 才能编译 WebLogin_mac.mm（WKWebView 桥接层）
if(APPLE)
    enable_language(OBJCXX)
    enable_language(OBJC)
endif()

# 要求使用 C++17 标准，且不允许降级
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 生成 compile_commands.json，供 clangd/ccache 等工具使用
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Optional local ASR. No download during configure; use a pinned whisper.cpp checkout.
set(FLUX_WHISPER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/whisper.cpp" CACHE PATH "Path to whisper.cpp source; empty disables realtime subtitles")
if(FLUX_WHISPER_SOURCE_DIR)
    function(flux_add_whisper)
        set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
        # Static linkage keeps packaged players independent of the source checkout.
        set(BUILD_SHARED_LIBS OFF)
        add_subdirectory("${FLUX_WHISPER_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/whisper" EXCLUDE_FROM_ALL)
    endfunction()
    flux_add_whisper()
endif()

# ========================
# 配置路径
# ========================
# 如果外部没有通过 -DFFMPEG_ROOT=... 指定路径，则按平台设置默认值
if(NOT DEFINED FFMPEG_ROOT)
    if(WIN32)
        set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/windows-x64")
    elseif(APPLE)
        # macOS：使用项目内的预编译版本（与 Windows 对称）
        set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg/macos-arm64")
    else()
        set(FFMPEG_ROOT "/usr/local")
    endif()
endif()

# ========================
# 1. GLAD（OpenGL 函数加载器）
# ========================
# add_library(名称 类型 源文件...) — 编译为静态库 .a/.lib
add_library(glad STATIC
    third_party/glad/src/glad.c
)
# PUBLIC 表示：使用 glad 的目标也会自动获得这个头文件搜索路径
target_include_directories(glad PUBLIC
    third_party/glad/include
)

# ========================
# 2. GLFW（窗口和 OpenGL 上下文管理）
# ========================
set(GLFW_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw-3.3.8)

# GLFW 各平台共用的源文件
set(GLFW_COMMON_SOURCES
    ${GLFW_SRC_DIR}/src/context.c
    ${GLFW_SRC_DIR}/src/init.c
    ${GLFW_SRC_DIR}/src/input.c
    ${GLFW_SRC_DIR}/src/monitor.c
    ${GLFW_SRC_DIR}/src/vulkan.c
    ${GLFW_SRC_DIR}/src/window.c
    ${GLFW_SRC_DIR}/src/egl_context.c
    ${GLFW_SRC_DIR}/src/osmesa_context.c
)

# 根据当前平台选择对应的平台源文件和宏定义
if(APPLE)
    # macOS 使用 Cocoa 后端，需要编译 Objective-C (.m) 文件
    enable_language(OBJC)
    set(GLFW_PLATFORM_SOURCES
        ${GLFW_SRC_DIR}/src/cocoa_init.m
        ${GLFW_SRC_DIR}/src/cocoa_joystick.m
        ${GLFW_SRC_DIR}/src/cocoa_monitor.m
        ${GLFW_SRC_DIR}/src/cocoa_window.m
        ${GLFW_SRC_DIR}/src/cocoa_time.c
        ${GLFW_SRC_DIR}/src/posix_thread.c
        ${GLFW_SRC_DIR}/src/nsgl_context.m
    )
    set(GLFW_PLATFORM_DEFINES _GLFW_COCOA)
elseif(WIN32)
    # Windows 使用 Win32 后端
    set(GLFW_PLATFORM_SOURCES
        ${GLFW_SRC_DIR}/src/win32_init.c
        ${GLFW_SRC_DIR}/src/win32_joystick.c
        ${GLFW_SRC_DIR}/src/win32_monitor.c
        ${GLFW_SRC_DIR}/src/win32_time.c
        ${GLFW_SRC_DIR}/src/win32_thread.c
        ${GLFW_SRC_DIR}/src/win32_window.c
        ${GLFW_SRC_DIR}/src/wgl_context.c
    )
    set(GLFW_PLATFORM_DEFINES _GLFW_WIN32)
elseif(UNIX)
    # Linux 使用 X11 后端
    set(GLFW_PLATFORM_SOURCES
        ${GLFW_SRC_DIR}/src/x11_init.c
        ${GLFW_SRC_DIR}/src/x11_monitor.c
        ${GLFW_SRC_DIR}/src/x11_window.c
        ${GLFW_SRC_DIR}/src/xkb_unicode.c
        ${GLFW_SRC_DIR}/src/posix_time.c
        ${GLFW_SRC_DIR}/src/posix_thread.c
        ${GLFW_SRC_DIR}/src/glx_context.c
        ${GLFW_SRC_DIR}/src/linux_joystick.c
    )
    set(GLFW_PLATFORM_DEFINES _GLFW_X11)
endif()

add_library(glfw STATIC
    ${GLFW_COMMON_SOURCES}
    ${GLFW_PLATFORM_SOURCES}
)
# PUBLIC：glfw 的头文件路径会传递给所有依赖 glfw 的目标
target_include_directories(glfw PUBLIC
    ${GLFW_SRC_DIR}/include
)
# PRIVATE：平台宏只在编译 glfw 自身时生效，不传递给使用者
target_compile_definitions(glfw PRIVATE ${GLFW_PLATFORM_DEFINES})

# macOS 的 .m 文件需要禁用 ARC（自动引用计数），GLFW 自己管理内存
if(APPLE)
    set_source_files_properties(
        ${GLFW_SRC_DIR}/src/cocoa_init.m
        ${GLFW_SRC_DIR}/src/cocoa_joystick.m
        ${GLFW_SRC_DIR}/src/cocoa_monitor.m
        ${GLFW_SRC_DIR}/src/cocoa_window.m
        ${GLFW_SRC_DIR}/src/nsgl_context.m
        PROPERTIES COMPILE_FLAGS "-fno-objc-arc"
    )
endif()

# 禁用 GLFW 的编译警告（第三方库，不需要关注其警告）
# $<...> 是生成器表达式，意思是：非 MSVC 编译器才加 -w 参数
target_compile_options(glfw PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)

# ========================
# 3. ImGui（即时模式 GUI 库）
# ========================
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)

add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_demo.cpp       # 演示窗口，可在 debug 时查看所有控件
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp     # GLFW 输入后端
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp  # OpenGL3 渲染后端
)
target_include_directories(imgui PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
# imgui 依赖 glfw 和 glad，PUBLIC 表示使用 imgui 的目标也会自动链接它们
target_link_libraries(imgui PUBLIC glfw glad)
target_compile_options(imgui PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)

# ========================
# 4. tinyfiledialogs（系统文件对话框）
# ========================
# 纯 C 文件，单独编译为静态库，避免与 C++ 预编译头（PCH）冲突
add_library(tinyfiledialogs STATIC third_party/tinyfiledialogs/tinyfiledialogs.c)
target_include_directories(tinyfiledialogs PUBLIC third_party/tinyfiledialogs)

# ========================
# 5. Lua 5.4（皮肤脚本沙箱运行时）
# ========================
# 固定使用仓库内置 Lua，保证 Windows/macOS/Linux 版本一致且发布包不依赖系统安装。
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS "third_party/lua/src/*.c")
add_library(lua_static STATIC ${LUA_SOURCES})
target_include_directories(lua_static PUBLIC third_party/lua/src)
target_compile_definitions(lua_static PRIVATE
    $<$<PLATFORM_ID:Windows>:LUA_USE_WINDOWS>
    $<$<PLATFORM_ID:Darwin>:LUA_USE_MACOSX>
    $<$<PLATFORM_ID:Linux>:LUA_USE_LINUX>
)
target_compile_options(lua_static PRIVATE $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
if(UNIX AND NOT APPLE)
    target_link_libraries(lua_static PUBLIC m ${CMAKE_DL_LIBS})
endif()

# ========================
# 6. FluxPlayer 主程序
# ========================
# CONFIGURE_DEPENDS：新增/删除 .cpp 时 cmake --build 自动重新 glob，无需手动 cmake
file(GLOB_RECURSE FLUXPLAYER_SOURCES CONFIGURE_DEPENDS "src/*.cpp")

# 平台相关 WebLogin：glob 会抓入两个实现，先移除非本平台的，再追加 .mm
if(APPLE)
    list(REMOVE_ITEM FLUXPLAYER_SOURCES "${CMAKE_SOURCE_DIR}/src/utils/WebLogin_win.cpp")
    list(APPEND FLUXPLAYER_SOURCES src/utils/WebLogin_mac.mm)
    list(APPEND FLUXPLAYER_SOURCES src/utils/BrowserRefresh_mac.mm)
    set_source_files_properties(src/utils/WebLogin_mac.mm
        PROPERTIES COMPILE_FLAGS "-fno-objc-arc")
    set_source_files_properties(src/utils/BrowserRefresh_mac.mm
        PROPERTIES COMPILE_FLAGS "-fno-objc-arc")
elseif(WIN32)
    # WebLogin_win.cpp 已被 glob 收录，WebLogin_mac.mm 是 .mm 不在 glob 里，无需处理
endif()

# add_executable：将源文件编译并链接为可执行程序
if(WIN32)
    # source/app.rc 把 source/pic.ico 嵌入 exe，让资源管理器/任务栏/快捷方式都显示图标
    # （缺此步快捷方式图标为空白）。windres 默认在 .rc 所在目录搜索 pic.ico。
    add_executable(FluxPlayer WIN32 ${FLUXPLAYER_SOURCES} source/app.rc)
else()
    add_executable(FluxPlayer ${FLUXPLAYER_SOURCES})
endif()
if(FLUX_WHISPER_SOURCE_DIR)
    target_compile_definitions(FluxPlayer PRIVATE FLUX_WHISPER=1)
    target_link_libraries(FluxPlayer PRIVATE whisper)
    add_custom_command(TARGET FluxPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:FluxPlayer>/resources/licenses/whisper"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FLUX_WHISPER_SOURCE_DIR}/LICENSE"
            "$<TARGET_FILE_DIR:FluxPlayer>/resources/licenses/whisper/LICENSE")
endif()

# 皮肤资源清单：供下方资源复制步骤做 DEPENDS，确保改皮肤即重新复制。
# （不再挂进 target_sources：HEADER_FILE_ONLY 只影响编译依赖，不会触发复制步骤。）
file(GLOB_RECURSE FLUXPLAYER_SKIN_ASSETS CONFIGURE_DEPENDS
    "source/UI/skins/*.lua"
    "source/UI/skins/*.svg"
)

# 离线 ORT 按资源绝对路径动态加载，不链接到基础播放器；源资源变化触发部署。
file(GLOB_RECURSE FLUXPLAYER_ORT_ASSETS CONFIGURE_DEPENDS "source/onnxruntime/*")
list(APPEND FLUXPLAYER_SKIN_ASSETS ${FLUXPLAYER_ORT_ASSETS})

# CMake 的缓存、对象文件和静态库保留在 -B 指定的 build/cmake 中；
# 只有可直接运行的主程序进入共享的 build/bin。xmake 也把主程序及运行时依赖
# 输出到同一目录，因此切换构建系统后可以直接运行同一条路径。
#
# 多配置生成器（Visual Studio/Xcode）默认会追加 Debug/Release 子目录。
# 为每种标准配置显式设置输出路径，保证所有生成器都遵守 build/bin 约定。
set(FLUXPLAYER_RUNTIME_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/bin" CACHE PATH
    "Runtime output directory (override for isolated dependency validation)")
set_target_properties(FluxPlayer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${FLUXPLAYER_RUNTIME_OUTPUT_DIR}"
)
foreach(_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set_target_properties(FluxPlayer PROPERTIES
        "RUNTIME_OUTPUT_DIRECTORY_${_config}" "${FLUXPLAYER_RUNTIME_OUTPUT_DIR}"
    )
endforeach()


# yt-dlp 打包路径：编译时固定，避免运行时路径推算失败
if(APPLE)
    set(YTDLP_BUNDLED_PATH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yt-dlp/yt-dlp_macos")
elseif(WIN32)
    set(YTDLP_BUNDLED_PATH "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yt-dlp/yt-dlp.exe")
else()
    set(YTDLP_BUNDLED_PATH "")
endif()
string(REPLACE "\\" "/" YTDLP_BUNDLED_PATH "${YTDLP_BUNDLED_PATH}")
if(EXISTS "${YTDLP_BUNDLED_PATH}")
    target_compile_definitions(FluxPlayer PRIVATE
        YTDLP_BUNDLED_PATH="${YTDLP_BUNDLED_PATH}")
endif()

# 传递版本号宏到代码（从 project VERSION 读取，用于 UI 显示和打包）
target_compile_definitions(FluxPlayer PRIVATE
    FLUXPLAYER_VERSION="${CMAKE_PROJECT_VERSION}"
)

# 预编译头（PCH）：把常用的 STL 头和 Logger.h 预先编译好，
# 后续每个 .cpp 直接复用，避免重复解析，显著加快编译速度
target_precompile_headers(FluxPlayer PRIVATE "include/FluxPlayer/pch.h")
target_compile_options(FluxPlayer PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

# ========================
# 6.1 测试目标
# ========================
# 核心规则库：只含不依赖窗口/GL/设备的核心源文件，供单测和播放器共同链接。
# 新增可单测的核心源文件时同时加入这里，并保持既有的编译选项与标准。
include(CTest)
if(BUILD_TESTING)
    add_library(FluxPlayerCore STATIC
        src/core/SeekCoordinator.cpp
        src/core/FrameQueue.cpp
        src/core/PacketQueue.cpp
        src/utils/Logger.cpp
        src/utils/Config.cpp
        src/utils/AtomicFile.cpp
        src/renderer/DisplayGeometry.cpp
        src/renderer/PictureSettings.cpp
        src/decoder/Frame.cpp
        src/core/AVSync.cpp
        src/core/PTSNormalizer.cpp
        src/core/CommandQueue.cpp
        src/core/VideoScheduler.cpp
        src/recorder/WriteLatencyStats.cpp
        src/ui/PlaybackShortcuts.cpp
        src/decoder/VideoDecoder.cpp
    )
    target_include_directories(FluxPlayerCore PUBLIC
        include
        ${FFMPEG_ROOT}/include
    )
    target_link_directories(FluxPlayerCore PUBLIC ${FFMPEG_ROOT}/lib)
    target_link_libraries(FluxPlayerCore PUBLIC avcodec avutil swresample swscale)
    target_compile_features(FluxPlayerCore PUBLIC cxx_std_17)
    target_compile_options(FluxPlayerCore PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

    add_executable(FluxPlayerCoreTests
        tests/core/TestMain.cpp
        tests/core/SeekCoordinatorTests.cpp
        tests/core/SeekStateTests.cpp
        tests/core/CommandQueueTests.cpp
        tests/core/PlaybackShortcutsTests.cpp
        tests/core/VideoSchedulerTests.cpp
        tests/core/WriteLatencyStatsTests.cpp
        tests/core/RecordingPolicyTests.cpp
        tests/core/FrameQueueTests.cpp
        tests/core/PacketQueueTests.cpp
        tests/core/AVSyncTests.cpp
        tests/core/VideoDecoderRecoveryTests.cpp
        tests/core/PTSNormalizerCalibrationTests.cpp
    )
    target_link_libraries(FluxPlayerCoreTests PRIVATE FluxPlayerCore)
    target_compile_features(FluxPlayerCoreTests PRIVATE cxx_std_17)
    target_compile_options(FluxPlayerCoreTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    # 与主程序一致：产物落在 build/bin，紧邻随包分发的 FFmpeg dylib。
    set_target_properties(FluxPlayerCoreTests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${FLUXPLAYER_RUNTIME_OUTPUT_DIR}")
    if(APPLE)
        set_target_properties(FluxPlayerCoreTests PROPERTIES
            BUILD_RPATH "@executable_path"
            INSTALL_RPATH "@executable_path")
    endif()
    add_test(NAME FluxPlayerCoreTests COMMAND FluxPlayerCoreTests)
    set_tests_properties(FluxPlayerCoreTests PROPERTIES
        ENVIRONMENT "DYLD_LIBRARY_PATH=${FLUXPLAYER_RUNTIME_OUTPUT_DIR};LD_LIBRARY_PATH=${FLUXPLAYER_RUNTIME_OUTPUT_DIR}")

    # 真实播放器集成探针：复用主程序全部源文件与链接项，只替换入口。
    # 不注册为 CTest 用例（需要窗口和媒体样本），由人/脚本按需运行。
    add_executable(FluxPlayerProbe tests/integration/ProbeMain.cpp ${FLUXPLAYER_SOURCES})
    target_compile_definitions(FluxPlayerProbe PRIVATE FLUX_SEEK_PROBE)
    foreach(_prop IN ITEMS COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES
                             INCLUDE_DIRECTORIES LINK_LIBRARIES LINK_DIRECTORIES LINK_OPTIONS)
        # 读取主程序已解析的构建/链接属性，避免两处维护同一份依赖列表。
        set(_values "$<TARGET_PROPERTY:FluxPlayer,${_prop}>")
        if(_prop STREQUAL "COMPILE_DEFINITIONS" OR _prop STREQUAL "COMPILE_OPTIONS"
           OR _prop STREQUAL "COMPILE_FEATURES" OR _prop STREQUAL "LINK_OPTIONS")
            set_property(TARGET FluxPlayerProbe APPEND PROPERTY "${_prop}" "${_values}")
        else()
            set_target_properties(FluxPlayerProbe PROPERTIES "${_prop}" "${_values}")
        endif()
    endforeach()
    # 只对探针目标重命名入口：用生成器表达式按目标名限定（多个探针共用同一条规则），
    # 否则源文件属性会串到主程序的 main.cpp，造成 _main 缺失。
    set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS
        "$<$<OR:$<STREQUAL:$<TARGET_PROPERTY:NAME>,FluxPlayerProbe>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,FluxPlayerRecordProbe>>:main=fluxplayer_app_main>")
    set_target_properties(FluxPlayerProbe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${FLUXPLAYER_RUNTIME_OUTPUT_DIR}")

    # 录制测量探针（P5）：同一生产代码路径下对比录制/不录制的写包耗时。
    add_executable(FluxPlayerRecordProbe tests/integration/RecordProbe.cpp ${FLUXPLAYER_SOURCES})
    target_compile_definitions(FluxPlayerRecordProbe PRIVATE FLUX_RECORD_PROBE)
    foreach(_prop IN ITEMS COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES
                             INCLUDE_DIRECTORIES LINK_LIBRARIES LINK_DIRECTORIES LINK_OPTIONS)
        set(_values "$<TARGET_PROPERTY:FluxPlayer,${_prop}>")
        if(_prop STREQUAL "COMPILE_DEFINITIONS" OR _prop STREQUAL "COMPILE_OPTIONS"
           OR _prop STREQUAL "COMPILE_FEATURES" OR _prop STREQUAL "LINK_OPTIONS")
            set_property(TARGET FluxPlayerRecordProbe APPEND PROPERTY "${_prop}" "${_values}")
        else()
            set_target_properties(FluxPlayerRecordProbe PROPERTIES "${_prop}" "${_values}")
        endif()
    endforeach()
    target_include_directories(FluxPlayerRecordProbe PRIVATE tests/integration)
    set_target_properties(FluxPlayerRecordProbe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${FLUXPLAYER_RUNTIME_OUTPUT_DIR}")
    if(APPLE)
        set_target_properties(FluxPlayerRecordProbe PROPERTIES
            BUILD_RPATH "@executable_path"
            INSTALL_RPATH "@executable_path")
    endif()

    if(APPLE)
        set_target_properties(FluxPlayerProbe PROPERTIES
            BUILD_RPATH "@executable_path"
            INSTALL_RPATH "@executable_path")
    endif()
endif()

# 项目自身的头文件搜索路径（PRIVATE：只对 FluxPlayer 自身生效）
target_include_directories(FluxPlayer PRIVATE
    include              # 项目头文件根目录
    third_party/glm      # 数学库（仅头文件）
    third_party          # 项目内其他模块使用的仅头文件第三方库根目录
)

# GLFW/GLAD 由 imgui 的 PUBLIC 依赖统一传递，避免在依赖库前直接列出后又被追加。
# 静态链接顺序由目标依赖图保证：先 imgui，再 glfw/glad。
target_link_libraries(FluxPlayer PRIVATE imgui tinyfiledialogs lua_static)

# FFmpeg：添加头文件路径和库搜索路径，然后链接各个模块
target_include_directories(FluxPlayer PRIVATE ${FFMPEG_ROOT}/include)
target_link_directories(FluxPlayer PRIVATE ${FFMPEG_ROOT}/lib)
target_link_libraries(FluxPlayer PRIVATE avformat avcodec avutil swscale swresample)
if(WIN32 OR EXISTS "${FFMPEG_ROOT}/lib/libavfilter.dylib")
    target_link_libraries(FluxPlayer PRIVATE avfilter)
    target_compile_definitions(FluxPlayer PRIVATE FLUXPLAYER_HAVE_SR_COLOR_FILTERS)
endif()

# 平台相关的系统库链接
if(APPLE)
    # macOS 使用 framework 形式的系统库
    find_library(OPENGL_FRAMEWORK OpenGL)
    find_library(COCOA_FRAMEWORK Cocoa)
    find_library(COREVIDEO_FRAMEWORK CoreVideo)
    find_library(VIDEOTOOLBOX_FRAMEWORK VideoToolbox)
    find_library(COREMEDIA_FRAMEWORK CoreMedia)
    find_library(IOSURFACE_FRAMEWORK IOSurface)
    find_library(IOKIT_FRAMEWORK IOKit)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation)
    find_library(AUDIOTOOLBOX_FRAMEWORK AudioToolbox)  # 音频输出
    find_library(WEBKIT_FRAMEWORK WebKit)              # WKWebView 内置登录窗口
    target_link_libraries(FluxPlayer PRIVATE
        ${OPENGL_FRAMEWORK}
        ${COCOA_FRAMEWORK}
        ${COREVIDEO_FRAMEWORK}
        ${VIDEOTOOLBOX_FRAMEWORK}
        ${COREMEDIA_FRAMEWORK}
        ${IOSURFACE_FRAMEWORK}
        ${IOKIT_FRAMEWORK}
        ${COREFOUNDATION_FRAMEWORK}
        ${AUDIOTOOLBOX_FRAMEWORK}
        ${WEBKIT_FRAMEWORK}
    )
elseif(WIN32)
    target_link_libraries(FluxPlayer PRIVATE
        opengl32    # OpenGL
        gdi32       # Windows 图形设备接口
        winmm       # Windows 多媒体（音频输出）
        ole32       # COM 组件
        comdlg32    # 文件对话框
        d3d11       # D3D11VA 硬件解码
        d3dcompiler # NV12/P010 GPU 采样着色器
        dxgi        # DXGI 设备枚举
        shell32     # SHGetFolderPath（应用数据目录）
        advapi32    # 私有临时文件的 Windows 安全描述符
        uuid        # IID_IUnknown 等 COM IID（与 xmake Windows 链接项一致）
    )

    # WebView2 SDK 检测：放在 third_party/webview2/ 下时自动启用内置登录窗口
    # 期望文件：
    #   - third_party/webview2/include/WebView2.h
    #     （微软官方单头文件，MIT/Apache-2.0）
    #   - third_party/webview2/runtimes/win-x64/WebView2Loader.dll
    #     （来自 Microsoft.Web.WebView2 NuGet 包；不需要 .lib，运行时通过
    #      LoadLibraryW 动态加载，但该 DLL 不随 WebView2 Runtime 分发，
    #      必须由应用自带——构建时拷到 exe 旁边）
    set(WEBVIEW2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2")
    if(EXISTS "${WEBVIEW2_ROOT}/include/WebView2.h")
        message(STATUS "WebView2 SDK header detected: ${WEBVIEW2_ROOT}/include/WebView2.h")
        target_compile_definitions(FluxPlayer PRIVATE FLUXPLAYER_HAVE_WEBVIEW2)
        target_include_directories(FluxPlayer PRIVATE "${WEBVIEW2_ROOT}/include")

        set(WEBVIEW2_LOADER_DLL "${WEBVIEW2_ROOT}/runtimes/win-x64/WebView2Loader.dll")
        if(EXISTS "${WEBVIEW2_LOADER_DLL}")
            message(STATUS "WebView2Loader.dll detected: ${WEBVIEW2_LOADER_DLL}")
            add_custom_command(TARGET FluxPlayer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${WEBVIEW2_LOADER_DLL}"
                    $<TARGET_FILE_DIR:FluxPlayer>
                COMMENT "Copying WebView2Loader.dll"
            )
            # WebView2Loader.dll 是运行时 LoadLibraryW 动态加载的（不在 exe 的
            # PE 导入表里），file(GET_RUNTIME_DEPENDENCIES) 扫不到它，因此必须显式
            # 安装到 staging，否则 Inno Setup 打包后安装的程序找不到该 DLL。
            install(FILES "${WEBVIEW2_LOADER_DLL}" DESTINATION .)
        else()
            message(WARNING "WebView2Loader.dll 未找到: ${WEBVIEW2_LOADER_DLL}\n"
                            "请从 Microsoft.Web.WebView2 NuGet 包提取 runtimes/win-x64/native/WebView2Loader.dll，\n"
                            "放到 third_party/webview2/runtimes/win-x64/ 下后重新构建；\n"
                            "否则运行时会报『加载 WebView2Loader.dll 失败』。")
        endif()
    else()
        message(STATUS "WebView2 SDK header 未检测到（third_party/webview2/include/WebView2.h 缺失），"
                       "内置登录窗口将编译为占位实现，运行时返回 Unsupported")
    endif()
elseif(UNIX)
    target_link_libraries(FluxPlayer PRIVATE
        GL          # OpenGL
        X11         # X 窗口系统
        pthread     # 多线程
        dl          # 动态库加载
        asound      # ALSA 音频输出
    )
endif()

# Debug 模式下定义 DEBUG 宏，用于条件编译调试代码
# $<$<CONFIG:Debug>:DEBUG> 是生成器表达式，支持 Xcode/VS 等多配置生成器
target_compile_definitions(FluxPlayer PRIVATE $<$<CONFIG:Debug>:DEBUG>)

# TCP 日志选项：编译时可通过 -DENABLE_TCP_LOG=ON 开启，
# 开启后可用 nc <ip> <port> 远程查看实时日志
option(ENABLE_TCP_LOG "Enable TCP log server for remote log viewing" OFF)
if(ENABLE_TCP_LOG)
    target_compile_definitions(FluxPlayer PRIVATE ENABLE_TCP_LOG)
endif()

# macOS：设置 rpath，让可执行文件在构建目录和安装后都能找到 dylib
if(APPLE)
    set_target_properties(FluxPlayer PROPERTIES
        BUILD_RPATH "@executable_path"
        INSTALL_RPATH "@executable_path"
    )
endif()

# 运行时资源复制（shaders / fonts / source / resources）。
#
# 不能只靠 POST_BUILD：POST_BUILD 随可执行文件重新链接而触发，而 Lua/SVG 皮肤
# 不参与编译。曾因此出现"改了皮肤、cmake --build 报 Built target、但运行目录仍是
# 旧皮肤"的情况。这里用 stamp 文件显式声明 DEPENDS，皮肤内容变化即重新复制。
file(GLOB_RECURSE FLUXPLAYER_SHADER_ASSETS CONFIGURE_DEPENDS "assets/shaders/*")
file(GLOB_RECURSE FLUXPLAYER_FONT_ASSETS   CONFIGURE_DEPENDS "assets/fonts/*")
file(GLOB_RECURSE FLUXPLAYER_SOURCE_ASSETS CONFIGURE_DEPENDS "source/*")
file(GLOB FLUXPLAYER_CCTV_NOTICES CONFIGURE_DEPENDS "third_party/cctv_h5e/*")

set(FLUXPLAYER_RESOURCE_STAMP "${CMAKE_CURRENT_BINARY_DIR}/fluxplayer_resources.stamp")
add_custom_command(
    OUTPUT "${FLUXPLAYER_RESOURCE_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cctv_h5e
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/licenses/cctv_h5e
    # source/ 全拷贝（开发期依赖，含字幕测试、封面兜底图）
    # 先删目标再拷：copy_directory 只做覆盖，不会清除已删除的旧皮肤或
    # 历史嵌套目录（source/source/...），残留旧文件会被运行时误加载。
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/source
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source
    # Only base is bundled; never copy optional downloaded Whisper weights.
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/whisper
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/whisper
    COMMAND ${CMAKE_COMMAND} -E make_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/whisper
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/whisper
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/whisper/ggml-small-q3_k.bin
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/whisper/README.md
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/whisper
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/whisper/ggml-small-q3_k.bin
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/whisper/README.md
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/whisper
    # 清理部署副本中的旧模型，仅分发当前内置模型。
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/realesrgan
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/realesrgan
    COMMAND ${CMAKE_COMMAND} -E make_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/realesrgan
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/realesrgan
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/realesr-general-x4v3.onnx
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/LICENSE
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/README.md
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/source/models/realesrgan
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/realesr-general-x4v3.onnx
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/LICENSE
        ${CMAKE_CURRENT_SOURCE_DIR}/source/models/realesrgan/README.md
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/models/realesrgan
    # 皮肤包内置回退路径：与开发期 source/UI/skins 解耦，
    # 让发布版即便缺失开发目录也能从 resources/skins 加载到内置 cyberpunk-neon。
    # 单文件 Lua 是唯一皮肤入口；SVG 仅作预览/设计参考。
    # 清空整个 skins/ 再重建：copy_directory 只覆盖不清理，历史嵌套目录
    # （skins/skins/...）和已删除的旧皮肤会残留，可能被运行时误加载。
    COMMAND ${CMAKE_COMMAND} -E remove_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/skins
    COMMAND ${CMAKE_COMMAND} -E make_directory
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/skins
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/source/UI/skins/cyberpunk-neon
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/skins/cyberpunk-neon
    # Lua 示例皮肤完整复制（<id>.lua + preview）
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/source/UI/skins/minimal-lua
        ${FLUXPLAYER_RUNTIME_OUTPUT_DIR}/resources/skins/minimal-lua
    COMMAND ${CMAKE_COMMAND} -E touch "${FLUXPLAYER_RESOURCE_STAMP}"
    DEPENDS
        ${FLUXPLAYER_SKIN_ASSETS}
        ${FLUXPLAYER_SHADER_ASSETS}
        ${FLUXPLAYER_FONT_ASSETS}
        ${FLUXPLAYER_SOURCE_ASSETS}
        ${FLUXPLAYER_CCTV_NOTICES}
    COMMENT "Copying runtime resources..."
    VERBATIM
)
add_custom_target(FluxPlayerResources DEPENDS "${FLUXPLAYER_RESOURCE_STAMP}")

# 注意方向：FluxPlayer → Resources（不能反向，否则与 TARGET_FILE_DIR 形成循环依赖）。
# POST_BUILD 只负责让首次链接后资源就位；后续皮肤改动由上面的 stamp 依赖单独触发。
add_dependencies(FluxPlayer FluxPlayerResources)

# Windows：构建完成后把 FFmpeg 的 DLL 复制到可执行文件旁边，否则运行时找不到
if(WIN32)
    file(GLOB FFMPEG_DLLS "${FFMPEG_ROOT}/bin/*.dll")
    if(FFMPEG_DLLS)
        set_property(TARGET FluxPlayer APPEND PROPERTY LINK_DEPENDS ${FFMPEG_DLLS})
        add_custom_command(TARGET FluxPlayer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${FFMPEG_DLLS}
                $<TARGET_FILE_DIR:FluxPlayer>
            COMMENT "Copying FFmpeg DLLs..."
        )
    endif()
endif()

# macOS：构建完成后把 FFmpeg 的 dylib 复制到可执行文件旁边（与 Windows 对称）
if(APPLE)
    file(GLOB FFMPEG_DYLIBS CONFIGURE_DEPENDS "${FFMPEG_ROOT}/lib/*.dylib")
    if(FFMPEG_DYLIBS)
        set_property(TARGET FluxPlayer APPEND PROPERTY LINK_DEPENDS ${FFMPEG_DYLIBS})
        add_custom_command(TARGET FluxPlayer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${FFMPEG_DYLIBS}
                $<TARGET_FILE_DIR:FluxPlayer>
            COMMENT "Copying FFmpeg dylibs..."
        )
    endif()
endif()

# Windows + MinGW：把 GCC 和 Whisper OpenMP 运行时拷到 exe 旁边。
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    get_filename_component(_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    set(_MINGW_RUNTIME_DLLS libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll)
    if(TARGET whisper)
        list(APPEND _MINGW_RUNTIME_DLLS libgomp-1.dll)
    endif()
    foreach(_dll IN LISTS _MINGW_RUNTIME_DLLS)
        if(EXISTS "${_MINGW_BIN_DIR}/${_dll}")
            add_custom_command(TARGET FluxPlayer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_MINGW_BIN_DIR}/${_dll}"
                    $<TARGET_FILE_DIR:FluxPlayer>
            )
        endif()
    endforeach()
endif()

# ========================
# 6. 安装规则（用于打包）
# ========================
# 用法：cmake --install <build> --prefix <staging>
#   把 exe、shaders、fonts 装到 <staging>，再用 file(GET_RUNTIME_DEPENDENCIES)
#   按 PE 导入表递归解析 DLL 依赖闭包（FFmpeg + 其 codec 子依赖 + MinGW 运行时），
#   排除 Windows 系统 DLL。两台机器装出来的内容一致，Inno Setup 只需抓 staging。
install(TARGETS FluxPlayer RUNTIME DESTINATION .)
# yt-dlp 可执行文件：发布版必须随程序分发到 exe 同级，
# 否则安装到目标机后 StreamExtractor 找不到 yt-dlp（运行时报「找不到 dlp」）。
# 运行期由 getYtDlpPath() 优先在 exe 同级目录查找。
if(WIN32)
    install(PROGRAMS third_party/yt-dlp/yt-dlp.exe DESTINATION .)
elseif(APPLE)
    install(PROGRAMS third_party/yt-dlp/yt-dlp_macos DESTINATION .)
endif()


install(DIRECTORY third_party/cctv_h5e/ DESTINATION licenses/cctv_h5e)
install(DIRECTORY assets/shaders/ DESTINATION shaders)
install(DIRECTORY assets/fonts/   DESTINATION fonts)
# source/ 安装策略：仅安装运行时必需文件，不安装整个 UI/ 设计目录。
# pic2.png 是纯音频封面兜底图，Player 通过 Config::getResourcePath("pic2.png")
# 加载（Win/Linux 解析为 <exe>/resources/），故装到 resources/ 而非 source/
install(FILES source/pic2.png DESTINATION resources)
# video_01.mp4 是启动真实解码测速样片，HardwareInfo 通过
# Config::getResourcePath("video/video_01.mp4") 查找。
install(FILES source/video/video_01.mp4 DESTINATION resources/video)
# 离线超分按资源路径动态加载；模型和许可不能只留在开发期 source 副本中。
# 仅内置通用轻量 general-x4v3；清理增量 staging 的旧模型，不触碰源码。
install(CODE [[
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/resources/models/realesrgan")
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/source/models/realesrgan")
]])
# 其他模型由用户按兼容契约自行选择。
install(FILES
    source/models/realesrgan/realesr-general-x4v3.onnx
    source/models/realesrgan/README.md
    source/models/realesrgan/LICENSE
    DESTINATION resources/models/realesrgan)
install(DIRECTORY source/onnxruntime/ DESTINATION resources/onnxruntime)
install(CODE [[
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/resources/models/whisper")
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/source/models/whisper")
]])
install(FILES source/models/whisper/ggml-small-q3_k.bin source/models/whisper/README.md
    DESTINATION resources/models/whisper)
# 安装阶段同步把单文件 Lua 皮肤包放到 resources/skins。
install(DIRECTORY source/UI/skins/cyberpunk-neon/
    DESTINATION resources/skins/cyberpunk-neon)
install(DIRECTORY source/UI/skins/minimal-lua/
    DESTINATION resources/skins/minimal-lua
    PATTERN "mockup_*" EXCLUDE)



if(WIN32)
    get_filename_component(_MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    install(CODE "
        # CMake 4.4+ 在分析 Windows PE 依赖前会规范化路径分隔符。
        # 显式启用新策略，避免为每个 System32 DLL 重复输出 CMP0207 警告；
        # 下面的排除正则不依赖斜杠方向，规范化不会改变依赖筛选结果。
        if(POLICY CMP0207)
            cmake_policy(SET CMP0207 NEW)
        endif()
        file(GET_RUNTIME_DEPENDENCIES
            # Analyze the complete POST_BUILD DLL directory. A partially populated
            # staging directory can resolve avfilter from the source tree and
            # avcodec from staging, producing false conflicting-dependency paths.
            EXECUTABLES \"$<TARGET_FILE:FluxPlayer>\"
            RESOLVED_DEPENDENCIES_VAR   _r_deps
            UNRESOLVED_DEPENDENCIES_VAR _u_deps
            DIRECTORIES
                \"${FFMPEG_ROOT}/bin\"
                \"${_MINGW_BIN_DIR}\"
            PRE_EXCLUDE_REGEXES
                \"api-ms-.*\"
                \"ext-ms-.*\"
            POST_EXCLUDE_REGEXES
                \".*[Ss]ystem32.*\"
                \".*SysWOW64.*\"
        )
        if(_u_deps)
            message(FATAL_ERROR \"Unresolved runtime dependencies: \${_u_deps}\")
        endif()
        set(_runtime_dll_names)
        foreach(_dep \${_r_deps})
            get_filename_component(_dep_name \"\${_dep}\" NAME)
            list(APPEND _runtime_dll_names \"\${_dep_name}\")
            set(_dep_dst \"\${CMAKE_INSTALL_PREFIX}/\${_dep_name}\")
            # 找原始源文件（跳过 build/ 中转，避免 POST_BUILD copy 刷新时间戳导致误判）
            set(_dep_src \"\${_dep}\")
            foreach(_src_dir \"${FFMPEG_ROOT}/bin\" \"${_MINGW_BIN_DIR}\")
                if(EXISTS \"\${_src_dir}/\${_dep_name}\")
                    set(_dep_src \"\${_src_dir}/\${_dep_name}\")
                    break()
                endif()
            endforeach()
            if(NOT EXISTS \"\${_dep_dst}\" OR \"\${_dep_src}\" IS_NEWER_THAN \"\${_dep_dst}\")
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}\" TYPE SHARED_LIBRARY FILES \"\${_dep_src}\")
            endif()
        endforeach()
        list(REMOVE_DUPLICATES _runtime_dll_names)
        file(WRITE \"\${CMAKE_INSTALL_PREFIX}/runtime-dlls.txt\" \"\${_runtime_dll_names}\")
    ")
endif()

if(EXISTS "${YTDLP_BUNDLED_PATH}")
    add_custom_command(TARGET FluxPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${YTDLP_BUNDLED_PATH}" $<TARGET_FILE_DIR:FluxPlayer>
        VERBATIM)
endif()
