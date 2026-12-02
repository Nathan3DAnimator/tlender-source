#version 450
// Grease Pencil's composite (gpencil_gpu.h): a view's layer target over the scene in the main pass. The layer holds the
// strokes blended among themselves in linear, premultiplied (the sampler decodes its sRGB); the window is UNORM, so the
// straight color goes out as sRGB, tested against the scene with the depth of the last stroke drawn on the pixel.

layout(push_constant) uniform GpCompositePush {
    ivec2 origin;
    ivec2 size;
    uint flags;
    uint pad0, pad1, pad2;
} pc;

layout(set = 0, binding = 0) uniform sampler2D gp_color;
layout(set = 0, binding = 1) uniform sampler2D gp_z;

layout(location = 0) out vec4 out_color;

vec3 srgb(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

void main() {
    ivec2 t = ivec2(gl_FragCoord.xy) - pc.origin;
    if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, pc.size))) discard;
    vec4 c = texelFetch(gp_color, t, 0);
    if (c.a <= 1.0 / 1024.0) discard;
    gl_FragDepth = texelFetch(gp_z, t, 0).r;
    out_color = vec4(srgb(min(c.rgb / c.a, vec3(1.0))), c.a);
}
