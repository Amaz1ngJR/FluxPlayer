#include "FluxPlayer/utils/StreamUtils.h"
#include "FluxPlayer/ui/SuperResolutionScreen.h"
#include "FluxPlayer/ui/FluxUI/ImGuiBackend.h"
#include "FluxPlayer/ui/SkinManager.h"
#include "FluxPlayer/ui/UiContext.h"
#include "FluxPlayer/ui/UiLanguage.h"
#include "FluxPlayer/ui/Window.h"
#include "FluxPlayer/utils/Config.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/VideoSuperResolutionExporter.h"
#include "FluxPlayer/ui/PlaybackMetrics.h"
#include <deque>
#include <optional>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <tinyfiledialogs.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <filesystem>
#include <future>
#include <iomanip>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif
extern "C" {
#include <libavutil/display.h>
#include <libavformat/avformat.h>
}

namespace FluxPlayer {
namespace {
using Rows = std::vector<std::unordered_map<std::string, std::string>>;
using Clock = std::chrono::steady_clock;
constexpr int kMaxDimension = 8192;
constexpr int64_t kMaxPixels = 7680LL * 4320;
std::string dimensions(int64_t w, int64_t h) {
    return w > 0 && h > 0 ? std::to_string(w) + " × " + std::to_string(h) : "—";
}
/// 探测结果仅由 future 交还 UI 线程，不共享 FFmpeg 对象。
struct SourceInfo {
    int width = 0, height = 0;
    double sar = 1, seconds = 0, rate = 0;
    uintmax_t bytes = 0;
    int64_t frameCount = 0;
    std::string codec, audioCodec;
    std::string duration = "—", fps = "—", audio = "—", geometry = "", error;
};
SourceInfo probeSource(const std::string& path, const std::shared_ptr<std::atomic<bool>>& cancel) {
    SourceInfo info;
    AVFormatContext* raw = avformat_alloc_context();
    if (!raw) { info.error = "Cannot allocate media probe context"; return info; }
    struct Interrupt { std::atomic<bool>* cancel; Clock::time_point deadline; } interrupt{
        cancel.get(), Clock::now() + std::chrono::seconds(15)};
    raw->interrupt_callback = {[](void* opaque) {
        auto* state = static_cast<Interrupt*>(opaque);
        return state->cancel->load() || Clock::now() > state->deadline ? 1 : 0;
    }, &interrupt};
    AVDictionary* options = nullptr;
    // 只探测普通媒体容器，避免本地播放清单间接引用网络或其他文件。
    av_dict_set(&options, "protocol_whitelist", "file", 0);
    av_dict_set(&options, "format_whitelist", "mov,matroska,webm,avi,mpegts,mpeg,flv,asf,ogg", 0);
    const int opened = avformat_open_input(&raw, path.c_str(), nullptr, &options);
    av_dict_free(&options);
    auto context = std::unique_ptr<AVFormatContext, void(*)(AVFormatContext*)>(raw,
        [](AVFormatContext* p) { avformat_close_input(&p); });
    if (opened < 0 || avformat_find_stream_info(raw, nullptr) < 0) {
        info.error = "Video probe failed or timed out"; return info;
    }
    AVStream* video = nullptr;
    int audioCount = 0;
    AVStream* audio = nullptr;
    for (unsigned i = 0; i < raw->nb_streams; ++i) {
        auto* stream = raw->streams[i];
        if (!video && isPlayableVideoStream(stream)) video = stream;
        if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            ++audioCount;
            if (!audio || (stream->disposition & AV_DISPOSITION_DEFAULT)) audio = stream;
        }
    }
    if (!video) { info.error = "Select a local video; audio-only files are not supported"; return info; }
    if (video->codecpar->width <= 0 || video->codecpar->height <= 0 ||
        video->codecpar->width > kMaxDimension || video->codecpar->height > kMaxDimension) {
        info.error = "Invalid source dimensions or UI size limit exceeded"; return info;
    }
    std::error_code sizeError;
    info.bytes = std::filesystem::file_size(std::filesystem::u8path(path), sizeError);
    if (sizeError) info.bytes = 0;
    info.frameCount = video->nb_frames;
    info.codec = avcodec_get_name(video->codecpar->codec_id);
    if (audio) info.audioCodec = avcodec_get_name(audio->codecpar->codec_id);
    if (raw->duration>0) info.seconds = double(raw->duration)/AV_TIME_BASE;
    info.width = video->codecpar->width; info.height = video->codecpar->height;
    auto sar=av_guess_sample_aspect_ratio(raw,video,nullptr);
    if(sar.num<=0 || sar.den<=0)sar={1,1};
    info.sar=av_q2d(sar);
    info.geometry="SAR "+std::to_string(sar.num)+":"+std::to_string(sar.den);
    const uint8_t* matrix=nullptr;
#if LIBAVFORMAT_VERSION_MAJOR >= 61
    if(auto* side=av_packet_side_data_get(video->codecpar->coded_side_data,video->codecpar->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX))
        if(side->size>=9*sizeof(int32_t))matrix=side->data;
#else
#if LIBAVFORMAT_VERSION_MAJOR >= 59
    size_t matrixSize=0;
#else
    int matrixSize=0;
#endif
    matrix=av_stream_get_side_data(video,AV_PKT_DATA_DISPLAYMATRIX,&matrixSize);
    if(matrixSize<9*int(sizeof(int32_t)))matrix=nullptr;
#endif
    if(matrix) {
        const double rotation=av_display_rotation_get(reinterpret_cast<const int32_t*>(matrix));
        info.geometry+=" / Rotation "+(std::isfinite(rotation)?std::to_string(int(std::lround(rotation))):"invalid")+" deg";
    }
    info.geometry+=" / Dimensions before rotation";
    info.audio = audioCount ? std::to_string(audioCount) + " audio track(s); keep default track" : "No audio; video only";
    if (raw->duration > 0) info.duration = std::to_string(raw->duration / AV_TIME_BASE) + " sec";
    double rate = av_q2d(video->avg_frame_rate);
    if (std::isfinite(rate) && rate > 0) {
        info.rate = rate;
        std::ostringstream text; text << std::fixed << std::setprecision(2) << rate;
        info.fps = text.str() + " fps (average; VFR not verified)";
    }
    return info;
}
}

