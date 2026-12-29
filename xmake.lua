-- xmake.lua — FluxPlayer 构建配置
-- xmake 是一个基于 Lua 的跨平台构建工具，语法比 CMake 更简洁

-- 启用 debug/release 两种构建模式（通过 xmake f -m debug/release 切换）
add_rules("mode.debug", "mode.release")

-- ===== 版本号（需与 CMakeLists.txt 的 project VERSION 保持同步） =====
local version = "1.0.1"

-- 项目基本信息
set_project("FluxPlayer")
set_version(version)
set_languages("cxx17")  -- 要求 C++17 标准

if is_plat("windows", "mingw") then 
    add_requires("libcurl", {configs = {shared = false}})
end 

-- 配置阶段第一次加载 xmake.lua 时目标平台可能尚未写入缓存，因此这里按稳定的
-- Windows 主机条件设置默认 buildir，确保首次执行 xmake f/xmake 就使用 build/windows。
-- 用户仍可通过 xmake f -o <目录> 临时覆盖该默认值。
if is_host("windows") then
    set_config("buildir", "build/windows")
end

-- Windows MinGW 环境下，确保所有 target 使用正确的工具链
if is_plat("windows") then
    set_toolchains("mingw")
    -- xmake 2.9.x 的编译缓存会生成 __cpp_*.cpp 预处理文件，并在编译结束后
    -- 立即删除。Windows 上文件被短暂占用时，缓存模块的 os.rm() 会直接让
    -- 构建失败。关闭该缓存路径，直接编译源文件；对象文件的增量构建仍保留。
    -- 项目 policy 优先于已有 .xmake 配置中的 ccache=true，旧工作区也能生效。
    set_policy("build.ccache", false)
end

-- ========================
-- 可选编译选项
-- ========================
-- 定义一个名为 tcp_log 的开关，默认关闭
-- 开启方式：xmake f --tcp_log=y
-- 开启后可用 nc <ip> <port> 远程查看实时日志
option("tcp_log")
    set_default(false)
    set_showmenu(true)
    set_description("Enable TCP log server for remote log viewing")
option_end()

-- ========================
-- FFmpeg 路径配置
-- ========================
-- 根据当前编译平台自动选择 FFmpeg 的安装路径
local ffmpeg_root = ""
if is_plat("windows") then
    ffmpeg_root = "third_party/ffmpeg/windows-x64" -- Windows x64 预编译版本
elseif is_plat("macosx") then
    ffmpeg_root = "third_party/ffmpeg/macos-arm64" -- macOS arm64 预编译版本
else
    ffmpeg_root = "/usr/local"                  -- Linux：系统默认安装路径
end

