#version 450
#extension GL_GOOGLE_include_directive : require
// Crowd impostors (crowd_imp.vert): the atlas texel (nearest) — its normal turned into the world, its color the
// agent's for that (part, slot) like the meshes' — lit by the view (view.glsl) with the Solid view's shadow.
layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in uvec2 v_tile;
layout(location = 2) in vec3 v_wpos;
layout(location = 3) flat in uint v_agent;
layout(location = 4) flat in vec2 v_frame;

layout(std430, set = 1, binding = 1) readonly buffer Inst { vec4 g_inst[]; };
layout(std430, set = 1, binding = 3) readonly buffer Atlas { uint g_atlas[]; };  // crowd_impostor.c's texels
layout(std430, set = 1, binding = 4) readonly buffer Table { vec4 g_table[]; };  // per color: base (linear), tint index

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 eye;
    uvec4 atlas;
    vec4 card;
} pc;

#include "view.glsl"

layout(location = 0) out vec4 out_color;

vec3 unpack_color(uint p) { return vec3(float(p & 1023u), float((p >> 10) & 1023u), float((p >> 20) & 1023u)) / 1023.0 * 2.0; }

void main() {
    uint tw = pc.atlas.x, th = pc.atlas.y;
    uint ix = min(uint(v_uv.x * float(tw)), tw - 1u), iy = min(uint(v_uv.y * float(th)), th - 1u);
    uint t = g_atlas[(v_tile.y * th + iy) * pc.atlas.z + v_tile.x * tw + ix];
    if ((t >> 24) < 128u) discard;
    vec2 e = vec2(float(t & 255u), float((t >> 8) & 255u)) / 255.0 * 2.0 - 1.0;
    vec3 na = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    if (na.z < 0.0) na.xy = (1.0 - abs(na.yx)) * vec2(na.x >= 0.0 ? 1.0 : -1.0, na.y >= 0.0 ? 1.0 : -1.0);
    na = normalize(na);
    float ch = cos(v_frame.y), sh = sin(v_frame.y); // agent space -> world (the heading)
    vec3 n = normalize(vec3(na.x * ch - na.y * sh, na.x * sh + na.y * ch, na.z));
    vec4 tb = g_table[(t >> 16) & 255u];
    uint base = v_agent * 9u;
    uint ti = uint(tb.w + 0.5);
    vec3 col;
    if (ti < 8u) {
        vec4 tv = g_inst[base + 7u + ti / 4u];
        col = unpack_color(floatBitsToUint(tv[ti % 4u]));
    } else { // the slot's color with the type's tint (hue turn, then value)
        vec4 b = g_inst[base + 1u], c = g_inst[base + 2u];
        float ang = c.x * 6.2831853, co = cos(ang), si = sin(ang), kk = (1.0 - co) / 3.0, qq = sqrt(1.0 / 3.0) * si;
        mat3 rot = mat3(co + kk, kk + qq, kk - qq, kk - qq, co + kk, kk + qq, kk + qq, kk - qq, co + kk);
        col = max(rot * tb.rgb * b.w, vec3(0.0));
    }
    vec3 basec = vd.mode.x == 3 ? col : pow(max(col, vec3(0.0)), vec3(1.0 / 2.2));
    vec3 c = shade_surface(basec, n, 0.0, 0.5, 0);
    if (vd.params.y > 0.0) {
        vec4 sp = vd.shadow_mat * vec4(v_wpos + n * vd.shadow_dir.w, 1.0);
        vec3 sc = sp.xyz / sp.w;
        if (all(lessThan(abs(sc.xy), vec2(1.0))) && sc.z > 0.0 && sc.z < 1.0)
            c *= mix(1.0 - vd.params.y, 1.0, texture(shadow_map, vec3(sc.xy * 0.5 + 0.5, sc.z - 0.002)));
    }
    out_color = vec4(c, 1.0);
}
