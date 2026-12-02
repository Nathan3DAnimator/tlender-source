#version 450
// Grease Pencil's composite (gpencil_gpu.h): one triangle over the whole view, clipped by its scissor.

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
