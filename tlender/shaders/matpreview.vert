#version 450

// Material Preview (renderer_matpreview.c): the mesh's vertices (the GPU skinning's or the evaluated mesh's); the UV
// map and the attributes the materials read (two rgba, half floats) from a second buffer; the fragment shader runs
// the material's node program at the world position.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_nrm;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_attr0; // the mesh attributes the materials read (matpreview.h), per corner
layout(location = 4) in vec4 in_attr1;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 m0, m1, m2; // rows of the object -> world matrix (3 x 4)
    ivec4 info;      // material, object, flags (1: mirrored), unused
} pc;

layout(location = 0) out vec3 v_wpos;
layout(location = 1) out vec3 v_nrm;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec4 v_attr0;
layout(location = 4) out vec4 v_attr1;

invariant gl_Position; // as mesh.vert: the same depth as the outline and effects passes

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    vec4 p = vec4(in_pos, 1.0);
    v_wpos = vec3(dot(pc.m0, p), dot(pc.m1, p), dot(pc.m2, p));
    mat3 m = transpose(mat3(pc.m0.xyz, pc.m1.xyz, pc.m2.xyz)); // columns: the matrix's axes
    v_nrm = transpose(inverse(m)) * in_nrm;
    v_uv = in_uv;
    v_attr0 = in_attr0;
    v_attr1 = in_attr1;
}
