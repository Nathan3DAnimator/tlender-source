#version 450
// A Gaussian splat's footprint: its opacity times exp(-r^2/2) of the distance in sigmas (renderer_splat.c).
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_sig;
layout(location = 0) out vec4 o_color;

void main() {
    float a = v_col.a * exp(-0.5 * dot(v_sig, v_sig));
    if (a < 1.0 / 255.0) discard;
    o_color = vec4(v_col.rgb, min(a, 0.99));
}
