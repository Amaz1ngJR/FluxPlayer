#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>

namespace FluxPlayer {

// 不接受忽略 Range 的 200、错误偏移、未知总长或跨版本长度变化。
inline bool dashContentRange(std::string_view value, int64_t start, int64_t count, int64_t size) {
    if (start < 0 || count <= 0 || size < count || start > size - count ||
        value.substr(0, 6) != "bytes ") return false;
    value.remove_prefix(6);
    auto number = [&](int64_t expected, char separator) {
        int64_t v;
        const auto* end = value.data() + value.size();
        const auto r = std::from_chars(value.data(), end, v);
        if (r.ec != std::errc{} || v != expected) return false;
        if (!separator) return r.ptr == end;
        if (r.ptr == end || *r.ptr != separator) return false;
        value.remove_prefix(r.ptr - value.data() + 1);
        return true;
    };
    return number(start, '-') && number(start + count - 1, '/') && number(size, 0);
}

// 首个 GET 同时探测总长，无需 HEAD；短文件必须精确覆盖到 EOF。
inline int64_t dashInitialSize(std::string_view value, int64_t requested) {
    const auto slash = value.find('/');
    if (slash == std::string_view::npos || requested <= 0) return 0;
    int64_t size = 0;
    const auto* end = value.data() + value.size();
    const auto r = std::from_chars(value.data() + slash + 1, end, size);
    if (r.ec != std::errc{} || r.ptr != end || size <= 0) return 0;
    return dashContentRange(value, 0, size < requested ? size : requested, size) ? size : 0;
}
} // namespace FluxPlayer

#if defined(__APPLE__) || defined(_WIN32)
#include "FluxPlayer/utils/CurlTrust.h"
#include "DashRangeStream.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
extern "C" {
#include <libavformat/avio.h>
}

