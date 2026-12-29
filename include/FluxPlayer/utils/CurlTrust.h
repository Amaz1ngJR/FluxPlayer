#pragma once

#include <curl/curl.h>

namespace FluxPlayer {

// MSYS2 的 libcurl 按 DLL 位置查找 ../etc/ssl/certs/ca-bundle.crt。
// 安装版没有该目录，用 Windows 证书库验证服务器，保留证书和主机名校验。
inline CURLcode configureCurlTrust(CURL* handle) {
#if defined(_WIN32) && defined(CURLSSLOPT_NATIVE_CA)
    const auto result = curl_easy_setopt(handle, CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
    if (result != CURLE_OK) return result;
    return curl_easy_setopt(handle, CURLOPT_CAINFO, static_cast<const char*>(nullptr));
#else
    (void)handle;
    return CURLE_OK;
#endif
}

} // namespace FluxPlayer
