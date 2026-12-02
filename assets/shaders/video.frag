#version 330 core

// Resolve 阶段：YUV → RGB → （HDR 时）线性化 → 色域映射 → 色调映射 → 显示编码。
//
// 设计要点：
// - 矩阵系数、量化范围偏移全部由 CPU 算好传入，着色器里没有 601/709/2020 分支，
//   新增矩阵只需在 ColorInfo.cpp 的表里加一行。
// - SDR（trcKind=0）不线性化、不做曲线，输出与 v0.9.8 逐像素一致；这条是
//   preset=off 可信的前提，改动前请先确认不会引入任何乘法顺序差异。
// - 色调映射放在 Resolve 而不是独立 pass：曲线与色域都是逐像素运算，放进这里
//   可以少一次全屏绘制和一张显示尺寸的中间纹理；缩放仍在显示域进行。

out vec4 FragColor;
in vec2 TexCoord;

// YUV 纹理
// YUV420P：texY = Y，texU = U，texV = V（均单通道 GL_RED）
// NV12：   texY = Y，texU = UV 交错（GL_RG8），texV 不使用
uniform sampler2D texY;
uniform sampler2D texU;
uniform sampler2D texV;
uniform int isNV12;
// D3D11：与 Y 共用纹理，UV 在 G/B 通道的左上子区域。
uniform vec2 packedUVSize;
// 色度平面单像素的 uv 步长，用于 4 tap 上采样
uniform vec2 chromaTexel;

// YCbCr→RGB 系数，每行一个输出通道，按 (y, u, v) 排列
uniform vec3 rowR;
uniform vec3 rowG;
uniform vec3 rowB;

// 量化范围：y' = (y + yBias) * yScale；色度先减 0.5 再乘 uvScale
uniform float yScale;
uniform float yBias;
uniform float uvScale;

// 传递函数：0 = SDR（不线性化），1 = PQ，2 = HLG
uniform int trcKind;
// 色度精细上采样：0 = 双线性，1 = 4 tap（降低高饱和边缘的色块阶梯）
uniform int chromaSharp;

// 色调映射参数（是否需要映射由 trcKind 决定：trcKind=0 即不做任何曲线）
uniform float targetPeakNits;    // 映射后保留的峰值亮度
uniform float outputGamma;       // 显示编码 gamma
// 色域映射：BT.2020 → BT.709，线性光下做
uniform int gamutMap;
uniform vec3 gamutR;
uniform vec3 gamutG;
uniform vec3 gamutB;

// Grade 阶段（色温 / 输出 gamma / 饱和度）。gradeEnabled=0 时整段跳过，
// 三项默认值下输出与不做任何处理完全一致。
uniform int gradeEnabled;
uniform vec3 tempGain;
uniform float gammaExponent;   // 2.2 / 目标 gamma，默认 1.0
uniform float saturation;

uniform float brightness;
uniform float alpha;

/**
 * SMPTE ST 2084 (PQ) 的 EOTF，返回 100 nits 为单位的线性亮度
 *
 * 归一化约定：1.0 = 100 nits，SDR 白点正好是 1.0，这样曲线参数可以用
 * 「目标峰值 / 100」直接表达，不必在每个常数里带 10000。
 */
vec3 pqToLinear(vec3 e) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;

    vec3 e2 = pow(max(e, vec3(0.0)), vec3(1.0 / m2));
    vec3 num = max(e2 - vec3(c1), vec3(0.0));
    vec3 den = max(c2 - c3 * e2, vec3(1e-6));
    // 归一化到 10000 nits，再换算成 100 nits 单位
    return pow(num / den, vec3(1.0 / m1)) * 100.0;
}

/**
 * ARIB STD-B67 (HLG) 的逆 OETF + OOTF
 *
 * OOTF 用 gamma 1.2 的系统参考值：HLG 没有绝对亮度，按 1000 nits 峰值显示时
 * 系统 gamma 约为 1.2。归一化同样是 1.0 = 100 nits。
 */
vec3 hlgToLinear(vec3 e) {
    const float a = 0.17883277;
    const float b = 1.0 - 4.0 * a;
    const float c = 0.5 - a * log(4.0 * a);

    vec3 scene = mix(e * e / 3.0, (exp((e - vec3(c)) / a) + vec3(b)) / 12.0,
                     step(vec3(0.5), e));
    return pow(max(scene, vec3(0.0)), vec3(1.2)) * 10.0;
}

/**
 * 肩部压缩色调映射
 *
 * 目标峰值以下保持线性（不动中间调），超出部分用指数肩部压到 1.0。相比 Reinhard
 * 全区间压缩，这样做不会让 SDR 级别的亮度整体变暗——这是「HDR 片看着灰」的
 * 常见原因。
 */
