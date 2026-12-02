#version 450
// Reference images (renderer_refimage.c): a quad from four clip-space corners (image UVs (0,0), (1,0), (1,1), (0,1)),
// drawn as a strip without vertex input.

layout(push_constant) uniform PC {
    vec4 corner[4]; // clip space
    vec4 color;     // tint and opacity
} pc;

layout(location = 0) out vec2 v_uv;

void main() {
    const int order[4] = int[4](0, 1, 3, 2);
    const vec2 uvs[4] = vec2[4](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
    int c = order[gl_VertexIndex & 3];
    v_uv = uvs[c];
    gl_Position = pc.corner[c];
}
