#version 330 core

// 可分离缩放：水平与垂直共用同一个着色器，用 dir 选择作用轴。
// 两 pass 的理由：Lanczos3 是二维可分离核，先横后竖与一次二维采样等价，
// 但采样数从 N² 降到 2N（1080p 下 12 tap 时是 24 次 vs 144 次）。

out vec4 FragColor;
in vec2 TexCoord;

uniform sampler2D texSrc;

// 本次 pass 的输入尺寸与输出尺寸（像素）
uniform vec2 srcSize;
uniform vec2 dstSize;

// 0 = 水平方向，1 = 垂直方向；另一个方向是恒等映射
uniform int dir;

// 有效采样数，由 CPU 按缩放比算出（4 ~ 12）
uniform int tapCount;

// 当前方向的缩放比 = srcSize / dstSize，>=1 表示缩小
uniform float ratio;

// 0 = Catmull-Rom（双三次），1 = Lanczos3
uniform int kernel;

const float kPi = 3.141592653589793;

/**
 * Catmull-Rom 三次核，支撑半径 2
 *
 * 相比 Lanczos 少一次振铃，代价是高频保留弱一点；4 个 tap 就能覆盖，
 * 是「不想看振铃又不想付 Lanczos 的采样数」时的中间档。
 */
float catmullRom(float x) {
    x = abs(x);
    if (x < 1.0) return (1.5 * x - 2.5) * x * x + 1.0;
    if (x < 2.0) return ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0;
    return 0.0;
}

/**
 * Lanczos3：sinc(x) * sinc(x/3)，支撑半径 3
 *
 * 保留高频最狠，代价是强边缘会出现轻微振铃（暗边/亮边）。放大缩小的观感
 * 通常优于双三次，因此默认档用它。
 */
float lanczos3(float x) {
    x = abs(x);
    if (x < 1e-5) return 1.0;
    if (x >= 3.0) return 0.0;
    float px = kPi * x;
    return (sin(px) / px) * (sin(px / 3.0) / (px / 3.0));
}

void main() {
    vec2 uv = TexCoord;

    // 输出像素索引 → 源像素中心坐标。
    // 缩小时 ratio > 1，核被拉宽（等价低通），避免出现摩尔纹和闪烁；
    // 放大时核保持 1 源像素间距，避免过度平滑。
    float coord = (dir == 0) ? uv.x * dstSize.x : uv.y * dstSize.y;
    float center = (coord + 0.5) * ratio;

    // 采样间距同样随缩放比拉伸：最多半个输出像素一个 tap，保证不欠采样。
    float stepSize = max(1.0, ratio * 0.5);
    // 变量不能叫 half：GLSL 3.30 把 half 保留给未来类型（half float），
    // 用作标识符在严格编译器上会直接编译失败。
    int halfTaps = tapCount / 2;
    float start = center - (float(halfTaps) - 0.5) * stepSize;

    vec4 sum = vec4(0.0);
    float weightSum = 0.0;

    for (int i = 0; i < tapCount; ++i) {
        float pos = start + float(i) * stepSize;   // 源像素坐标
        float distance = (pos - center) / ratio;   // 换算回输出空间距离，决定核值
        float weight = (kernel == 1) ? lanczos3(distance) : catmullRom(distance);

        vec2 tapUv = uv;
        if (dir == 0) tapUv.x = pos / srcSize.x;
        else          tapUv.y = pos / srcSize.y;

        sum += texture(texSrc, tapUv) * weight;
        weightSum += weight;
    }

    // 权重和归一化：边界处落在核外的 tap 权重为 0，不归一化会让画面四周发暗。
    FragColor = (weightSum > 1e-5) ? sum / weightSum : texture(texSrc, uv);
}
