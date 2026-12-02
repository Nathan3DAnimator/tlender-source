#version 450
#extension GL_GOOGLE_include_directive : require
// Crowd agents in the viewport (crowd.vert): the view's lighting (view.glsl: Studio, MatCap, Flat, Material Preview)
// and the Solid view's shadow (the agents cast it into the shadow map and take it from it, like the grass).
layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec3 v_col;
layout(location = 2) in vec3 v_wpos;

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    if (!gl_FrontFacing) n = -n;
    // the colors are linear (the render's): Material Preview tonemaps, Solid shows them as display colors
    vec3 base = vd.mode.x == 3 ? v_col : pow(max(v_col, vec3(0.0)), vec3(1.0 / 2.2));
    vec3 c = shade_surface(base, n, 0.0, 0.5, 0);
    if (vd.params.y > 0.0) { // Solid's shadow: the shadow map (2 x 2 PCF)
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
