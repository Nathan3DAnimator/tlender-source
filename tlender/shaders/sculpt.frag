#version 450

// mesh.frag's lighting on the face set tint, darkened by the mask (Blender's sculpt overlays). Flat faces take the
// normal from the screen-space derivatives (the draw lists keep one vertex per vertex and face set).
layout(location = 0) in vec3 v_nrm;
layout(location = 1) in vec4 v_col;
layout(location = 2) in vec3 v_pos;
layout(location = 3) flat in float v_flat;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 n0;
    vec4 n1;
    vec4 n2;
    vec4 color;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    vec3 n;
    if (v_flat > 0.5) {
        n = normalize(cross(dFdy(v_pos), dFdx(v_pos))); // facing the viewer, as proxy.frag
    } else {
        n = normalize(v_nrm);
        bool front = gl_FrontFacing == (pc.color.a >= 0.0);
        if (!front) n = -n;
    }
    vec3 key = normalize(vec3(pc.n0.w, pc.n1.w, pc.n2.w));
    float diffuse = max(dot(n, key), 0.0);
    float fill = max(dot(n, -key), 0.0);
    float shade = 0.42 + 0.58 * diffuse + 0.10 * fill;
    vec3 c = pc.color.rgb * v_col.rgb * shade;
    out_color = vec4(c * (1.0 - v_col.a), 1.0);
}
