#version 450
#extension GL_GOOGLE_include_directive : require
// Material Preview's background: the world HDRI blurred, over the theme's color by the world opacity.

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec2 ndc = (gl_FragCoord.xy - vd.rect.xy) / vd.rect.zw * 2.0 - 1.0;
    vec4 a = vd.inv_viewproj * vec4(ndc, 0.0, 1.0), b = vd.inv_viewproj * vec4(ndc, 1.0, 1.0);
    vec3 dir = normalize(b.xyz / b.w - a.xyz / a.w);
    vec3 c = tonemap_display(view_fog_apply(hdri_eval(dir, vd.params.w) * vd.params.z, dir, 1e9)); // the fog's far end
    out_color = vec4(mix(vd.bg.rgb, c, vd.sky.w), 1.0);
}