-- ========================
-- 1. GLFW（窗口和 OpenGL 上下文管理）
-- ========================
target("glfw_local")
    set_kind("static")          -- 编译为静态库 .a/.lib
    set_group("third_party")    -- IDE 中归类到 third_party 分组
    set_warnings("none")        -- 禁用第三方库的编译警告

    -- {public = true} 表示头文件路径会传递给所有依赖此库的目标
    add_includedirs("third_party/glfw-3.3.8/include", {public = true})

    if is_plat("macosx") then
        -- macOS 使用 Cocoa 后端，需要编译 .m（Objective-C）文件
        -- {mflags = "-fno-objc-arc"} 禁用 ARC，GLFW 自己管理内存
        add_files("third_party/glfw-3.3.8/src/*.m", {mflags = "-fno-objc-arc"})
        add_files("third_party/glfw-3.3.8/src/*.c")

        -- 排除其他平台的源文件（macOS 用通配符添加了所有 .c，需要手动排除）
        remove_files("third_party/glfw-3.3.8/src/win32_*.c")
        remove_files("third_party/glfw-3.3.8/src/wgl_*.c")
        remove_files("third_party/glfw-3.3.8/src/wl_*.c")
        remove_files("third_party/glfw-3.3.8/src/x11_*.c")
        remove_files("third_party/glfw-3.3.8/src/posix_time.c")
        remove_files("third_party/glfw-3.3.8/src/null_*.c")
        remove_files("third_party/glfw-3.3.8/src/linux_*.c")
        remove_files("third_party/glfw-3.3.8/src/xkb_*.c")
        remove_files("third_party/glfw-3.3.8/src/glx_*.c")

        add_mxflags("-fno-objc-arc")  -- 对所有 .m 文件禁用 ARC
        add_frameworks("Cocoa", "CoreVideo", "IOKit")
        add_defines("_GLFW_COCOA")    -- 告诉 GLFW 使用 Cocoa 后端

    elseif is_plat("windows") then
        -- Windows 使用 Win32 后端，显式列出所需文件
        add_files("third_party/glfw-3.3.8/src/win32_*.c")
        add_files(
            "third_party/glfw-3.3.8/src/context.c",
            "third_party/glfw-3.3.8/src/init.c",
            "third_party/glfw-3.3.8/src/input.c",
            "third_party/glfw-3.3.8/src/monitor.c",
            "third_party/glfw-3.3.8/src/vulkan.c",
            "third_party/glfw-3.3.8/src/window.c",
            "third_party/glfw-3.3.8/src/egl_context.c",
            "third_party/glfw-3.3.8/src/osmesa_context.c",
            "third_party/glfw-3.3.8/src/wgl_context.c"
        )
        add_defines("_GLFW_WIN32")
        add_syslinks("gdi32", "shell32")

    elseif is_plat("linux") then
        -- Linux 使用 X11 后端
        add_files("third_party/glfw-3.3.8/src/x11_*.c")
        add_files(
            "third_party/glfw-3.3.8/src/context.c",
            "third_party/glfw-3.3.8/src/init.c",
            "third_party/glfw-3.3.8/src/input.c",
            "third_party/glfw-3.3.8/src/monitor.c",
            "third_party/glfw-3.3.8/src/vulkan.c",
            "third_party/glfw-3.3.8/src/window.c",
            "third_party/glfw-3.3.8/src/posix_time.c",
            "third_party/glfw-3.3.8/src/posix_thread.c",
            "third_party/glfw-3.3.8/src/xkb_unicode.c",
            "third_party/glfw-3.3.8/src/glx_context.c",
            "third_party/glfw-3.3.8/src/egl_context.c",
            "third_party/glfw-3.3.8/src/osmesa_context.c",
            "third_party/glfw-3.3.8/src/linux_joystick.c"
        )
        add_defines("_GLFW_X11")
        add_syslinks("X11", "Xrandr", "Xinerama", "Xcursor", "pthread", "dl")
    end

-- ========================
-- 2. GLAD（OpenGL 函数加载器）
-- ========================
target("glad_local")
    set_kind("static")
    set_group("third_party")

    add_includedirs("third_party/glad/include", {public = true})
    add_files("third_party/glad/src/glad.c")

-- ========================
-- 3. tinyfiledialogs（系统文件对话框）
-- ========================
-- 纯 C 文件，单独编译为静态库，避免与 C++ 预编译头（PCH）冲突
-- （PCH 包含 C++ 头文件，C 文件无法使用同一份 PCH）
target("tinyfiledialogs_local")
    set_kind("static")
    set_group("third_party")

    add_includedirs("third_party/tinyfiledialogs", {public = true})
    add_files("third_party/tinyfiledialogs/tinyfiledialogs.c")

-- ========================
-- 4. ImGui（即时模式 GUI 库）
-- ========================
target("imgui_local")
    set_kind("static")
    set_group("third_party")
    set_warnings("none")

    add_includedirs("third_party/imgui", {public = true})
    add_includedirs("third_party/imgui/backends", {public = true})

    -- ImGui 核心文件
    add_files("third_party/imgui/imgui.cpp")
    add_files("third_party/imgui/imgui_demo.cpp")   -- 演示窗口，debug 时可查看所有控件
    add_files("third_party/imgui/imgui_draw.cpp")
    add_files("third_party/imgui/imgui_tables.cpp")
    add_files("third_party/imgui/imgui_widgets.cpp")

    -- ImGui 后端（GLFW 负责输入，OpenGL3 负责渲染）
    add_files("third_party/imgui/backends/imgui_impl_glfw.cpp")
    add_files("third_party/imgui/backends/imgui_impl_opengl3.cpp")

    -- 与 CMake PUBLIC 依赖一致，向使用 ImGui 的目标传递 GLFW/GLAD 头文件和链接库。
    add_deps("glfw_local", "glad_local", {public = true})

