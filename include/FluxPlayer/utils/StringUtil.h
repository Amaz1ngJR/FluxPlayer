/**
 * @file StringUtil.h
 * @brief 轻量字符串工具：避免为一次比较引入平台专属函数
 */

#pragma once

namespace FluxPlayer {

/**
 * @brief ASCII 大小写不敏感比较
 *
 * 不使用 strcasecmp/_stricmp：两者在 MSVC 与 POSIX 上名字不同，为一次字符串
 * 比较引入平台分支不值得。仅处理 'A'-'Z'，非 ASCII 字节按原样比较。
 *
 * @param a,b 待比较的以 NUL 结尾字符串；任一为 nullptr 返回 false
 * @return 完全相等（忽略 ASCII 大小写）返回 true
 */
inline bool equalsIgnoreCaseAscii(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

} // namespace FluxPlayer
