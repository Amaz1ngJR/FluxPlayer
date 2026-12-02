#version 330 core

// 全屏四边形顶点着色器：与 video.vert 完全一致，但单独成文件。
// 理由：video.vert 属于「视频源解码坐标」语义，present 阶段属于「离屏结果呈现」
// 语义，两者共用会让后续给某一边加变换（如 rect 纹理尺寸换算）时互相牵连。

layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoord;

out vec2 TexCoord;

void main()
{
    gl_Position = vec4(aPos, 1.0);
    TexCoord = aTexCoord;
}
