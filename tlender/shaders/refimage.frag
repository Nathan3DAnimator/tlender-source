#version 450
// Reference images: the image (row 0 is its bottom: UVs sample it directly) times the tint, with its opacity.

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(push_constant) uniform PC {
    vec4 corner[4];
    vec4 color;
} pc;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 c = texture(tex, v_uv) * pc.color;
    if (c.a <= 0.002) discard;
    out_color = c;
}