namespace FluxPlayer {

// 一个媒体会话每轨一个池。每槽独占句柄，忙时试下一槽而非排队等待旧输入。
class DashHttpPool {
    struct Slot {
        std::mutex mutex;
        CURL* handle = nullptr;
        std::string endpoint;
        std::chrono::steady_clock::time_point until{};
        ~Slot() { if (handle) curl_easy_cleanup(handle); }
    };
    std::array<Slot, 2> slots_;
    struct Transfer {
        AVIOInterruptCB cancel;
        uint8_t* dst;
        int64_t start, size;
        size_t length, received = 0;
        int64_t discovered = 0;
        bool verified = false;
        bool partial = false;
        const DashRangeStream::Publish* publish = nullptr;
        const DashRangePriority* playback = nullptr;
        bool yielded = false;
        static int progress(void* opaque, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
            const auto cb = static_cast<Transfer*>(opaque)->cancel;
            return cb.callback && cb.callback(cb.opaque);
        }
        static size_t header(char* ptr, size_t unit, size_t n, void* opaque) {
            auto& t = *static_cast<Transfer*>(opaque);
            std::string_view line(ptr, unit * n);
            if (line.substr(0, 5) == "HTTP/") {
                t.verified = false;
                const auto space = line.find(' ');
                t.partial = space != line.npos && line.substr(space, 4) == " 206" &&
                    space + 4 < line.size() && (line[space+4] == ' ' || line[space+4] == '\r');
            }
            if (t.partial && line.size() >= 17 && curl_strnequal(ptr, "Content-Encoding:", 17)) {
                line.remove_prefix(17);
                const auto begin = line.find_first_not_of(" \t");
                if (begin == line.npos || line.find_last_not_of(" \t\r\n") != begin + 7 ||
                    !curl_strnequal(line.data() + begin, "identity", 8)) return 0;
                return unit * n;
            }
            if (line.size() >= 14 && curl_strnequal(ptr, "Content-Range:", 14)) {
                line.remove_prefix(14);
                while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
                if (!t.partial || t.verified) return 0;
                if (!t.size) {
                    t.discovered = dashInitialSize(line, t.length);
                    if (!t.discovered) return 0;
                } else if (!dashContentRange(line, t.start, t.length, t.size)) return 0;
                t.verified = true;
            }
            return unit * n;
        }
        static size_t write(char* ptr, size_t unit, size_t n, void* opaque) {
            auto& t = *static_cast<Transfer*>(opaque);
            if (!t.verified || unit * n > t.length - t.received) return 0;
            if (t.playback && t.received + unit * n < t.length && t.playback->pending()) {
                t.yielded = true;
                if (!t.playback->wait(t.cancel)) return 0;
            }
            std::memcpy(t.dst + t.received, ptr, unit * n);
            t.received += unit * n;
            if (t.publish) {
                try { (*t.publish)(t.received); }
                catch (...) { return 0; } // 不让 C++ 异常穿过 libcurl 回调边界
            }
            return unit * n;
        }
    };

public:
    bool read(const std::string& url, const std::string& headers, const std::string& cookies,
              AVIOInterruptCB cancel, bool video, bool playing, int64_t start, int64_t& size, uint8_t* dst, int length,
              const DashRangeStream::Publish* publish = nullptr, const DashRangePriority* playback = nullptr) {
        static const bool initialized = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
        if (!initialized || url.compare(0, 8, "https://") || start < 0 || length <= 0 || size < 0 ||
            (size ? start > size - length : start != 0))
            return false;
        if (playback && !playback->wait(cancel)) return false;
        // 首段和候选优先槽 0。连续视频读耗时长，优先另一槽，避免占用已热的定位连接。
        // 音频读取稀疏，优先复用同一连接；任一槽在忙时均可无等待切换。
        const size_t preferred = video && playing ? 1 : 0;
        for (size_t i = 0; i < slots_.size(); ++i) {
            const auto index = (preferred + i) % slots_.size();
            auto& slot = slots_[index];
            std::unique_lock<std::mutex> lock(slot.mutex, std::try_to_lock);
            if (!lock) continue;
            if (!slot.handle) slot.handle = curl_easy_init();
            auto* h = slot.handle;
            if (!h) return false;
            struct Reset {
                CURL* handle;
                curl_slist* list = nullptr;
                ~Reset() {
                    curl_easy_setopt(handle, CURLOPT_COOKIELIST, "ALL");
                    curl_easy_reset(handle); // 保留连接、DNS 和 TLS 会话，不保留请求指针
                    curl_slist_free_all(list);
                }
            } reset{h};
            if (configureCurlTrust(h) != CURLE_OK) return false;
            for (size_t i = 0; i < headers.size();) {
                const auto j = headers.find("\r\n", i);
                const auto line = headers.substr(i, j - i);
                if (line.find_first_of("\r\n") != std::string::npos || line.find('\0') != std::string::npos) return false;
                if (!line.empty() && !curl_strnequal(line.c_str(), "Accept-Encoding:", 16) &&
                    !curl_strnequal(line.c_str(), "Range:", 6) && !curl_strnequal(line.c_str(), "Connection:", 11)) {
                    // 跨域跳转只传普通媒体请求头。鉴权、定制 Host 等留给原协议栈。
                    if (!curl_strnequal(line.c_str(), "User-Agent:", 11) && !curl_strnequal(line.c_str(), "Referer:", 8) &&
                        !curl_strnequal(line.c_str(), "Origin:", 7) && !curl_strnequal(line.c_str(), "Accept:", 7) &&
                        !curl_strnequal(line.c_str(), "Accept-Language:", 16) && !curl_strnequal(line.c_str(), "Sec-Fetch-Mode:", 15))
                        return false;
                    auto* next = curl_slist_append(reset.list, line.c_str());
                    if (!next) return false;
                    reset.list = next;
                }
                if (j == std::string::npos) break;
                i = j + 2;
            }
            for (size_t i = 0; i < cookies.size();) {
                const auto j = cookies.find('\n', i);
                const auto line = "Set-Cookie: " + cookies.substr(i, j - i);
                if (curl_easy_setopt(h, CURLOPT_COOKIELIST, line.c_str()) != CURLE_OK) return false;
                if (j == std::string::npos) break;
                i = j + 1;
            }
            const auto range = std::to_string(start) + "-" + std::to_string(start + length - 1);
            Transfer transfer{cancel, dst, start, size, size_t(length)};
            transfer.publish = publish;
            transfer.playback = playback;
#if LIBCURL_VERSION_NUM >= 0x075500
            if (curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "https")) return false;
#else
            if (curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS, long(CURLPROTO_HTTPS))) return false;
#endif
            // 只在本轨本会话短暂复用已校验的 CDN 落点，失败后由原 URL 回退。
            const bool cached = !slot.endpoint.empty() && std::chrono::steady_clock::now() < slot.until;
            if (curl_easy_setopt(h, CURLOPT_URL, cached ? slot.endpoint.c_str() : url.c_str()) ||
                curl_easy_setopt(h, CURLOPT_PROXY, "") ||
                curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L) || curl_easy_setopt(h, CURLOPT_MAXREDIRS, 4L) ||
                curl_easy_setopt(h, CURLOPT_HTTPHEADER, reset.list) || curl_easy_setopt(h, CURLOPT_RANGE, range.c_str()) ||
                curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L) || curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 4000L) ||
                curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L) || curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L) ||
                curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, Transfer::progress) ||
                curl_easy_setopt(h, CURLOPT_XFERINFODATA, &transfer) ||
                curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, Transfer::header) ||
                curl_easy_setopt(h, CURLOPT_HEADERDATA, &transfer) ||
                curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Transfer::write) ||
                curl_easy_setopt(h, CURLOPT_WRITEDATA, &transfer)) return false;
            const auto rc = curl_easy_perform(h);
            long status = 0;
            curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
            const auto expected = size ? length : std::min<int64_t>(length, transfer.discovered);
            const bool valid = rc == CURLE_OK && status == 206 && transfer.verified &&
                               transfer.received == size_t(expected);
            if (!valid) {
                if (rc != CURLE_ABORTED_BY_CALLBACK) slot.endpoint.clear();
            } else if (!cached) {
                char* effective = nullptr;
                if (!curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &effective) && effective &&
                    std::string_view(effective).substr(0, 8) == "https://" && url != effective) {
                    slot.endpoint = effective;
                    slot.until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                }
            }
