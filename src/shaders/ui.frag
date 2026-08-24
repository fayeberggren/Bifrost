#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTextureCoordinate;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D textureAtlas;
layout(constant_id = 0) const bool premultipliedOutput = false;

void main()
{
    outColor = texture(textureAtlas, fragTextureCoordinate) * fragColor;
    if (premultipliedOutput) {
        outColor.rgb *= outColor.a;
    }
}
