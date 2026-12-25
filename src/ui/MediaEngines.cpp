#include "MediaEngines.h"

#if defined(__APPLE__) && defined(__arm64__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <cstring>
#include <dlfcn.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <string>
#include <unordered_map>
#include <vector>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace FluxPlayer {
namespace {

#if defined(__APPLE__) && defined(__arm64__)
// Resolve device numbers from this SoC. DEV046/DEV115 on an M3 are not
// portable IDs. Ignore unknown device-tree layouts instead of guessing.
uint64_t counterID(const UInt8* entry) {
    const unsigned id = entry[26] | (unsigned(entry[27]) << 8);
    if (!id || id > 999) return 0;
    uint64_t code = 0x4445563030300000ULL; // "DEV000" followed by two nulls
    return code + (uint64_t(id/100) << 32) + (uint64_t(id/10%10) << 24) + (uint64_t(id%10) << 16);
}

class EngineSource {
    uint64_t decoder_ = 0, encoder_ = 0;
    EngineIdleSample last_;
    void* library_ = nullptr;
    using Dict = CFDictionaryRef;
    CFMutableDictionaryRef channels_ = nullptr, subscribed_ = nullptr;
    CFTypeRef subscription_ = nullptr;
    Dict (*samples_)(CFTypeRef, Dict, CFTypeRef) = nullptr;
    uint64_t (*channelID_)(Dict) = nullptr;
    int64_t (*value_)(Dict, int) = nullptr;

    template<class T> bool resolve(T& function, const char* name) {
        function = reinterpret_cast<T>(dlsym(library_, name));
        return function != nullptr;
    }

    void findDevices() {
        const auto pmgr = IORegistryEntryFromPath(MACH_PORT_NULL, "IODeviceTree:/arm-io/pmgr");
        if (!pmgr) return;
        auto data = static_cast<CFDataRef>(IORegistryEntryCreateCFProperty(
            pmgr, CFSTR("devices"), kCFAllocatorDefault, 0));
        IOObjectRelease(pmgr);
        if (!data) return;
        if (CFGetTypeID(data) == CFDataGetTypeID() && CFDataGetLength(data) % 48 == 0) {
            const auto* bytes = CFDataGetBytePtr(data);
            for (CFIndex pos = 0; pos < CFDataGetLength(data); pos += 48) {
                const auto* entry = bytes + pos;
                const auto* name = reinterpret_cast<const char*>(entry + 32);
                if (std::strncmp(name, "AVD_SYS", 16) == 0) decoder_ = counterID(entry);
                if (std::strncmp(name, "VENC_SYS", 16) == 0) encoder_ = counterID(entry);
            }
        }
        CFRelease(data);
    }

public:
    EngineSource() {
        findDevices();
        if (!decoder_ && !encoder_) return;
        // IOReport is optional and not a public SDK. No privilege escalation,
        // subprocesses, or fallback to unrelated GPU/voltage counters.
        library_ = dlopen("/usr/lib/libIOReport.dylib", RTLD_LOCAL | RTLD_LAZY);
        CFMutableDictionaryRef (*copy)(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t);
        CFTypeRef (*subscribe)(CFTypeRef, Dict, CFMutableDictionaryRef*, uint64_t, CFTypeRef);
        if (!library_ || !resolve(copy, "IOReportCopyChannelsInGroup") ||
            !resolve(subscribe, "IOReportCreateSubscription") ||
            !resolve(samples_, "IOReportCreateSamples") ||
            !resolve(channelID_, "IOReportChannelGetChannelID") ||
            !resolve(value_, "IOReportSimpleGetIntegerValue")) return;
        channels_ = copy(CFSTR("SoC Stats"), CFSTR("PMGR Counters"), 0, 0, 0);
        if (channels_) subscription_ = subscribe(nullptr, channels_, &subscribed_, 0, nullptr);
    }

    ~EngineSource() {
        if (subscription_) CFRelease(subscription_);
        if (subscribed_) CFRelease(subscribed_);
        if (channels_) CFRelease(channels_);
        if (library_) dlclose(library_);
    }

    EngineActivity read() {
        if (!subscription_) return {};
        auto sample = samples_(subscription_, channels_, nullptr);
        if (!sample) { last_ = {}; return {}; }
        EngineIdleSample now{mach_absolute_time()};
        auto array = static_cast<CFArrayRef>(CFDictionaryGetValue(sample, CFSTR("IOReportChannels")));
        if (array && CFGetTypeID(array) == CFArrayGetTypeID()) {
            for (CFIndex i = 0; i < CFArrayGetCount(array); ++i) {
                auto channel = static_cast<Dict>(CFArrayGetValueAtIndex(array, i));
                if (!channel || CFGetTypeID(channel) != CFDictionaryGetTypeID()) continue;
                const auto id = channelID_(channel);
                if (id && id == decoder_) now.decode = value_(channel, 0);
                if (id && id == encoder_) now.encode = value_(channel, 0);
            }
        }
        CFRelease(sample);
        const auto activity = now.since(last_);
        last_ = now;
        return activity;
    }
};
#elif defined(_WIN32)
// WDDM exposes per-process counters. Sum the processes on each physical
// engine first, then display the busiest engine of each kind across adapters.
class EngineSource {
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER engines_ = nullptr;
public:
    EngineSource() {
        if (PdhOpenQueryW(nullptr, 0, &query_) == ERROR_SUCCESS)
            PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engines_);
    }
    ~EngineSource() { if (query_) PdhCloseQuery(query_); }

