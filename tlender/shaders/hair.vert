#version 450
// Hair strands of the viewport (hair_gpu.c): line segments read from the points hair.comp wrote (segs + 1 per strand),
// every `step`-th point (the level of detail), colored per strand in the hair's surface material modes.

layout(std430, set = 0, binding = 0) readonly buffer Pts { float pts[]; };
layout(std430, set = 0, binding = 1) readonly buffer Cols { float cols[]; }; // rgb per strand (hair_shade_viewport)

// As mesh.vert: n0..n2 the normal matrix (.w the light direction); color.a = segments + 256 * step (+ 65536: the
// strands' own colors).
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec3 v_tan;
layout(location = 1) out float v_t;
layout(location = 2) out vec3 v_col;

vec3 load(uint i) { return vec3(pts[3u * i], pts[3u * i + 1u], pts[3u * i + 2u]); }

void main() {
    uint packed = uint(pc.color.a + 0.5);
    uint segs = packed & 255u, step = max((packed >> 8u) & 255u, 1u);
    uint drawn = max(segs / step, 1u);
    uint vid = uint(gl_VertexIndex);
    uint seg = vid >> 1u, end = vid & 1u;
    uint strand = seg / drawn, k = seg % drawn;
    uint j = min((k + end) * step, segs);
    uint base = strand * (segs + 1u);
    vec3 p = load(base + j);
    vec3 a = load(base + (j > 0u ? j - 1u : 0u)), b = load(base + min(j + 1u, segs));
    v_tan = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * (b - a);
    v_t = float(j) / float(max(segs, 1u));
    v_col = (packed & 65536u) != 0u ? vec3(cols[3u * strand], cols[3u * strand + 1u], cols[3u * strand + 2u]) : pc.color.rgb;
    gl_Position = pc.mvp * vec4(p, 1.0);
}
