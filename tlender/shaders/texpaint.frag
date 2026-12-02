#version 450
#extension GL_GOOGLE_include_directive : require

// The Texture Paint mode's mesh (texgpu.c): the texture set's channels straight from the GPU composite, lit by the
// view (Material Preview: the PBR with emission and ambient occlusion; Solid: the view's lighting with the channels),
// or one channel / the active layer's mask alone (Substance's C and M views). Tangent space from the derivatives of the
// position and the UVs (no per-vertex tangents). tex.vert feeds it.
layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec2 v_uv;

layout(set = 1, binding = 0) uniform sampler2DArray t_base;
layout(set = 1, binding = 1) uniform sampler2DArray t_metal;
layout(set = 1, binding = 2) uniform sampler2DArray t_rough;
layout(set = 1, binding = 3) uniform sampler2DArray t_normal;
layout(set = 1, binding = 4) uniform sampler2DArray t_emis;
layout(set = 1, binding = 5) uniform sampler2DArray t_opacity;
layout(set = 1, binding = 6) uniform sampler2DArray t_ao;
layout(set = 1, binding = 7) uniform sampler2DArray t_disp;
layout(std430, set = 1, binding = 8) readonly buffer TileMap { int tile_layer[]; };

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;    // .w display: 0 the material, 1 one channel, 2 the mask
    vec4 n1;    // .w TP_* flags
    vec4 n2;    // .w view draw flags
    vec4 color; // x: the displayed image is grayscale; .a: sign of the model matrix determinant
} pc;

#include "view.glsl"

#define TP_BASE_SRGB 1
#define TP_EMIS_SRGB 2
#define TP_NORMAL 4
#define TP_EMIS 8
#define TP_OPACITY 16
#define TP_AO 32
#define TP_METAL 64
#define TP_ROUGH 128
#define TP_UDIM 256

layout(location = 0) out vec4 out_color;

vec3 srgb_decode(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }

void main() {
    int flags = int(pc.n1.w + 0.5);
    int dmode = int(pc.n0.w + 0.5);
    vec2 uv = v_uv;
    float layer = 0.0;
    if ((flags & TP_UDIM) != 0) {
        ivec2 t = ivec2(floor(uv));
        int num = t.x + 10 * t.y;
        layer = t.x >= 0 && t.x < 10 && num >= 0 && num < 1000 ? float(tile_layer[num]) : -1.0;
        uv = fract(uv);
    }
    vec3 n = normalize(v_nrm);
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    if (!front) n = -n;
    if (layer < 0.0) { // a tile the set does not have
        out_color = vec4(shade_surface(vec3(0.3), n, 0.0, 0.5, 0), 1.0);
        return;
    }
    vec3 tc = vec3(uv, layer);
    if (dmode != 0) { // the raw values of one channel (or the mask), as stored
        vec3 c = texture(t_disp, tc).rgb;
        if (pc.color.x > 0.5) c = c.rrr;
        out_color = vec4(clamp(c, 0.0, 1.0), 1.0); // display values: sRGB channels as stored, data as is
        return;
    }
    vec3 base = texture(t_base, tc).rgb;
    if ((flags & TP_BASE_SRGB) != 0) base = srgb_decode(base);
    float metal = (flags & TP_METAL) != 0 ? texture(t_metal, tc).r : 0.0;
    float rough = (flags & TP_ROUGH) != 0 ? texture(t_rough, tc).r : 0.5;
    if ((flags & TP_NORMAL) != 0) {
        vec3 tn = texture(t_normal, tc).xyz * 2.0 - 1.0;
        vec3 p = frag_world_pos();
        vec3 dp1 = dFdx(p), dp2 = dFdy(p);
        vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
        vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
        vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
        vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
        float m = max(dot(T, T), dot(B, B));
        if (m > 1e-20) {
            float inv = inversesqrt(m);
            vec3 nn = normalize(mat3(T * inv, B * inv, n) * tn);
            if (dot(nn, nn) > 0.5) n = nn;
        }
    }
    float ao = (flags & TP_AO) != 0 ? texture(t_ao, tc).r : 1.0;
    vec3 emis = vec3(0.0);
    if ((flags & TP_EMIS) != 0) {
        emis = texture(t_emis, tc).rgb;
        if ((flags & TP_EMIS_SRGB) != 0) emis = srgb_decode(emis);
    }
    vec3 c;
    if (vd.mode.x == 3) { // Material Preview: shade_pbr with the ambient occlusion and the emission before the tone map
        vec3 wpos = frag_world_pos();
        vec3 v = view_dir_world(wpos);
        float nv = max(dot(n, v), 1e-3);
        float r = clamp(rough, 0.03, 1.0), a = r * r;
        vec3 f0 = mix(vec3(0.04), base, metal);
        vec2 ab = env_brdf(r, nv);
        vec3 spec = hdri_eval(reflect(-v, n), a) * (f0 * ab.x + ab.y);
        vec3 diff = base * (1.0 - metal) * hdri_irradiance(n);
        c = tonemap_display(((diff + spec) * ao) * vd.params.z + emis);
    } else {
        c = shade_surface(base * ao, n, metal, rough, int(pc.n2.w + 0.5)) + emis;
    }
    out_color = vec4(face_orientation(c, front), 1.0);
}
