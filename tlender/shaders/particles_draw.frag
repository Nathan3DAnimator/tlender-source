#version 450
// Particles in the viewport (particles_draw.vert): spheres are discs shaded with the normal of a sphere, instanced meshes
// take the studio light of mesh.frag, the rest is flat.
layout(constant_id = 0) const int MODE = 0;

layout(location = 0) in vec4 v_col;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec3 v_nrm;

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 right;
    vec4 up;
    vec4 fwd;
    vec4 light;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    if (MODE == 1) {
        float r2 = dot(v_uv, v_uv);
        if (r2 > 1.0) discard;
        vec3 n = pc.right.xyz * v_uv.x + pc.up.xyz * v_uv.y - pc.fwd.xyz * sqrt(1.0 - r2);
        float shade = 0.42 + 0.58 * max(dot(n, pc.light.xyz), 0.0) + 0.10 * max(dot(n, -pc.light.xyz), 0.0);
        out_color = vec4(v_col.rgb * shade, 1.0);
        return;
    }
    if (MODE == 5) {
        vec3 n = normalize(v_nrm);
        if (!gl_FrontFacing) n = -n;
        float shade = 0.42 + 0.58 * max(dot(n, pc.light.xyz), 0.0) + 0.10 * max(dot(n, -pc.light.xyz), 0.0);
        out_color = vec4(v_col.rgb * shade, 1.0);
        return;
    }
    out_color = v_col;
}
