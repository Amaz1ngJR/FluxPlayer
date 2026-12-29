#include "FluxPlayer/subtitle/Danmaku.h"
#include "FluxPlayer/utils/CurlTrust.h"
#include "FluxPlayer/utils/Logger.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <memory>

namespace FluxPlayer::Danmaku {
namespace {
size_t appendResponse(char* data, size_t size, size_t count, void* opaque) {
    auto& body = *static_cast<std::string*>(opaque);
    if (!size || count > (maxBytes - body.size()) / size) return 0;
    body.append(data, size * count);
    return size * count;
}

// Fixed HTTPS endpoints only. No page query string, cookies or redirects.
std::string fetch(const std::string& url, const std::atomic_bool& cancel) {
    static const bool initialized = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    if (!initialized || cancel.load()) return {};
    std::string body;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy(curl_easy_init(), curl_easy_cleanup);
    std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    auto* h = easy.get();
    if (!h || !multi) return {};
    if (const auto result = configureCurlTrust(h); result != CURLE_OK) {
        LOG_WARN(std::string("Danmaku: TLS setup failed: ") + curl_easy_strerror(result));
        return {};
    }
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 4000L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 12000L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "Mozilla/5.0");
    curl_easy_setopt(h, CURLOPT_REFERER, "https://www.bilibili.com/");
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, appendResponse);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &body);
    if (curl_multi_add_handle(multi.get(), h) != CURLM_OK) return {};
    int running = 1;
    while (!cancel.load() && curl_multi_perform(multi.get(), &running) == CURLM_OK && running) {
        int fds;
        if (curl_multi_wait(multi.get(), nullptr, 0, 50, &fds) != CURLM_OK) break;
    }
    int remaining;
    const auto* msg = curl_multi_info_read(multi.get(), &remaining);
    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    const auto result = msg && msg->msg == CURLMSG_DONE ? msg->data.result : CURLE_FAILED_INIT;
    curl_multi_remove_handle(multi.get(), h);
    if (cancel.load()) return {};
    if (result != CURLE_OK || status != 200) {
        LOG_WARN("Danmaku: request failed, curl=" + std::to_string(result) +
                 " (" + curl_easy_strerror(result) + "), HTTP=" + std::to_string(status));
        return {};
    }
    return body;
}
} // namespace

std::optional<Comments> load(const Source& source, std::atomic_bool& cancel) {
    if (!source.file.empty()) {
        namespace fs = std::filesystem;
        const auto path = fs::u8path(source.file);
        std::error_code ec;
        if (!fs::is_regular_file(fs::symlink_status(path, ec))) return {};
        const auto size = fs::file_size(path, ec);
        if (ec || !size || size > maxBytes) return {};
        std::string data(size, '\0');
        std::ifstream input(path, std::ios::binary);
        if (!input.read(data.data(), size) || input.peek() != EOF) return {};
        return parseXml(data);
    }

    if (source.videoId.empty() || !source.part) return {};
    const auto query = source.videoId.compare(0, 2, "BV") == 0
        ? "bvid=" + source.videoId : "aid=" + source.videoId.substr(2);
    const auto pages = nlohmann::json::parse(
        fetch("https://api.bilibili.com/x/player/pagelist?" + query, cancel), nullptr, false);
    if (!pages.is_object() || !pages.contains("code") || pages["code"] != 0 ||
        !pages.contains("data") || !pages["data"].is_array()) return {};
    for (const auto& page : pages["data"]) {
        if (!page.contains("page") || page["page"] != source.part ||
            !page.contains("cid") || !page["cid"].is_number_unsigned()) continue;
        const auto cid = page["cid"].get<uint64_t>();
        if (!cid) return {};
        auto comments = parseXml(fetch("https://comment.bilibili.com/" + std::to_string(cid) + ".xml", cancel));
        if (comments) LOG_INFO("Danmaku: loaded " + std::to_string(comments->size()) +
                               " comments for part " + std::to_string(source.part));
        return comments;
    }
    return {};
}
} // namespace FluxPlayer::Danmaku
