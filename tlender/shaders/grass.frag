#version 450
#extension GL_GOOGLE_include_directive : require
// Grass blades in the viewport (grass.vert): two-sided, the view's lighting (view.glsl: Studio, MatCap, Flat, Material
// Preview), the shadow map of Solid's shadow, and some light through the blade.
layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec3 v_col;
layout(location = 2) in vec3 v_wpos;

layout(std430, set = 1, binding = 1) readonly buffer Dyn { float g_dyn[]; };
#define GKP_ROUGHNESS 44
#define GKP_TRANSLUCENCY 45

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    vec3 v = view_dir_world(v_wpos);
    if (dot(n, v) < 0.0) n = -n;
    // the colors are linear (the render's): Material Preview tonemaps, Solid shows them as display colors (sRGB)
    vec3 base = vd.mode.x == 3 ? v_col : pow(max(v_col, vec3(0.0)), vec3(1.0 / 2.2));
    vec3 c = shade_surface(base, n, 0.0, g_dyn[GKP_ROUGHNESS], 0);
    // light through the blade: lit from behind (the shadows' light, roughly)
    c += base * g_dyn[GKP_TRANSLUCENCY] * 0.35 * max(dot(-n, vd.shadow_dir.xyz), 0.0);
    if (vd.params.y > 0.0) { // Solid's shadow: the shadow map (2 x 2 PCF), the blades cast and receive it
        vec4 sp = vd.shadow_mat * vec4(v_wpos + n * vd.shadow_dir.w, 1.0);
        vec3 sc = sp.xyz / sp.w;
        float lit = 1.0;
        if (all(lessThan(abs(sc.xy), vec2(1.0))) && sc.z > 0.0 && sc.z < 1.0) {
            vec2 uv = sc.xy * 0.5 + 0.5, texel = 1.0 / vec2(textureSize(shadow_map, 0));
            lit = 0.0;
            for (int y = 0; y < 2; y++)
                for (int x = 0; x < 2; x++) lit += texture(shadow_map, vec3(uv + (vec2(x, y) - 0.5) * texel, sc.z - 0.001));
            lit *= 0.25;
        }
        c *= mix(1.0 - vd.params.y, 1.0, lit);
    }
    out_color = vec4(c, 1.0);
}
