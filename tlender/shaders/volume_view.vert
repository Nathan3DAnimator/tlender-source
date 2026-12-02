#version 450
// Volume objects in the viewport (renderer_volume.c): the back faces of the box of the 3D texture ([0, 1]^3 in texture
// space), generated from the vertex index; volume_view.frag marches the ray through it.
#include "volume_view.glsl"

void main() {
    // 12 triangles of the unit cube, drawn from inside too (the camera may be in the box)
    const int F[36] = int[](0, 1, 2, 1, 3, 2, 4, 6, 5, 5, 6, 7, 0, 4, 1, 1, 4, 5, 2, 3, 6, 3, 7, 6, 0, 2, 4, 2, 6, 4, 1, 5, 3, 3, 5, 7);
    int c = F[gl_VertexIndex];
    vec3 p = vec3(float(c & 1), float((c >> 1) & 1), float((c >> 2) & 1));
    gl_Position = u.tex_to_clip * vec4(p, 1.0);
}
