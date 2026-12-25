#pragma once

#include <string>
#include <vector>

namespace FluxPlayer {

/** 本地 UTF-8 路径；加载后可按任意播放时间查询，无需在 Seek 时刷新。 */
class ExternalSubtitle {
public:
    static bool isSupportedFile(const std::string& path);
    static std::string findSidecar(const std::string& mediaPath);

    /** 同步加载；失败不影响已加载的字幕。 */
    bool load(const std::string& path);
    std::string textAt(double seconds) const;
    void clear() { m_cues.clear(); }
    bool empty() const { return m_cues.empty(); }

private:
    struct Cue {
        double start;
        double end;
        double maxEnd; // 从首条到本条的最晚结束时间，用于跳过已过期的区间
        std::string text;
    };
    std::vector<Cue> m_cues;
};

} // namespace FluxPlayer