-- ========================
-- 5. FluxPlayer 主程序
-- ========================
target("lua_local")
    set_kind("static")
    add_files("third_party/lua/src/*.c")
    add_includedirs("third_party/lua/src", {public = true})
    if is_plat("windows") then
        add_defines("LUA_USE_WINDOWS")
    elseif is_plat("macosx") then
        add_defines("LUA_USE_MACOSX")
    else
        add_defines("LUA_USE_LINUX")
        add_syslinks("m", "dl")
    end
    set_warnings("none")

-- 皮肤资源（Lua/SVG/JSON）不是编译输入，但要登记为目标输入文件：
-- 否则改皮肤后 xmake 认为目标无需重建，after_build 不执行，运行目录里仍是旧皮肤。
-- xmake 默认不识别这些扩展名，需先用 rule 声明，否则报 "unknown source file"。
rule("flux.skin.asset")
    set_extensions(".lua", ".svg", ".json")
    on_build_file(function (target, sourcefile) end)

-- 离线 ORT 仅作为运行资源复制，不能使基础播放器产生强链接依赖。
rule("flux.ort.asset")
    set_extensions(".dylib")
    on_build_file(function (target, sourcefile) end)

local function player_target(name, entry, probe_define)
target(name)
    if is_plat("windows", "mingw") then
        add_packages("libcurl")
    elseif is_plat("macosx", "linux") then
        add_syslinks("curl")
    end
    set_kind("binary")  -- 编译为可执行文件
    if entry then
        set_default(false)
        add_defines(probe_define)
        add_includedirs("tests/integration")
        -- 共用主目标的资源部署，避免多个 after_build 同时重建同一目录。
        add_deps("FluxPlayer", {inherit = false})
        add_files(entry, {unity_ignored = true})
    end
    add_cxxflags("/utf-8", {tools = {"cl", "clang_cl"}})

    -- CMake 和 xmake 共用最终运行目录。后执行的构建可以覆盖 FluxPlayer.exe，
    -- 但两者的对象文件与缓存分别留在 build/cmake、build/windows，不会互相污染。
    set_targetdir("build/bin")
    set_rundir("build/bin")

    -- src/*.cpp 匹配根目录下的 main.cpp
    -- src/**/*.cpp 匹配所有子目录下的 .cpp 文件
    add_files("src/*.cpp")
    add_files("src/**/*.cpp")
    if entry then
        add_files("src/main.cpp", {defines = "main=fluxplayer_app_main", unity_ignored = true})
    end

    -- 皮肤资源登记为规则输入：内容变化触发重建，从而带动 after_build 复制。
    add_files("source/UI/skins/**/*.lua", {rule = "flux.skin.asset"})
    add_files("source/UI/skins/**/*.svg", {rule = "flux.skin.asset"})
    if not entry then
        add_files("assets/shaders/**", "assets/fonts/**", "third_party/cctv_h5e/**", {rule = "flux.skin.asset"})
    end
    if is_plat("macosx") then
        add_files("source/onnxruntime/**/*.dylib", {rule = "flux.ort.asset"})
        -- Match Windows: library-only changes must also redeploy the runtime.
        add_files(path.join(ffmpeg_root, "lib/*.dylib"), {rule = "flux.ort.asset"})
    elseif is_plat("windows") then
        add_files("source/onnxruntime/windows-x64/*.dll", {rule = "flux.ort.asset"})
        -- Updating a bundled FFmpeg DLL must trigger runtime deployment even
        -- when none of the player's C++ files need recompiling.
        add_files(path.join(ffmpeg_root, "bin/*.dll"), {rule = "flux.ort.asset"})
    end

    -- 平台相关 WebLogin 源文件：macOS 用 WKWebView (.mm)，Windows 用 WebView2 (.cpp)。
    -- Linux 仍需保留 WebLogin_win.cpp：未定义 FLUXPLAYER_HAVE_WEBVIEW2 时，该文件会
    -- 编译出 Unsupported 占位实现，与 CMake 的源文件选择保持一致，避免 Linux 链接缺符号。
    if is_plat("macosx") then
        -- Objective-C++ 源文件，禁用 ARC 与项目内其他原生代码风格一致
        add_files("src/utils/WebLogin_mac.mm", {mxxflags = "-fno-objc-arc"})
        add_files("src/utils/BrowserRefresh_mac.mm", {mxxflags = "-fno-objc-arc", unity_ignored = true})
        -- macOS 已有原生实现，不能再编译 WebLogin_win.cpp 中的占位实现，否则符号重复。
        remove_files("src/utils/WebLogin_win.cpp")
    end

    -- GLFW/GLAD 仅通过 imgui_local 传递，依赖图保证先链接使用者再链接提供符号的静态库。
    add_deps("imgui_local", "tinyfiledialogs_local", "lua_local")

    -- 传递版本号宏到代码（引用开头定义的 version 变量）
    add_defines("FLUXPLAYER_VERSION=\"" .. version .. "\"")

    -- 预编译头（PCH）：把常用的 STL 头和 Logger.h 预先编译好，
    -- 后续每个 .cpp 直接复用，避免重复解析，显著加快编译速度
    if not is_plat("windows") then
        set_pcxxheader("include/FluxPlayer/pch.h")
    end

    -- Unity Build：把多个 .cpp 合并成一个大文件一起编译，
    -- 减少重复解析头文件的开销，batchsize=8 表示每组合并 8 个文件
    -- OpenGL 相关文件排除在外，因为 glad 和系统 GL 头不能在同一编译单元中重复包含
    add_rules("c++.unity_build", {batchsize = 8})
    add_files("src/core/DecodeWorker.cpp", {unity_ignored = true})
    add_files("src/ui/Controller.cpp", {unity_ignored = true})
    add_files("src/subtitle/DanmakuLoader.cpp", {unity_ignored = true})
    add_files("src/ui/PlaybackHost.cpp", {unity_ignored = true})
    add_files("src/ui/PlaybackMetrics.cpp", "src/ui/MediaEngines.cpp", {unity_ignored = true})
    add_files("src/renderer/GLRenderer.cpp", {unity_ignored = true})
    -- 硬件帧互操作同时包含 glad 与平台原生图形头（D3D11/CGL/IOSurface），
    -- 必须独立编译，避免 Unity Build 与其他源文件共享宏和系统 GL 声明。
    -- 这条规则同时覆盖 Windows 与 macOS，保证两套零拷贝后端的构建行为一致。
    add_files("src/renderer/HardwareFrameInterop.cpp", {unity_ignored = true})
    add_files("src/renderer/Shader.cpp", {unity_ignored = true})
    -- 渲染管线新增文件同样不参与 unity 合并：它们的匿名命名空间里各有小工具函数，
    -- 与下方的界面文件合并后容易出现同名常量冲突，单独编译更稳定。
    add_files("src/renderer/DisplayGeometry.cpp", {unity_ignored = true})
    add_files("src/renderer/PictureSettings.cpp", {unity_ignored = true})
    add_files("src/renderer/RenderTarget.cpp", {unity_ignored = true})
    add_files("src/renderer/VideoPipeline.cpp", {unity_ignored = true})
    add_files("src/ui/Window.cpp", {unity_ignored = true})
    add_files("src/ui/HomeScreen.cpp", {unity_ignored = true})
    -- MergeScreen 同样 include <glad/glad.h> + GLFW + ImGui，需单独编译
    add_files("src/ui/MergeScreen.cpp", {unity_ignored = true})
    -- GLFW in another source can include system OpenGL before this source includes GLAD.
    add_files("src/ui/SuperResolutionScreen.cpp", {unity_ignored = true})
    -- UiContext 与 OpeningScreen 直接 include <glad/glad.h> + GLFW，跟 Controller 等其他 GL TU 不能合并
    add_files("src/ui/UiContext.cpp", {unity_ignored = true})
    add_files("src/ui/OpeningScreen.cpp", {unity_ignored = true})
    -- Lua runtime 与 backend 边界独立编译，避免 Unity TU 中的 Lua C 宏和 ImGui 头互相污染
    add_files("src/ui/LuaSkinRuntime.cpp", {unity_ignored = true})
    add_files("src/ui/LuaSkinLoader.cpp", {unity_ignored = true})
    add_files("src/ui/FluxUI/*.cpp", {unity_ignored = true})
    -- SkinManager coordinates threads and runtime lifetime; compile it separately for isolation.
    add_files("src/ui/SkinManager.cpp", {unity_ignored = true})
    -- WebView2 头依赖大量 Windows COM 宏，与其他 .cpp 合并会触发宏冲突
    if is_plat("windows") then
        add_files("src/utils/WebLogin_win.cpp", {unity_ignored = true})
        -- 单独编译，确保 winsock2.h 先于其他源文件引入的 windows.h。
        add_files("src/utils/BrowserPreviewService.cpp", {unity_ignored = true})
        -- 避免 ONNX Runtime 与其他编译单元的 Windows SAL 头重复定义 _Check_return_。
        add_files("src/utils/RealESRGAN.cpp", {unity_ignored = true})
        -- 资源脚本：把 source/pic.ico 嵌入 exe，让资源管理器/任务栏/快捷方式都显示图标
        -- （缺此步快捷方式图标为空白）。windres 默认在 .rc 所在目录搜索 pic.ico。
        if not entry then add_files("source/app.rc") end
    end

    -- 项目头文件搜索路径
    add_includedirs("include")              -- 项目自身头文件
    add_includedirs("third_party/glm")      -- GLM 数学库（仅头文件）
    add_includedirs("third_party")          -- 项目内其他模块使用的仅头文件第三方库根目录

    -- FFmpeg：添加头文件路径、库搜索路径，然后链接各模块
    add_includedirs(ffmpeg_root .. "/include")
    add_linkdirs(ffmpeg_root .. "/lib")
    add_links("avformat", "avfilter", "avcodec", "avutil", "swscale", "swresample")
    if is_plat("windows") or os.isfile(ffmpeg_root .. "/lib/libavfilter.dylib") then
        add_defines("FLUXPLAYER_HAVE_SR_COLOR_FILTERS")
    end

    -- 平台相关的系统库
    if is_plat("macosx") then
        -- add_frameworks：链接 macOS 系统框架（等价于 -framework xxx）
        -- WebKit：WKWebView 内置登录窗口
        -- VideoToolbox 输出 IOSurface-backed CVPixelBuffer；IOSurface 与 OpenGL
        -- framework 共同提供不经过 CPU plane 的 CGLTexImageIOSurface2D 映射。
        add_frameworks("OpenGL", "Cocoa", "CoreVideo", "VideoToolbox", "CoreMedia",
                       "IOSurface", "IOKit", "CoreFoundation", "AudioToolbox", "WebKit")
        -- 设置 rpath，让可执行文件在构建目录和安装后都能找到 dylib
        add_rpathdirs("@executable_path")
    elseif is_plat("windows") then
        -- add_syslinks：链接系统库（等价于 -l xxx 或 xxx.lib）
        -- uuid：MinGW 下 IID_IUnknown 等 COM IID 常量定义在 libuuid.a 中，
        -- WebView2 回调对象 QueryInterface 用到 IID_IUnknown 必须链上
        -- shell32 对应 Config 中的 SHGetFolderPath；uuid 提供 IID_IUnknown 等 COM IID。
        -- 两个库均在 CMake 主目标中显式链接，避免依赖第三方 target 的传递链接顺序。
        add_syslinks("opengl32", "gdi32", "winmm", "ole32", "comdlg32",
                     "d3d11", "d3dcompiler", "dxgi", "shell32", "uuid", "advapi32", "ws2_32", "iphlpapi", "psapi", "pdh")

        -- CMake 在 Windows 使用 add_executable(... WIN32)，MinGW 会传入 -mwindows。
        -- xmake 也显式使用 GUI 子系统，避免双击 xmake 产物时额外弹出控制台窗口。
        if not entry then
            add_ldflags("-mwindows", {tools = {"gxx", "clangxx"}, force = true})
            add_ldflags("/SUBSYSTEM:WINDOWS", "/ENTRY:mainCRTStartup", {tools = {"link", "lld_link"}, force = true})
        end

        -- WebView2 SDK 检测：third_party/webview2/include/WebView2.h 存在时启用内置登录
        -- 不需要 .lib：运行时通过 LoadLibraryW 动态加载 WebView2Loader.dll；
        -- 该 DLL 来自 Microsoft.Web.WebView2 NuGet 包，不随 Runtime 分发，
        -- 由 after_build 阶段从 third_party/webview2/runtimes/win-x64/ 拷到 exe 旁
        local webview2_header = path.join(os.projectdir(), "third_party/webview2/include/WebView2.h")
        if os.isfile(webview2_header) then
            print("WebView2 SDK header 已检测到: " .. webview2_header)
            add_defines("FLUXPLAYER_HAVE_WEBVIEW2")
            add_includedirs(path.join(os.projectdir(), "third_party/webview2/include"))
        else
            print("WebView2 SDK header 未检测到（third_party/webview2/include/WebView2.h 缺失），"
                  .. "内置登录窗口将编译为占位实现，运行时返回 Unsupported")
        end
    elseif is_plat("linux") then
        add_syslinks("GL", "X11", "pthread", "dl", "asound")  -- asound = ALSA 音频
    end

    -- Debug 模式：保留调试符号，关闭优化，定义 DEBUG 宏
    -- Release 模式：最高优化，去除符号表（减小文件体积）
    if is_mode("debug") then
        add_defines("DEBUG")
        set_symbols("debug")
        set_optimize("none")
    else
        set_optimize("fastest")
        set_strip("all")
    end

    -- TCP 日志开关（通过 xmake f --tcp_log=y 开启）
    if get_config("tcp_log") then
        add_defines("ENABLE_TCP_LOG")
    end

    -- 主程序和独立探针均使用同一套目录版，不依赖 CMake 或系统 Python。
    if is_plat("macosx", "windows") then
        before_build(function (target)
            local platform = target:is_plat("macosx") and "macos" or "windows-x64"
            local src = path.join(os.projectdir(), "third_party/yt-dlp", platform)
            local dst = path.join(target:targetdir(), "yt-dlp-runtime")
            for _, file in ipairs(os.files(path.join(src, "**"))) do
                local out = path.join(dst, path.relative(file, src))
                if not os.isfile(out) or hash.md5(file) ~= hash.md5(out) then
                    os.mkdir(path.directory(out))
                    os.cp(file, out)
                end
            end
        end)
    end

    -- 构建完成后自动执行的脚本
    if entry then return end
    after_build(function (target)
        -- 增量复制辅助函数：源文件与目标 hash 相同则跳过
        local function cp_if_changed(src, dst_dir)
            local dst = path.join(dst_dir, path.filename(src))
            if not os.isfile(dst) or hash.md5(src) ~= hash.md5(dst) then
                os.cp(src, dst_dir)
            end
        end

        -- 与 CMake copy_directory 一致，增量构建不能生成 shaders/shaders 或 fonts/fonts。
        local function copy_tree(src, dst)
            for _, file in ipairs(os.files(path.join(src, "**"))) do
                local dir = path.directory(path.join(target:targetdir(), dst, path.relative(file, src)))
                os.mkdir(dir)
                cp_if_changed(file, dir)
            end
        end
        copy_tree("assets/shaders", "shaders")
        copy_tree("assets/fonts", "fonts")
        copy_tree("third_party/cctv_h5e", "licenses/cctv_h5e")
        -- source/ 全拷贝（开发期依赖，含字幕测试、封面兜底图）
        -- 先删目标再拷：os.cp 在目标已存在时会把 source 嵌成 source/source，
        -- 且增量拷贝不会清除已删除的旧皮肤，导致加载到过期文件。
        local source_dst = path.join(target:targetdir(), "source")
        os.tryrm(source_dst)
        os.cp("source", source_dst)
        -- 发布运行时按 Config::getResourcePath() 从 resources/ 读取纯音频兜底封面。
        -- CMake install 使用相同布局；保留上面的 source/ 仅用于开发期资源热加载。
        local resources_dir = path.join(target:targetdir(), "resources")
        os.mkdir(resources_dir)
        cp_if_changed("source/pic2.png", resources_dir)
        -- 模型采用明确白名单；清理两个部署目录，避免增量构建残留旧模型。
        for _, base in ipairs({source_dst, resources_dir}) do
            local model_dir = path.join(base, "models/realesrgan")
            os.tryrm(model_dir)
            os.mkdir(model_dir)
            for _, name in ipairs({"realesr-general-x4v3.onnx", "LICENSE", "README.md"}) do
                cp_if_changed(path.join("source/models/realesrgan", name), model_dir)
            end
        end
        -- 与 CMake 安装布局一致，逐文件增量部署运行库及许可。
        for _, resource in ipairs({"onnxruntime"}) do
            local src_dir = path.join("source", resource)
            for _, file in ipairs(os.files(path.join(src_dir, "**"))) do
                local relative = path.relative(file, src_dir)
                local dst_dir = path.directory(path.join(resources_dir, resource, relative))
                os.mkdir(dst_dir)
                cp_if_changed(file, dst_dir)
            end
        end
        -- 单文件 Lua 皮肤包内置回退；SVG 资源原样保留。
        -- 清掉整个 skins/ 再重建：避免历史嵌套目录（skins/skins/...）和已删皮肤的残留。
        os.tryrm(path.join(resources_dir, "skins"))
        local skin_dst = path.join(target:targetdir(), "resources/skins/cyberpunk-neon")
        os.cp("source/UI/skins/cyberpunk-neon", skin_dst)
        local lua_skin_dst = path.join(target:targetdir(), "resources/skins/minimal-lua")
        os.cp("source/UI/skins/minimal-lua", lua_skin_dst)
        if is_plat("windows") then
            -- Windows：把 FFmpeg 的 DLL 增量复制到可执行文件旁边，否则运行时找不到
            local ffmpeg_bin = path.join(os.projectdir(), ffmpeg_root, "bin")
            if os.isdir(ffmpeg_bin) then
                for _, dll in ipairs(os.files(path.join(ffmpeg_bin, "*.dll"))) do
                    cp_if_changed(dll, target:targetdir())
                end
            end
            -- WebView2Loader.dll：来自 Microsoft.Web.WebView2 NuGet 包的 redistributable，
            -- 不随 WebView2 Runtime 分发，必须自带在 exe 旁边
            local webview2_loader = path.join(os.projectdir(),
                "third_party", "webview2", "runtimes", "win-x64", "WebView2Loader.dll")
            if os.isfile(webview2_loader) then
                cp_if_changed(webview2_loader, target:targetdir())
            end
            -- MinGW 运行时 DLL：从编译器同目录拷贝，方便直接从 build/bin 启动调试
            -- （与 CMakeLists.txt 的 POST_BUILD 逻辑保持一致）
            local mingw_dlls = {"libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll"}
            local mingw_bin = path.directory(target:tool("cxx"))
            for _, dll in ipairs(mingw_dlls) do
                local src = path.join(mingw_bin, dll)
                if os.isfile(src) then
                    cp_if_changed(src, target:targetdir())
                end
            end
        elseif is_plat("macosx") then
            -- macOS：把 FFmpeg 的 dylib 复制到可执行文件旁边（与 Windows 对称）
            local ffmpeg_lib = path.join(os.projectdir(), ffmpeg_root, "lib")
            if os.isdir(ffmpeg_lib) then
                os.cp(path.join(ffmpeg_lib, "*.dylib"), target:targetdir())
            end

        end
    end)

    -- 加载时打印提示信息
    on_load(function (target)
        print("FluxPlayer - FFmpeg + OpenGL 跨平台播放器")
        print("使用 'xmake' 编译")
        print("使用 'xmake run' 运行程序")
    end)
