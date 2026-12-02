#version 450
// The Rendered view's image (the ImGui texture of the app's viewport render) stretched over the view, or the plain
// background while it has none.

layout(set = 0, binding = 0) uniform texture2D image; // the ImGui backend's texture (a sampled image)
layout(set = 1, binding = 0) uniform sampler smp;

layout(push_constant) uniform PC {
    vec4 rect;  // the view in framebuffer pixels
    vec4 uv;    // xy: the image's corner in the texture (it fills the top-left part), z: 1 with an image
    vec4 color; // the background
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    if (pc.uv.z < 0.5) {
        out_color = vec4(pc.color.rgb, 1.0);
        return;
    }
    vec2 t = (gl_FragCoord.xy - pc.rect.xy) / pc.rect.zw;
    out_color = vec4(texture(sampler2D(image, smp), t * pc.uv.xy).rgb, 1.0);
}