vec3 toneMap(vec3 linearNits100, float peakNits) {
    const float knee = 0.8;
    vec3 x = max(linearNits100, vec3(0.0)) / max(peakNits / 100.0, 1e-3);
    vec3 over = max(x - vec3(knee), vec3(0.0));
    vec3 shoulder = vec3(knee) + (1.0 - knee) * (1.0 - exp(-over / (1.0 - knee)));
    return mix(x, shoulder, step(vec3(knee), x));
}

vec2 sampleNV12(vec2 uv) {
    if (packedUVSize.x > 0.0) {
        // 夹到色度区域的像素中心，避免双线性采样混入区域外数据。
        vec2 pixel = clamp(uv * packedUVSize, vec2(0.5), packedUVSize - vec2(0.5));
        return texture(texU, pixel / vec2(textureSize(texU, 0))).gb;
    }
    return texture(texU, uv).rg;
}

/** 取色度：根据是否 NV12 与是否精细上采样选择采样方式 */
vec2 sampleChroma() {
    if (chromaSharp == 0) {
        return (isNV12 == 1) ? sampleNV12(TexCoord)
                             : vec2(texture(texU, TexCoord).r, texture(texV, TexCoord).r);
    }
    // 4 tap：在 4:2:0 网格上取四邻域再平均，等价一次轻微的 Catmull-Rom 近似。
    // 直接双线性拉 1/4 分辨率色度会在高饱和边缘出现明显色块阶梯。
    vec2 o = chromaTexel * 0.5;
    if (isNV12 == 1) {
        return (sampleNV12(TexCoord + vec2(-o.x, -o.y))
              + sampleNV12(TexCoord + vec2( o.x, -o.y))
              + sampleNV12(TexCoord + vec2(-o.x,  o.y))
              + sampleNV12(TexCoord + vec2( o.x,  o.y))) * 0.25;
    }
    return vec2(
        (texture(texU, TexCoord + vec2(-o.x, -o.y)).r
       + texture(texU, TexCoord + vec2( o.x, -o.y)).r
       + texture(texU, TexCoord + vec2(-o.x,  o.y)).r
       + texture(texU, TexCoord + vec2( o.x,  o.y)).r) * 0.25,
        (texture(texV, TexCoord + vec2(-o.x, -o.y)).r
       + texture(texV, TexCoord + vec2( o.x, -o.y)).r
       + texture(texV, TexCoord + vec2(-o.x,  o.y)).r
       + texture(texV, TexCoord + vec2( o.x,  o.y)).r) * 0.25);
}

void main()
{
    float y = texture(texY, TexCoord).r;
    vec2 chroma = (sampleChroma() - vec2(0.5)) * uvScale;
    float u = chroma.x;
    float v = chroma.y;

    // 量化范围：limited 时 Y 为 [16,235]、Cb/Cr 为 [16,240]；full 时 yScale=1、yBias=0
    y = (y + yBias) * yScale;

    vec3 rgb = vec3(dot(rowR, vec3(y, u, v)),
                    dot(rowG, vec3(y, u, v)),
                    dot(rowB, vec3(y, u, v)));

    if (trcKind != 0) {
        // HDR：先到线性光，再做色域映射与色调映射，最后回到显示编码
        vec3 linearRgb = (trcKind == 1) ? pqToLinear(rgb) : hlgToLinear(rgb);

        if (gamutMap == 1) {
            linearRgb = vec3(dot(gamutR, linearRgb),
                             dot(gamutG, linearRgb),
                             dot(gamutB, linearRgb));
        }
        linearRgb = max(linearRgb, vec3(0.0));

        rgb = toneMap(linearRgb, targetPeakNits);
        // HDR 统一按 2.2 做显示编码；用户改 gamma 时由下面的 Grade 阶段
        // 用 2.2/目标值 的指数修正，两者相乘正好等于 1/目标值。
        rgb = pow(clamp(rgb, 0.0, 1.0), vec3(1.0 / max(outputGamma, 1e-3)));
    }

    if (gradeEnabled == 1) {
        // 白平衡 → 输出 gamma → 饱和度。
        // 饱和度放在 gamma 编码之后：在感知均匀的域里做，暗部不会突然掉色。
        rgb *= tempGain;
        rgb = pow(clamp(rgb, 0.0, 1.0), vec3(gammaExponent));
        float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
        rgb = mix(vec3(luma), rgb, saturation);
    }

    FragColor = vec4(clamp(rgb * brightness, 0.0, 1.0), alpha);
}
