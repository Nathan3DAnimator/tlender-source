#version 450
// Gaussian splats in the viewport (renderer_splat.c, sugestão #73): one quad per splat, in back-to-front order. The 3D
// Gaussian's three scaled axes are projected around its center (exact for the linear part of the projection, as the
// 3DGS EWA splatting), their outer products give the screen covariance (plus a 0.3 px^2 low-pass), and its eigenvectors
// the quad's axes at 3 sigma.
layout(push_constant) uniform Push {
    mat4 viewproj;
    vec4 size; // the view in pixels (w, h), 0, 0
} pc;
layout(std430, set = 0, binding = 0) readonly buffer Splats { vec4 sp[]; }; // center + opacity, axis 0..2 + r, g, b
layout(std430, set = 0, binding = 1) readonly buffer Order { uint ord[]; };
layout(location = 0) out vec4 v_col;
layout(location = 1) out vec2 v_sig; // the corner in sigmas

void main() {
    uint i = ord[gl_InstanceIndex] * 4u;
    vec4 c = sp[i], a0 = sp[i + 1u], a1 = sp[i + 2u], a2 = sp[i + 3u];
    vec4 cc = pc.viewproj * vec4(c.xyz, 1.0);
    v_col = vec4(a0.w, a1.w, a2.w, c.w);
    v_sig = vec2(0.0);
    if (cc.w <= 1e-6 || c.w < 1.0 / 255.0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // behind the eye, or invisible: outside the clip volume
        return;
    }
    vec2 ndc = cc.xy / cc.w, half_px = 0.5 * pc.size.xy;
    float A = 0.3, B = 0.0, C = 0.3;
    vec3 ax[3] = vec3[3](a0.xyz, a1.xyz, a2.xyz);
    for (int k = 0; k < 3; k++) {
        vec4 q = pc.viewproj * vec4(c.xyz + ax[k], 1.0);
        if (q.w <= 1e-6) continue;
        vec2 d = (q.xy / q.w - ndc) * half_px;
        A += d.x * d.x;
        B += d.x * d.y;
        C += d.y * d.y;
    }
    float mid = 0.5 * (A + C), rad = sqrt(max(mid * mid - (A * C - B * B), 0.0));
    float l1 = mid + rad, l2 = max(mid - rad, 1e-4);
    vec2 e1 = abs(B) > 1e-8 ? normalize(vec2(B, l1 - A)) : (A >= C ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
    vec2 e2 = vec2(-e1.y, e1.x);
    float r1 = min(3.0 * sqrt(l1), 4096.0), r2 = min(3.0 * sqrt(l2), 4096.0);
    vec2 corner = vec2(float(gl_VertexIndex & 1) * 2.0 - 1.0, float(gl_VertexIndex >> 1) * 2.0 - 1.0);
    vec2 off = (corner.x * e1 * r1 + corner.y * e2 * r2) / half_px;
    gl_Position = vec4((ndc + off) * cc.w, cc.z, cc.w);
    v_sig = corner * 3.0;
}
