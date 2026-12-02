#version 330 core

// 呈现阶段：把离屏合成结果画到默认帧缓冲。
// 几何（显示矩形）由 glViewport 决定，这里只负责三件事：
//   1) 按 uvRect 取子区域（fill 模式的中心裁切）
//   2) 在平坦区施加去色带抖动
//   3) 显式量化到 8-bit 并输出

out vec4 FragColor;
in vec2 TexCoord;

uniform sampler2D texVideo;

// fill 模式下的采样子矩形（左上原点）。其余模式为 (0,0,1,1)。
uniform vec4 uvRect;

// 截图缩放动画的透明度；正常播放恒为 1.0
uniform float alpha;

// 去色带强度，单位 LSB；0 表示关闭（preset=off 时必为 0）
uniform float ditherAmount;

// 每帧递增，用于让抖动量在时间上错位；静态帧不会因此闪烁
uniform float frameIndex;

// 离屏纹理尺寸，用于计算相邻像素步长
uniform vec2 srcSize;

/**
 * 8x8 Bayer 有序抖动矩阵，返回 [-0.5, 0.5]
 *
 * 用位运算递推生成而不内联 64 个常量：
 * M(2n) 由 4*M(n) + [[0,2],[3,1]] 构成，逐层取最高位即可。
 * 相比蓝噪纹理，Bayer 在暗场会留下轻微网格感，但不需要额外资源和采样。
 */
float bayer8(vec2 pixel)
{
    ivec2 p = ivec2(mod(pixel, 8.0));
    int v = 0;
    for (int i = 2; i >= 0; --i) {
        int xb = (p.x >> i) & 1;
        int yb = (p.y >> i) & 1;
        v = v * 4 + 2 * (xb ^ yb) + yb;
    }
    return (float(v) + 0.5) / 64.0 - 0.5;
}

void main()
{
    // 垂直翻转是必需的，不是补丁：
    // Resolve pass 沿用旧直出约定（屏幕顶部采样源纹理 v=0，抵消 FFmpeg 顶行在 v=0
    // 的事实），因此离屏靶面里 NDC 顶部对应纹理 v=1。呈现阶段再按 TexCoord.y
    // 直接采样就会把这次补偿翻回去，画面上下颠倒。
    vec2 uv = vec2(uvRect.x + TexCoord.x * uvRect.z,
                   uvRect.y + (1.0 - TexCoord.y) * uvRect.w);
    vec3 color = texture(texVideo, uv).rgb;

    if (ditherAmount > 0.0) {
        // 只在平坦区加抖动：边缘加抖动等于加噪点，观感比色带更糟。
        // 用与右、上邻域的最大通道差近似局部梯度，避免 4 次采样。
        vec2 texel = 1.0 / max(srcSize, vec2(1.0));
        vec3 right = texture(texVideo, uv + vec2(texel.x, 0.0)).rgb;
        vec3 up    = texture(texVideo, uv + vec2(0.0, texel.y)).rgb;
        float gradient = max(max(abs(color.r - right.r), abs(color.g - right.g)),
                             abs(color.b - right.b))
                       + max(max(abs(color.r - up.r), abs(color.g - up.g)),
                             abs(color.b - up.b));

        // 3/255：相邻像素差两个量化级以上就是「有内容」，不该抖动
        const float kFlatThreshold = 3.0 / 255.0;
        float flatness = 1.0 - smoothstep(kFlatThreshold * 0.5, kFlatThreshold, gradient);

        // 每帧用不同的取模偏移，让抖动量在时间上不固定在同一像素
        float phase = mod(frameIndex, 8.0);
        float noise = bayer8(gl_FragCoord.xy + vec2(phase * 3.0, phase * 5.0));
        color += flatness * noise * (ditherAmount / 255.0);
    }

    // 显式量化：不写这一步的话，驱动对默认帧缓冲的转换会把抖动量抹平
    vec3 quantized = floor(clamp(color, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
    FragColor = vec4(quantized, alpha);
}