    EngineActivity read() {
        EngineActivity result;
        if (!engines_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return result;
        DWORD size = 0, count = 0;
        if (PdhGetFormattedCounterArrayW(engines_, PDH_FMT_DOUBLE, &size, &count, nullptr)
            != PDH_MORE_DATA || !size) return result;
        using Item = PDH_FMT_COUNTERVALUE_ITEM_W;
        std::vector<Item> items((size + sizeof(Item) - 1) / sizeof(Item));
        if (PdhGetFormattedCounterArrayW(engines_, PDH_FMT_DOUBLE, &size, &count, items.data())
            != ERROR_SUCCESS) return result;
        std::unordered_map<std::wstring, double> totals;
        for (DWORD i = 0; i < count; ++i) {
            const auto& value = items[i].FmtValue;
            if (!items[i].szName || (value.CStatus != PDH_CSTATUS_VALID_DATA &&
                value.CStatus != PDH_CSTATUS_NEW_DATA) || !(value.doubleValue >= 0)) continue;
            const std::wstring name(items[i].szName);
            const auto gpu = name.find(L"_luid_");
            const auto type = name.find(L"_engtype_");
            if (gpu == name.npos || type == name.npos || type <= gpu) continue;
            const bool decode = name.find(L"_engtype_VideoDecode", type) == type;
            if (!decode && name.find(L"_engtype_VideoEncode", type) != type) continue;
            double& total = totals[name.substr(gpu, type-gpu)];
            total += value.doubleValue;
            auto& percent = decode ? result.decode : result.encode;
            percent = std::max(percent, std::min(100.0, total));
        }
        return result;
    }
};
#elif defined(__linux__)
// Optional driver API, no build-time dependency on NVIDIA headers.
class EngineSource {
    struct nvmlDevice_st;
    using Device = nvmlDevice_st*;
    using Read = int (*)(Device, unsigned*, unsigned*);
    void* lib_ = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_LAZY);
    int (*shutdown_)() = nullptr;
    int (*getDevice_)(unsigned, Device*) = nullptr;
    Read decode_ = nullptr, encode_ = nullptr;
    unsigned count_ = 0;
    bool initialized_ = false;
public:
    EngineSource() {
        if (!lib_) return;
        auto init = reinterpret_cast<int(*)()>(dlsym(lib_, "nvmlInit_v2"));
        auto count = reinterpret_cast<int(*)(unsigned*)>(dlsym(lib_, "nvmlDeviceGetCount_v2"));
        shutdown_ = reinterpret_cast<decltype(shutdown_)>(dlsym(lib_, "nvmlShutdown"));
        getDevice_ = reinterpret_cast<decltype(getDevice_)>(dlsym(lib_, "nvmlDeviceGetHandleByIndex_v2"));
        decode_ = reinterpret_cast<Read>(dlsym(lib_, "nvmlDeviceGetDecoderUtilization"));
        encode_ = reinterpret_cast<Read>(dlsym(lib_, "nvmlDeviceGetEncoderUtilization"));
        if (!init || !shutdown_ || !count || !getDevice_ || (!decode_ && !encode_) || init()) return;
        initialized_ = true;
        if (count(&count_)) count_ = 0;
    }
    ~EngineSource() {
        if (initialized_) shutdown_();
        if (lib_) dlclose(lib_);
    }
    EngineActivity read() {
        EngineActivity result;
        for (unsigned i = 0; i < count_; ++i) {
            Device gpu = nullptr;
            if (getDevice_(i, &gpu)) continue;
            auto collect = [gpu](Read read, double& peak) {
                unsigned value = 0, interval = 0;
                if (read && !read(gpu, &value, &interval) && value <= 100)
                    peak = std::max(peak, double(value));
            };
            collect(decode_, result.decode);
            collect(encode_, result.encode);
        }
        return result;
    }
};
#else
struct EngineSource { EngineActivity read() { return {}; } };
#endif
} // namespace

MediaEngineMonitor::MediaEngineMonitor() : worker_([this] {
    using Clock = std::chrono::steady_clock;
    EngineSource source;
    Clock::time_point previous{};
    for (;;) {
        const auto start = Clock::now();
        auto current = source.read();
        std::unique_lock<std::mutex> lock(mutex_);
        if (previous != Clock::time_point{} && start - previous > std::chrono::seconds(3))
            current = {};
        previous = start;
        activity_ = current;
        sampled_ = start;
        if (wake_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; })) return;
    }
}) {}

MediaEngineMonitor::~MediaEngineMonitor() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    worker_.join();
}

EngineActivity MediaEngineMonitor::latest() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (std::chrono::steady_clock::now() - sampled_ > std::chrono::seconds(3)) return {};
    return activity_;
}

} // namespace FluxPlayer
