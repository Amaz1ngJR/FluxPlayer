/**
 * @file ColorInfo.h
 * @brief 色彩描述：矩阵 / 量化范围 / 传递函数 / 原色 / 峰值亮度
 *
 * 这些值决定「YUV 码值如何变成显示光」。过去它们散落在 Player 的 if-else 与
 * 着色器的三分支里，且只覆盖了矩阵与范围；传递函数与原色完全没读，导致 PQ/HLG
 * 片源被当 SDR 处理，高光直接压成纯白。
 *
 * 本头文件只定义 POD 与纯计算（矩阵系数），解析 FFmpeg 帧的逻辑在 .cpp 里，
 * 因此这里只前向声明 FFmpeg 结构体，不引入其头文件。
 */

#pragma once

struct AVFrame;
struct AVCodecParameters;

namespace FluxPlayer {

/**
 * @brief YCbCr → RGB 使用的矩阵（ITU-R BT.601 / BT.709 / BT.2020 非恒定亮度）
 */
enum class ColorMatrix {
    Bt601,
    Bt709,
    Bt2020
};

/**
 * @brief 传递函数（光电转换特性的逆）
 *
 * Sdr 覆盖 BT.709 / SMPTE 170M / 未指定：这类源已经是显示编码，不做线性化，
 * 保持与旧版本逐像素一致；线性化只在需要色调映射时才做。
 */
enum class TransferFunc {
    Sdr,
    Pq,   ///< SMPTE ST 2084，HDR10
    Hlg   ///< ARIB STD-B67，HLG
};

/**
 * @brief 原色三角形，决定是否需要色域映射
 */
enum class ColorPrimaries {
    Bt709,
    Bt2020,
    DciP3,
    Unspecified
};

/**
 * @brief 一帧的完整色彩描述
 */
struct ColorInfo {
    ColorMatrix matrix = ColorMatrix::Bt709;
    bool fullRange = false;
    TransferFunc trc = TransferFunc::Sdr;
    ColorPrimaries primaries = ColorPrimaries::Bt709;
    /// PQ/HLG 的峰值亮度（nits）。来自 mastering display 元数据，缺省 1000。
    float peakNits = 1000.0f;

    /** @brief 是否是需要色调映射的高动态范围内容 */
    bool isHdr() const { return trc != TransferFunc::Sdr; }

    /**
     * @brief 是否需要色域映射
     *
     * BT.2020 源在 BT.709 显示器上必须做转换，否则高饱和色会整体偏色；
     * DCI-P3 在桌面场景下按 BT.709 近似处理（差异小于一次量化误差）。
     */
    bool needsGamutMap() const {
        return primaries == ColorPrimaries::Bt2020;
    }
};

/**
 * @brief 从解码帧解析色彩描述
 *
 * 取值优先级：帧字段 → 编码参数 → 分辨率启发式（HD 及以上按 BT.709）。
 * 分辨率启发式只在两者都未指定时使用，与旧版本行为一致。
 *
 * @param frame      解码帧；可为 nullptr（此时只用编码参数与启发式）
 * @param params     编码参数；可为 nullptr
 * @param frameWidth 帧宽度，用于启发式判断
 * @return 解析结果；任何字段缺失都不会失败，只会取缺省值
 */
ColorInfo resolveColorInfo(const AVFrame* frame, const AVCodecParameters* params,
                           int frameWidth);

/**
 * @brief 取 YCbCr→RGB 的系数，按行返回
 * @param matrix 矩阵类型
 * @param out    9 个 float，依次为 R=(y,u,v)、G=(y,u,v)、B=(y,u,v)
 *
 * 放在 CPU 侧计算的理由：着色器里三个分支虽然逐片段同值、发散代价为零，但
 * 每帧要重算三次常量；更重要的是新增 BT.2100 非恒定亮度、SMPTE 240M 时
 * 只需加一行表，不用再改着色器。
 */
void yuvMatrixRows(ColorMatrix matrix, float out[9]);

/**
 * @brief 色温对应的 RGB 增益
 * @param kelvin 目标色温，收敛到 4000 ~ 10000 K
 * @param out    三个通道增益，6500 K 时恒为 (1,1,1)
 *
 * 用 Tanner Helland 的黑体近似公式算出各通道亮度，再以 6500 K 为基准归一化。
 * 归一化这一步是必须的：否则「色温 6500」也会整体改变亮度，用户会以为画面变暗
 * 而不是色温没动。
 *
 * 在显示域按通道相乘使用：白平衡物理上应在线性光下做，但显示域增益是绝大多数
 * 播放器的实际做法，且可视化调参的直觉与此一致；对 SDR 内容的差异不可见。
 */
void temperatureGains(float kelvin, float out[3]);

} // namespace FluxPlayer
