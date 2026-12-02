#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec4 in_col;

// cam_fade: xyz camera position, w fade distance (0 disables fading).
// params.x: relative pull toward the camera for perspective (fraction of the distance),
// params.y: constant pull for orthographic views (selection outlines).
layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 cam_fade;
    vec4 params;
} pc;

layout(location = 0) out vec4 v_col;
layout(location = 1) out vec3 v_pos;

void main() {
    gl_Position = pc.mvp * vec4(in_pos, 1.0);
    // With a [0,1] perspective depth, (w - z) / w ~ near / distance, so scaling it moves the
    // point closer by a fixed fraction of its distance instead of a fixed NDC amount.
    gl_Position.z -= pc.params.x * (gl_Position.w - gl_Position.z) + pc.params.y * gl_Position.w;
    gl_PointSize = max(pc.params.z, 1.0); // params.z: point size in pixels (point topology only)
    v_col = in_col * pc.color;
    v_pos = in_pos;
}