#ifdef FLUX_SEEK_PROBE
            long opened = 0;
            curl_easy_getinfo(h, CURLINFO_NUM_CONNECTS, &opened);
            auto ms = [&](CURLINFO info) { double t = 0; curl_easy_getinfo(h, info, &t); return t * 1000; };
            const double dns = ms(CURLINFO_NAMELOOKUP_TIME), tcp = ms(CURLINFO_CONNECT_TIME);
            const double tls = ms(CURLINFO_APPCONNECT_TIME), first = ms(CURLINFO_STARTTRANSFER_TIME);
            const double total = ms(CURLINFO_TOTAL_TIME);
            std::printf("DASH_HTTP track=%s status=%ld rc=%d connects=%ld bytes=%zu valid=%d endpointHit=%d dnsMs=%.2f tcpMs=%.2f "
                        "tlsMs=%.2f ttfbMs=%.2f waitMs=%.2f downloadMs=%.2f totalMs=%.2f redirectMs=%.2f initial=%d slot=%zu phase=%s yielded=%d\n",
                        video ? "video" : "audio", status, int(rc), opened, transfer.received, valid, cached, dns,
                        std::max(0., tcp-dns), std::max(0., tls-tcp), first,
                        std::max(0., first-ms(CURLINFO_PRETRANSFER_TIME)), first ? total-first : 0., total,
                        ms(CURLINFO_REDIRECT_TIME), size == 0, index, playing ? "play" : !size ? "open" : "prepare", transfer.yielded);
#else
            (void)video;
#endif
            if (valid && !size) size = transfer.discovered;
            return valid;
        }
        return false;
    }
};
} // namespace FluxPlayer
#endif