struct SuperResolutionScreen::Impl {
    UiContext& ui;
    std::unique_ptr<FluxUI::ImGuiBackend> backend;
    struct Comparison {
        std::atomic<bool> cancelled{false};
        SRImage original, enhanced;
        int scale = 0;
        std::string error;
    };
    std::shared_ptr<Comparison> pending;
    std::future<void> comparison;
    Clock::time_point due{}, nextSample{};
    double position = 0;
    std::string previewError, previousPhase;
    bool needPreview = false, startRequested = false, resetTextures = false;
    std::optional<SuperResolutionJob> queuedJob;
    SRImage lastFrame;
    PlaybackMetrics metrics;
    std::deque<std::pair<double, int64_t>> samples;
    std::future<SourceInfo> probe;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    SourceInfo source;
    std::string path, error, mode = "source", device = "auto", externalModel;
    int scale = 4, customWidth = 1280, customHeight = 720;
    bool transcodeAudio = false;
    bool hardwareEncode = true;
    unsigned texture = 0, enhanced = 0, live = 0;
    VideoSuperResolutionExporter exporter;
    std::string playResult;
    bool editingResult = false;
    bool showDetails = false;
    void drawDetails() {
        if(!showDetails)return;
        ImGui::SetNextWindowSize(ImVec2(720,440),ImGuiCond_FirstUseEver);
        if(ImGui::Begin(translateUi("Upscale diagnostics").c_str(), &showDetails)) {
            const auto task=exporter.status();
            const std::string details="Stage: "+task.stage+"\nPreflight: "+task.audioPreflight+
                "\n"+task.audioRepairs+"\nDecoder: "+task.decoder+"\nEncoder: "+task.encoder+"\nColor: "+task.color+
                "\nError: "+task.error+"\nOperation: "+error+"\nPreview: "+previewError+"\nDevice: "+task.device+
                "\nSource: "+path+"\n"+source.geometry+"\n"+source.audio+"\nAudio: "+task.audio+
                "\nModel: "+modelPath()+"\nModel source: "+(externalModel.empty()?"builtin":"external")+
                "\nNative scale: "+(scale>0?std::to_string(scale)+"x":"auto-detect at export")+"\nTemporary: "+task.temporary+"\nOutput: "+task.output;
            if(ImGui::Button(translateUi("Copy diagnostics").c_str()))ImGui::SetClipboardText(details.c_str());
            ImGui::Separator();
            ImGui::BeginChild("srDiagnosticText",ImVec2(0,0),false,ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(details.c_str());
            ImGui::EndChild();
        }
        ImGui::End();
    }
    bool leaveAfterCancel = false, closeAfterCancel = false;
    bool back = false, active = false;
    static Impl* current;
    explicit Impl(UiContext& context) : ui(context) {}
    void releaseTexture() {
        if (texture) glDeleteTextures(1, &texture);
        if (enhanced) glDeleteTextures(1, &enhanced);
        if (live) glDeleteTextures(1, &live);
        texture = enhanced = live = 0;
        lastFrame.reset();
    }
    std::string modelPath() const {
        return externalModel.empty() ? Config::getResourcePath("models/realesrgan/realesr-general-x4v3.onnx") : externalModel;
    }
    bool modelAvailable() const {
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::u8path(modelPath()), ec);
    }
    void selectFile(const std::string& selected) {
        if (exporter.status().running || queuedJob) return;
        if (probe.valid()) { error = "Probing video; please wait before replacing it"; return; }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(selected), ec)) {
            error = "Select one local regular video file"; return;
        }
        path = selected; error.clear(); source = {};
        if (pending) pending->cancelled = true;
        needPreview = false;
        position = 0;
        previewError.clear();
        editingResult = true;
        resetTextures = true;
        cancel->store(false);
        probe = std::async(std::launch::async, probeSource, path, cancel);
    }
    std::string taskModel;
    SuperResolutionJob settings() const {
        SuperResolutionJob job;
        job.hardwareDecode = Config::getInstance().read(&Config::Settings::hwaccel);
        job.input = path;
        job.outputDirectory = Config::getInstance().read(&Config::Settings::recordDir);
        job.model = modelPath();
        job.externalModel = !externalModel.empty();
        job.runtime = runtimePath();
        job.scale = scale;
        job.cpu = device=="cpu";
        job.nativeOutput = mode=="native";
        job.preserveSourceSar = mode=="source" || mode=="native";
        job.transcodeAudio = transcodeAudio;
        job.hardwareEncode = hardwareEncode;
        job.displayFrames = true;
        job.outputWidth = source.width;
        job.outputHeight = source.height;
        if (mode=="720p") {job.outputWidth=1280;job.outputHeight=720;}
        else if (mode=="1080p") {job.outputWidth=1920;job.outputHeight=1080;}
        else if (mode=="4k") {job.outputWidth=3840;job.outputHeight=2160;}
        else if (mode=="custom") {job.outputWidth=customWidth;job.outputHeight=customHeight;}
        return job;
    }

    void requestPreview(double seconds) {
        if (pending) pending->cancelled = true;
        needPreview = source.width > 0;
        position = std::clamp(seconds, 0., source.seconds);
        due = Clock::now()+std::chrono::milliseconds(140);
        previewError.clear();
    }

    void beginPreview(const std::string& output) {
        needPreview = false;
        pending = std::make_shared<Comparison>();
        try {
            comparison = std::async(std::launch::async, [state=pending,job=settings(),output,ts=position] {
                try {
                    state->enhanced = VideoSuperResolutionExporter::compare(job,ts,output,state->cancelled,
                        [state](SRImage frame){std::atomic_store(&state->original,std::move(frame));},state->scale);
                } catch (const std::exception& e) {state->error = e.what();}
            });
        } catch (const std::exception& e) {pending.reset(); previewError=e.what();}
    }

    void poll() {
        // Lua actions run while ImGui still holds texture IDs for this frame.
        // Retire them on the following frame, before binding the new preview.
        if (resetTextures) { releaseTexture(); resetTextures = false; }
        if (needPreview && enhanced) { glDeleteTextures(1,&enhanced); enhanced=0; }
        const auto task = exporter.status();
        if (!editingResult && !externalModel.empty() && taskModel==externalModel && task.modelScale>0)
            scale=task.modelScale;
        if (probe.valid() && probe.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { source = probe.get(); error = source.error; }
            catch (const std::exception& e) { error = e.what(); }
            if (error.empty() && source.width>0) requestPreview(0);
        }
        if (comparison.valid()) {
            const bool finished = comparison.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
            if (finished) comparison.get();
            if (!pending->cancelled) {
                auto frame = std::atomic_exchange(&pending->original, SRImage{});
                if (frame) upload(texture,*frame);
                if (finished) {
                    if (pending->scale>0) scale = pending->scale;
                    if (pending->enhanced) upload(enhanced,*pending->enhanced);
                    if (!pending->error.empty()) previewError = pending->error;
                }
            }
            if (finished) pending.reset();
        }
        // Never load a second inference session while a cancelled still is winding down.
        if (queuedJob) {
            if (!pending) {
                previousPhase.clear();
                metrics = {}; samples.clear(); nextSample = {};
                lastFrame.reset();
                if (live) {glDeleteTextures(1,&live);live=0;}
                editingResult = false;
                exporter.start(*queuedJob);
                queuedJob.reset();
            }
            return;
        }
        if (task.running) {
            if (task.preview && task.preview != lastFrame) {
                lastFrame=task.preview;
                upload(live,*lastFrame);
            }
            if (Clock::now()>=nextSample) {
                nextSample=Clock::now()+std::chrono::milliseconds(500);
                metrics.sampleProcess();
                if (samples.size()>=PlaybackMetrics::historyLength) samples.pop_front();
                samples.emplace_back(metrics.cpu,metrics.residentBytes);
            }
        } else {
            if (!editingResult && task.phase=="done" && previousPhase!="done") requestPreview(position);
            if (needPreview && !pending && Clock::now()>=due)
                beginPreview(editingResult ? "" : task.output);
        }
        previousPhase = task.phase;
    }

    void upload(unsigned& target, const SuperResolutionImage& frame) {
        // 共享上下文可能遗留播放器/驱动错误；只把本次上传产生的错误归入预览。
        for (GLenum prior = glGetError(); prior != GL_NO_ERROR; prior = glGetError())
            LOG_WARN("OpenGL error before SR preview upload: " + std::to_string(prior));
        GLint binding = 0, unpackBuffer = 0, alignment = 0, rowLength = 0, skipRows = 0, skipPixels = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        if (!target) glGenTextures(1, &target);
        glBindTexture(GL_TEXTURE_2D, target);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, frame.width, frame.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame.rgba.data());
        const GLenum uploadError = glGetError();
        glBindTexture(GL_TEXTURE_2D, binding);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPixels);
        if (uploadError != GL_NO_ERROR) {
            glDeleteTextures(1,&target); target=0; previewError = "Preview upload failed (OpenGL " + std::to_string(uploadError) + ")"; LOG_WARN(previewError);
        }
    }
    std::string runtimePath() const {
        return VideoSuperResolutionExporter::defaultRuntimePath();
    }
    Rows data(const std::string& name) const {
        if (name=="srSamples") {
            Rows rows;
            for (const auto& sample:samples)
                rows.push_back({{"cpu",std::to_string(sample.first)},{"memory",std::to_string(sample.second)}});
            return rows;
        }
        if (name != "superResolution") return {};
        const auto job = settings();
        int w = job.nativeOutput ? source.width*scale : job.outputWidth;
        int h = job.nativeOutput ? source.height*scale : job.outputHeight;
        std::string warning = error;
        const int64_t iw = int64_t(source.width) * scale, ih = int64_t(source.height) * scale;
        if (warning.empty() && (iw > kMaxDimension || ih > kMaxDimension || iw * ih > kMaxPixels))
            warning = "Intermediate size exceeds safety limits; select another model";
        else if (warning.empty() && source.width > 0 && !(mode=="native" && scale==0) && (w <= 0 || h <= 0 || w > kMaxDimension || h > kMaxDimension || int64_t(w) * h > kMaxPixels || w % 2 || h % 2))
            warning = path.empty() ? "" : "Output dimensions must be even and no larger than 8192 per side";
        const auto task = queuedJob ? SuperResolutionStatus{} : exporter.status();
        std::error_code runtimeError;
        const bool runtimeReady = !job.runtime.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(job.runtime), runtimeError);
        if (warning.empty() && !modelAvailable()) warning = "Selected model file is missing; choose a model";
        const bool ready = !probe.valid() && source.width > 0 && warning.empty() && runtimeReady && !task.running && !queuedJob;
        if(warning.empty() && iw>0 && ih>0 && w>0 && h>0) {
            const double effectiveW=source.width*((mode=="source" || mode=="native")?1:source.sar);
            const double ratio=std::min(double(w)/effectiveW,double(h)/source.height);
            const int contentW=std::max(2,int(effectiveW*ratio)/2*2);
            const int contentH=std::max(2,int(source.height*ratio)/2*2);
            if(contentW>iw || contentH>ih)warning="Output content exceeds model-native size; extra enlargement uses ordinary interpolation";
        }
        const bool preparing = queuedJob.has_value();
        return {{{"path", path}, {"fileName", path.empty() ? "No video selected" : std::filesystem::u8path(path).filename().u8string()},
            {"width", std::to_string(source.width)}, {"height", std::to_string(source.height)},
            {"sourceFrames", std::to_string(source.frameCount)},
            {"sourceBytes", std::to_string(source.bytes)}, {"sourceCodec",source.codec},
            {"sourceAudio",source.audioCodec}, {"seconds",std::to_string(source.seconds)},
            {"rate",std::to_string(source.rate)}, {"position",std::to_string(position)},
            {"outputAspect",std::to_string(h>0 ? w*(job.preserveSourceSar?source.sar:1.)/h : 0.)},
            {"sourceSar",std::to_string(source.sar)}, {"previewError",previewError},
            {"comparing",pending || needPreview ? "true":"false"},
            {"comparisonReady",enhanced && !needPreview && (editingResult || previousPhase=="done") ? "true":"false"}, {"liveReady",live && !preparing ? "true":"false"},
            {"hwDecoding",task.hardwareDecode?"true":"false"},{"hwEncoding",task.hardwareEncode?"true":"false"},
            {"runtimeReady",runtimeReady?"true":"false"},
            {"outputFile",std::filesystem::u8path(task.output).filename().u8string()},
            {"duration", source.duration}, {"fps", source.fps}, {"audio", source.audio},
            {"sourceStatus", probe.valid() ? "Probing..." : "Export eligibility not yet verified"},
            {"previewReady", texture ? "true" : "false"}, {"scale", std::to_string(scale)},
            {"modelSource", externalModel.empty() ? "builtin" : "external"},
            {"modelName", std::filesystem::u8path(modelPath()).filename().u8string()},
            {"modelPath", modelPath()},
            {"modelScaleLabel", scale>0 ? "Native scale: "+std::to_string(scale)+"x" : "Native scale: auto-detect at export"},
            {"resolutionMode", mode}, {"customWidth", std::to_string(customWidth)}, {"customHeight", std::to_string(customHeight)},
            {"intermediateSize", scale>0 ? dimensions(iw, ih) : "Pending model inference"}, {"outputSize", path.empty() ? "—" : (mode=="native" && scale==0 ? "Pending model inference" : dimensions(w, h))},
            {"device", device}, {"outputDir", Config::getInstance().get().recordDir},
#ifdef _WIN32
            {"autoDeviceLabel", "Auto (prefer DirectML)"},
#elif defined(__APPLE__)
            {"autoDeviceLabel", "Auto (prefer CoreML)"},
#else
            {"autoDeviceLabel", "Auto (CPU)"},
#endif
            {"outputName", transcodeAudio?"FluxPlayer_SR_<timestamp>_<task-id>.mp4":"FluxPlayer_SR_<timestamp>_<task-id>.(mp4/mkv)"},
            {"hardwareEncode", hardwareEncode?"true":"false"},
            {"audioMode", transcodeAudio?"aac":"copy"},
            {"geometry",source.geometry},
            {"status", runtimeReady ? (task.color.empty() ? "Missing tags inferred as SDR; HDR/WCG converted to BT.709 SDR when supported. Extra tracks/subtitles/chapters are not copied." : task.color) : "Compatible runtime is not installed for this platform."},
            {"taskError", task.error}, {"operationError", error},
            {"audioRepairs", task.audioRepairs}, {"audioPreflight", task.audioPreflight},
            {"audioCheckedSeconds", std::to_string(task.audioCheckedSeconds)},
            {"error", editingResult || task.error.empty() ? warning : task.error}, {"canStart", ready ? "true" : "false"},
            {"phase", preparing ? "preparing" : editingResult ? "idle" : task.phase}, {"stage", task.stage}, {"running", (preparing || task.running) ? "true" : "false"},
            {"progress", std::to_string(task.progress)}, {"frames", std::to_string(task.frames)},
            {"elapsed", std::to_string(task.elapsed)}, {"sourceSeconds", std::to_string(task.sourceSeconds)},
            {"taskDuration", std::to_string(task.duration)}, {"actualDevice", task.device}, {"encoder", task.encoder},
            {"audioPolicy", task.audio}, {"outputPath", task.output}, {"temporary", task.temporary},
            {"bytes", std::to_string(task.bytes)}}};
    }
    void action(const std::string& action, const std::unordered_map<std::string, std::string>& payload) {
        const auto task = exporter.status();
        if (action == "srDetails") {showDetails=true;return;}
        if (action == "srCancel") {
            if (queuedJob) { queuedJob.reset(); requestPreview(position); }
            else exporter.cancel();
            return;
        }
        if (queuedJob) {
            if (action=="srBack") { queuedJob.reset(); back=true; }
            return;
        }
        if (action == "srSeek" && !showDetails && !task.running && source.seconds>0) {
            try {
                const auto seconds=std::stod(payload.at("value"));
                if (std::isfinite(seconds)) requestPreview(seconds);
            } catch (const std::exception&) {}
            return;
        }
        if (action == "srBack" && task.running) {
            if (tinyfd_messageBox(translateUi("Cancel export").c_str(),
                                  translateUi("Cancel this task and return home after cleanup?").c_str(),
                                  "yesno", "question", 0)) {
                leaveAfterCancel = true; exporter.cancel();
            }
            return;
        }
        if (task.running) return;
        if (action == "srOpenFolder" && task.phase == "done") {
#ifdef _WIN32
            const auto folder = std::filesystem::absolute(std::filesystem::u8path(task.output)).parent_path().wstring();
            if (reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                error = "Cannot open output folder";
#elif defined(__APPLE__)
            std::string folder=std::filesystem::absolute(std::filesystem::u8path(task.output)).parent_path().u8string();
            char* args[]={const_cast<char*>("/usr/bin/open"),folder.data(),nullptr};
            pid_t pid=0;
            const int rc=posix_spawn(&pid,"/usr/bin/open",nullptr,nullptr,args,environ);
            if (rc) error="Cannot open output folder";
            else std::thread([pid]{int status;while(waitpid(pid,&status,0)<0 && errno==EINTR) {}}).detach();
#else
            error="Open output folder is not supported on this platform yet";
#endif
            return;
        }
        if (action == "srAgain") { editingResult=true;error.clear();requestPreview(position);return; }
        if (action == "srPlayResult" && task.phase == "done") { playResult = task.output; back = true; return; }
        if (action == "srStart") { startRequested = true; return; }
        auto value = payload.find("value");
        const std::string v = value == payload.end() ? "" : value->second;
        if (action == "srBack") back = true;
        else if (action == "srChooseFile") {
            const char* filters[] = {"*.mp4", "*.mkv", "*.mov", "*.avi", "*.webm", "*.m4v", "*.ts"};
            if (const char* p = tinyfd_openFileDialog(translateUi("Select one local video").c_str(),
                    "", 7, filters, translateUi("Video").c_str(), 0)) selectFile(p);
        } else if (action == "srChooseModel") {
#ifdef __APPLE__
            // tinyfiledialogs 将 *.onnx 转成 AppleScript of type {"onnx"}；
            // 四字符类型可能被当作旧 OSType，导致合法文件置灰。选中后校验扩展名。
            const char* selected = tinyfd_openFileDialog(
                translateUi("Select a trusted FP32 RGB NCHW ONNX model").c_str(), "", 0, nullptr,
                nullptr, 0);
#else
            const char* filters[] = {"*.onnx"};
            const char* selected = tinyfd_openFileDialog(
                translateUi("Select a trusted FP32 RGB NCHW ONNX model").c_str(), "", 1, filters,
                translateUi("ONNX model").c_str(), 0);
#endif
            if (!selected) return;
            std::error_code ec;
            const auto file = std::filesystem::u8path(selected);
            if (!std::filesystem::is_regular_file(file, ec)) {
                error = "Select one local ONNX model file";
                return;
            }
            std::string extension=file.extension().u8string();
            std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
            if (extension!=".onnx") {
                error = "External models must use the .onnx file format";
                return;
            }
            if (!tinyfd_messageBox(translateUi("External model compatibility").c_str(),
                translateUi("Only use a trusted ONNX file. The model must accept one FP32 RGB NCHW [1,3,256,256] tile and produce one FP32 RGB tensor with equal integer spatial scale (1-16x; output tile at most 4096). Scale is detected from actual inference before output creation; no manual scale selection is needed. Dynamic dimensions are accepted only when this tile works. RGB [0,1] and tile256/halo32 Reflect-101 processing are required. Shape checks cannot verify RGB semantics or quality. PTH is unsupported. Continue?").c_str(),
                "yesno", "warning", 0)) return;
            externalModel = file.u8string();
            taskModel.clear();
            scale = 0;
            error.clear();
            requestPreview(position);
        } else if (action == "srSetModel" && (v=="4" || v=="2")) {
            externalModel.clear();
            scale = 4;
            error.clear();
            requestPreview(position);
        } else if (action == "srSetResolution") {
            if (v == "source" || v == "native" || v == "720p" || v == "1080p" || v == "4k" || v == "custom") mode = v;
        } else if (action == "srSetDevice" && (v == "auto" || v == "cpu")) {
            device=v; requestPreview(position);
        }
        else if (action == "srSetHardwareEncode" && (v == "true" || v == "false")) hardwareEncode=v=="true";
        else if (action == "srSetAudio" && (v == "copy" || v == "aac")) transcodeAudio=v=="aac";
        else if (action == "srSetWidth" || action == "srSetHeight" || action == "widgetChanged") {
            auto key = payload.find("key");
            bool width = action == "srSetWidth" || (key != payload.end() && key->second == "srWidth");
            bool height = action == "srSetHeight" || (key != payload.end() && key->second == "srHeight");
            if (!width && !height) return;
            try {
                size_t used = 0; int number = std::stoi(v, &used);
                if (used != v.size() || number <= 0 || number > kMaxDimension) throw std::invalid_argument("size");
                (width ? customWidth : customHeight) = number; error.clear();
            } catch (...) { error = "Enter integers from 1 to 8192; encoding requires even dimensions"; }
        }
    }
};
SuperResolutionScreen::Impl* SuperResolutionScreen::Impl::current = nullptr;
SuperResolutionScreen::SuperResolutionScreen(UiContext& ui) : impl_(std::make_unique<Impl>(ui)) {}
SuperResolutionScreen::~SuperResolutionScreen() { destroy(); }
bool SuperResolutionScreen::init() {
    auto& p = *impl_;
    auto& skins = SkinManager::instance();
    if (!p.ui.initialized() || !p.ui.window() || !skins.hasLuaSurface("superResolution")) return false;
    p.backend = std::make_unique<FluxUI::ImGuiBackend>(p.ui.defaultFont(), p.ui.titleFont(), p.ui.monoFont());
    p.active = true; Impl::current = &p;
    glfwSetDropCallback(p.ui.window()->getGLFWWindow(), [](GLFWwindow*, int count, const char** paths) {
        if (!Impl::current) return;
        if (count != 1) { Impl::current->error = "Select one video at a time; batch processing is not supported"; return; }
        Impl::current->selectFile(paths[0]);
    });
    skins.setLuaActionHandler([this](const std::string& action, const auto& payload) { impl_->action(action, payload); });
    skins.setLuaDataProvider([this](const std::string& name) { return impl_->data(name); });
    return true;
}
void SuperResolutionScreen::destroy() {
    auto& p = *impl_;
    if (!p.active) return;
    p.cancel->store(true);
    if (p.probe.valid()) p.probe.wait();
    if (p.pending) p.pending->cancelled = true;
    if (p.comparison.valid()) p.comparison.wait();
    glfwSetDropCallback(p.ui.window()->getGLFWWindow(), nullptr);
    SkinManager::instance().setLuaActionHandler({});
    SkinManager::instance().setLuaDataProvider({});
    p.releaseTexture(); p.backend.reset(); p.active = false; Impl::current = nullptr;
}
SuperResolutionScreenResult SuperResolutionScreen::run() {
    auto& p = *impl_;
    if (!p.active) return {};
    auto* window = p.ui.window();
    while (!window->shouldClose() || p.exporter.status().running) {
        window->pollEvents();
        if (window->shouldClose() && p.exporter.status().running) {
            p.closeAfterCancel=true;p.exporter.cancel();
            glfwSetWindowShouldClose(window->getGLFWWindow(),GLFW_FALSE);
        }
        if ((p.closeAfterCancel || p.leaveAfterCancel) && !p.exporter.status().running) {
            if (p.closeAfterCancel) glfwSetWindowShouldClose(window->getGLFWWindow(),GLFW_TRUE);
            break;
        }
        p.poll();
        UiContext::beginFrame();
        p.backend->bindTexture("texture:srPreview", reinterpret_cast<void*>(static_cast<intptr_t>(p.texture)));
        p.backend->bindTexture("texture:srEnhanced", reinterpret_cast<void*>(static_cast<intptr_t>(p.enhanced)));
        p.backend->bindTexture("texture:srLive", reinterpret_cast<void*>(static_cast<intptr_t>(p.live)));
        const auto& io = ImGui::GetIO();
        if (!SkinManager::instance().renderLuaSurface("superResolution", *p.backend,
            {0, 0, io.DisplaySize.x, io.DisplaySize.y}, io.DeltaTime)) {
            LOG_WARN("SuperResolution surface unavailable; cancelling task before returning home");
            p.leaveAfterCancel = true; p.exporter.cancel();
            if (!p.exporter.status().running) p.back = true;
        }
        if (p.startRequested) {
            p.startRequested=false;
            if (p.data("superResolution").front()["canStart"]=="true") {
                if (p.pending) p.pending->cancelled = true;
                p.needPreview=false;
                p.queuedJob=p.settings();
                p.taskModel=p.externalModel;
                p.error.clear();
            }
        }
        if (p.back) { ImGui::EndFrame(); break; }
        p.drawDetails();
        ImGui::Render();
        int width = 0, height = 0;
        glfwGetFramebufferSize(window->getGLFWWindow(), &width, &height);
        glViewport(0, 0, width, height); glClearColor(.02f, .03f, .07f, 1); glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData()); window->swapBuffers();
    }
    return {window->shouldClose(), p.playResult};
}
} // namespace FluxPlayer