end

player_target("FluxPlayer")
player_target("FluxPlayerProbe", "tests/integration/ProbeMain.cpp", "FLUX_SEEK_PROBE")
player_target("FluxPlayerRecordProbe", "tests/integration/RecordProbe.cpp", "FLUX_RECORD_PROBE")

-- ========================
-- 核心规则回归测试（与 CMake 的 FluxPlayerCoreTests 对应）
-- ========================
-- 只链接不依赖窗口/GL/音频设备的核心源文件；不属于默认构建目标，
-- 需要显式执行 `xmake build FluxPlayerCoreTests && xmake run FluxPlayerCoreTests`。
target("FluxPlayerCore")
    set_kind("static")
    set_default(false)
    add_files("src/audio/AudioTempo.cpp")
    add_files("src/core/SeekCoordinator.cpp")
    add_files("src/core/CommandQueue.cpp")
    add_files("src/ui/PlaybackShortcuts.cpp")
    add_files("src/core/VideoScheduler.cpp")
    add_files("src/recorder/WriteLatencyStats.cpp")
    add_files("src/core/FrameQueue.cpp")
    add_files("src/core/PacketQueue.cpp")
    add_files("src/core/AVSync.cpp")
    add_files("src/core/PTSNormalizer.cpp")
    add_files("src/decoder/VideoDecoder.cpp")
    add_files("src/decoder/Frame.cpp")
    add_files("src/utils/Logger.cpp")
    add_files("src/utils/Config.cpp")
    add_files("src/utils/AtomicFile.cpp")
    add_files("src/renderer/DisplayGeometry.cpp")
    add_files("src/renderer/PictureSettings.cpp")
    add_includedirs("include", ffmpeg_root .. "/include", {public = true})
    add_linkdirs(ffmpeg_root .. "/lib", {public = true})
    add_links("avfilter", "avcodec", "avutil", "swresample", "swscale", {public = true})
    if is_plat("windows") then
        add_syslinks("shell32", "advapi32", {public = true})
    end
    add_cxxflags("/utf-8", {tools = {"cl", "clang_cl"}})

target("FluxPlayerCoreTests")
    set_kind("binary")
    set_default(false)
    set_targetdir("build/bin")
    set_rundir("build/bin")
    add_deps("FluxPlayerCore")
    add_deps("FluxPlayer", {inherit = false})
    add_files("src/core/MediaInfo.cpp")
    add_files("tests/core/*.cpp", "src/utils/H264NalTransformer.cpp", "src/utils/HlsStreamResolver.cpp")
    add_files("src/decoder/TrackSelection.cpp", "src/subtitle/SubtitleDecoder.cpp", "src/subtitle/ExternalSubtitle.cpp", "src/subtitle/Danmaku.cpp")
    add_files("src/utils/BrowserCapture.cpp", "src/utils/WebPlaybackDataParser.cpp", "src/utils/BrowserPreviewDecode.cpp")
    add_files("src/utils/HistoryThumbnail.cpp", "src/utils/HistoryStore.cpp")
    add_includedirs("third_party")
    add_links("avformat")
    add_cxxflags("/utf-8", {tools = {"cl", "clang_cl"}})
    if is_plat("macosx") then
        add_rpathdirs("@executable_path")
    end
