/**
 * @file DisplayGeometry.h
 * @brief 视频显示几何计算：比例模式 → 帧缓冲显示矩形与采样 uv 子矩形
 *
 * 这些计算刻意不依赖 OpenGL，也不依赖任何窗口系统：它们是纯函数，可以在没有
 * GL 上下文的进程里直接单测。渲染器只在拿到结果后把它翻译成 uniform。
 *
 * 坐标约定：
 * - DisplayRect 使用帧缓冲像素坐标，原点左下角（与 glViewport / gl_FragCoord 一致）。
 * - UvRect 使用 [0,1] 归一化纹理坐标，原点左上角（与 assets/shaders 下各顶点
 *   着色器的约定一致：NDC 的 y=+1 对应 v=0）。
 */

#pragma once

namespace FluxPlayer {

/**
 * @brief 视频显示比例模式
 */
enum class ViewportMode {
    Fit,      ///< 等比缩放到完整可见，四周留黑边（letterbox / pillarbox）
    Fill,     ///< 等比放大到铺满，超出部分裁掉（采样 uv 变成子矩形）
    Stretch,  ///< 非等比拉满整个帧缓冲；v0.9.8 及之前的行为
    Pixel     ///< 整数倍 1:1 缩放，用于逐像素检查画质
};

/**
 * @brief 归一化采样子矩形
 *
 * x/y 为左上角，w/h 为宽高比例。仅 Fill 模式会得到小于 1 的宽或高，其余模式
 * 恒为 (0,0,1,1)。渲染器用它把「帧缓冲内位置」换算成「源纹理采样位置」。
 */
struct UvRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 1.0f;
    float h = 1.0f;
};

/**
 * @brief 显示矩形（帧缓冲像素，左下原点）
 *
 * w 或 h 为 0 表示不可显示（输入尺寸非法），调用方应跳过绘制而不是画一个空矩形。
 */
struct DisplayRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

/**
 * @brief 一次几何计算的完整结果
 */
struct DisplayGeometry {
    DisplayRect rect;      ///< 视频内容在帧缓冲中的位置
    UvRect uv;             ///< 源纹理采样子矩形；Fill 时为子集
    bool resample = false; ///< 是否需要重采样（显示尺寸 != 源尺寸）；false 时缩放 pass 可整体跳过
};

/**
 * @brief 按比例模式计算显示几何
 *
 * 四种模式的差异：
 * - Fit：整幅画面可见，矩形小于帧缓冲，uv 为全图。
 * - Fill：矩形等于整个帧缓冲，uv 为中心裁切后的子集。
 *   Fill 不能靠 glViewport 实现：视口只能缩小画面塞进矩形，无法放大后再裁切。
 * - Stretch：矩形等于整个帧缓冲，uv 为全图，允许非等比。
 * - Pixel：按整数倍缩放，不足处留黑边；至少 1 倍，因此视频大于窗口时退化为 Fit。
 *
 * 取整策略：宽高用四舍五入并夹紧到帧缓冲尺寸，保证 Fit/Pixel 绝不会越过边界
 * （越界会让边缘采样到相邻黑边像素）。居中时余数留在右侧与上方，最多 1 像素
 * 不对称。
 *
 * @param mode    比例模式
 * @param videoW  视频帧宽度（像素），<= 0 视为非法
 * @param videoH  视频帧高度（像素），<= 0 视为非法
 * @param fbW     帧缓冲宽度（像素），<= 0 视为非法
 * @param fbH     帧缓冲高度（像素），<= 0 视为非法
 * @return 几何结果；输入非法时 rect.w 与 rect.h 均为 0
 */
DisplayGeometry computeDisplayGeometry(ViewportMode mode,
                                       int videoW, int videoH,
                                       int fbW, int fbH);

/**
 * @brief 在显示矩形上叠加缩放与位移动画（截图效果的缩小飞入）
 *
 * 变换作用在比例模式算出的矩形上，而不是整个帧缓冲：offset 为 0 时保留原有
 * 留边位置，否则 fit 模式做一次动画会把画面从居中拽到左上角。
 * 与比例模式共用同一套夹紧规则，结果保证不越出帧缓冲。
 *
 * @param base    比例模式给出的显示矩形
 * @param scale   缩放倍率（1.0 表示不缩放）
 * @param offsetX 水平定位，0 = 保持原位，1 = 移到右侧空白尽头
 * @param offsetY 垂直定位，0 = 保持原位，1 = 移到上方空白尽头
 * @param fbWidth,fbHeight 帧缓冲尺寸
 */
DisplayRect applyFrameTransform(const DisplayRect& base,
                                float scale, float offsetX, float offsetY,
                                int fbWidth, int fbHeight);

/**
 * @brief 比例模式名称（配置值与日志用）
 * @return 稳定的英文标识，如 "fit"；未知值返回 "fit"
 */
const char* viewportModeName(ViewportMode mode);

/**
 * @brief 解析比例模式名称
 * @param name 配置中的字符串，允许大小写差异
 * @param out  解析结果；仅在返回 true 时写入
 * @return 名称合法返回 true
 */
bool parseViewportMode(const char* name, ViewportMode& out);

} // namespace FluxPlayer
