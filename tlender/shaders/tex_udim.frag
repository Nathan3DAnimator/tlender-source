#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec2 v_uv;

// A UDIM image: every tile a layer (all at the size of the largest one), REPEAT sampler, mipmapped. The map gives the
// layer of each tile (index = column + 10 * row, from 1001), -1 for a tile the image does not have.
layout(set = 1, binding = 0) uniform sampler2DArray tex;
layout(std430, set = 1, binding = 1) readonly buffer TileMap { int layer[]; } tiles;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color; // tint (white with a texture), .a: sign of the model matrix determinant
} pc;

#include "view.glsl"

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n = normalize(v_nrm);
    bool front = gl_FrontFacing == (pc.color.a >= 0.0);
    if (!front) n = -n;
    // The tile under the UVs, truncated like the render kernel (Cycles): outside every tile, magenta.
    vec3 c = vec3(1.0, 0.0, 1.0);
    float a = 1.0;
    int flags = int(pc.n2.w + 0.5);
    if (v_uv.x > -1.0 && v_uv.y > -1.0 && v_uv.x < 10.0 && v_uv.y < 100.0) {
        ivec2 t = ivec2(v_uv);
        int l = tiles.layer[t.x + 10 * t.y];
        // Gradients of the continuous UVs: no mip jump at the tile borders.
        if (l >= 0) {
            vec4 tc = textureGrad(tex, vec3(v_uv - vec2(t), float(l)), dFdx(v_uv), dFdy(v_uv));
            c = tc.rgb;
            a = tc.a;
        }
    }
    texture_alpha_test(a, flags, front);
    vec3 s = shade_surface(pc.color.rgb * c, n, pc.n0.w, pc.n1.w, flags);
    out_color = vec4(face_orientation(s, front), 1.0);
}
