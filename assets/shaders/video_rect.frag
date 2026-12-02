#version 330 core

// macOS VideoToolbox 的 IOSurface 通过 CGLTexImageIOSurface2D 映射为矩形纹理，
// 必须用 sampler2DRect（像素坐标）采样。
//
// 除了纹理类型与坐标换算，色彩处理与 video.frag 完全一致：同样的矩阵系数、
// 同样支持 PQ/HLG、同样的肩部色调映射。两条路径的差异只在采样，不在色彩。

out vec4 FragColor;
in vec2 TexCoord;

uniform sampler2DRect texY;
uniform sampler2DRect texUV;
uniform vec2 textureSizeY;
uniform vec2 textureSizeUV;

uniform vec3 rowR;
uniform vec3 rowG;
uniform vec3 rowB;

uniform float yScale;
uniform float yBias;
uniform float uvScale;

uniform int trcKind;
uniform int chromaSharp;

uniform float targetPeakNits;
uniform float outputGamma;
uniform int gamutMap;
uniform vec3 gamutR;
uniform vec3 gamutG;
uniform vec3 gamutB;

uniform int gradeEnabled;
uniform vec3 tempGain;
uniform float gammaExponent;
uniform float saturation;

uniform float brightness;
uniform float alpha;

vec3 pqToLinear(vec3 e) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;

    vec3 e2 = pow(max(e, vec3(0.0)), vec3(1.0 / m2));
    vec3 num = max(e2 - vec3(c1), vec3(0.0));
    vec3 den = max(c2 - c3 * e2, vec3(1e-6));
    return pow(num / den, vec3(1.0 / m1)) * 100.0;
}

vec3 hlgToLinear(vec3 e) {
    const float a = 0.17883277;
    const float b = 1.0 - 4.0 * a;
    const float c = 0.5 - a * log(4.0 * a);

    vec3 scene = mix(e * e / 3.0, (exp((e - vec3(c)) / a) + vec3(b)) / 12.0,
                     step(vec3(0.5), e));
    return pow(max(scene, vec3(0.0)), vec3(1.2)) * 10.0;
}

vec3 toneMap(vec3 linearNits100, float peakNits) {
    const float knee = 0.8;
    vec3 x = max(linearNits100, vec3(0.0)) / max(peakNits / 100.0, 1e-3);
    vec3 over = max(x - vec3(knee), vec3(0.0));
    vec3 shoulder = vec3(knee) + (1.0 - knee) * (1.0 - exp(-over / (1.0 - knee)));
    return mix(x, shoulder, step(vec3(knee), x));
}

/** 矩形纹理用像素坐标采样，色度步长直接是 0.5 像素 */
vec2 sampleChroma() {
    vec2 pixel = TexCoord * textureSizeUV;
    if (chromaSharp == 0) {
        return texture(texUV, pixel).rg;
    }
    vec2 o = vec2(0.5);
    return (texture(texUV, pixel + vec2(-o.x, -o.y)).rg
          + texture(texUV, pixel + vec2( o.x, -o.y)).rg
          + texture(texUV, pixel + vec2(-o.x,  o.y)).rg
          + texture(texUV, pixel + vec2( o.x,  o.y)).rg) * 0.25;
}

void main()
{
    float y = texture(texY, TexCoord * textureSizeY).r;
    vec2 chroma = (sampleChroma() - vec2(0.5)) * uvScale;
    float u = chroma.x;
    float v = chroma.y;

    y = (y + yBias) * yScale;

    vec3 rgb = vec3(dot(rowR, vec3(y, u, v)),
                    dot(rowG, vec3(y, u, v)),
                    dot(rowB, vec3(y, u, v)));

    if (trcKind != 0) {
        vec3 linearRgb = (trcKind == 1) ? pqToLinear(rgb) : hlgToLinear(rgb);
        if (gamutMap == 1) {
            linearRgb = vec3(dot(gamutR, linearRgb),
                             dot(gamutG, linearRgb),
                             dot(gamutB, linearRgb));
        }
        linearRgb = max(linearRgb, vec3(0.0));
        rgb = toneMap(linearRgb, targetPeakNits);
        rgb = pow(clamp(rgb, 0.0, 1.0), vec3(1.0 / max(outputGamma, 1e-3)));
    }

    if (gradeEnabled == 1) {
        rgb *= tempGain;
        rgb = pow(clamp(rgb, 0.0, 1.0), vec3(gammaExponent));
        float luma = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
        rgb = mix(vec3(luma), rgb, saturation);
    }

    FragColor = vec4(clamp(rgb * brightness, 0.0, 1.0), alpha);
}
