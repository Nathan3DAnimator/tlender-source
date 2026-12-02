#version 450
// Crowd agents in the viewport (crowd_gpu.c): one instance per agent, the vertices of its part blended from the type's
// pose cache (every frame of every clip skinned once on the CPU: position and an octahedral normal per face corner)
// with the agent's up to 4 (clip, time) samples, its legs moved by the foot IK (a rigid move per leg segment, blended
// by the corner's leg weights; crowd_ik.c), then placed by its heading, tilt and scale. The index buffer holds the
// part's triangles over its corners (or a coarser LOD's); the CPU's render blends the same samples (crowd_part_pose).
// SHADOW 1: the Solid view's shadow map (the position only).
layout(constant_id = 0) const int SHADOW = 0;

layout(std430, set = 1, binding = 0) readonly buffer Vat { vec4 g_vat[]; };  // xyz position, w: normal (2 x snorm16 bits)
layout(std430, set = 1, binding = 1) readonly buffer Inst { vec4 g_inst[]; }; // 9 per agent (crowd_gpu.c AGENT_VEC4), IK blocks
layout(std430, set = 1, binding = 2) readonly buffer Legs { uint g_legs[]; }; // per corner: segment a, b, weight a, b (bytes)

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 color;  // the part's color (linear)
    uvec4 info;  // x: the part's first vec4 in the cache, y: its corners, z: the agent's tint it takes (255: none), w: its legs
} pc;

layout(location = 0) out vec3 v_nrm;
layout(location = 1) out vec3 v_col;
layout(location = 2) out vec3 v_wpos;

vec3 oct_decode(float w) {
    vec2 e = unpackSnorm2x16(floatBitsToUint(w));
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

vec3 qrot(vec4 q, vec3 v) {
    vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

vec3 unpack_color(uint p) { return vec3(float(p & 1023u), float((p >> 10) & 1023u), float((p >> 20) & 1023u)) / 1023.0 * 2.0; }

void main() {
    uint base = uint(gl_InstanceIndex) * 9u;
    vec4 a = g_inst[base];          // position, heading
    vec4 b = g_inst[base + 1u];     // tilt x, tilt y, scale, value
    vec4 c = g_inst[base + 2u];     // hue turn, IK block (uint bits, 0: none)
    uvec4 s0 = floatBitsToUint(g_inst[base + 3u]);
    uvec4 s1 = floatBitsToUint(g_inst[base + 4u]);
    vec4 t = g_inst[base + 5u];
    vec4 w = g_inst[base + 6u];
    uint corner = uint(gl_VertexIndex), nc = pc.info.y, vb = pc.info.x;
    vec3 p = vec3(0.0), n = vec3(0.0);
    for (int k = 0; k < 4; k++) {
        if (w[k] <= 0.0) continue;
        vec4 x0 = g_vat[vb + s0[k] * nc + corner], x1 = g_vat[vb + s1[k] * nc + corner];
        p += mix(x0.xyz, x1.xyz, t[k]) * w[k];
        if (SHADOW == 0) n += mix(oct_decode(x0.w), oct_decode(x1.w), t[k]) * w[k];
    }
    uint ik = floatBitsToUint(c.y);
    if (ik != 0u) { // the foot IK: the body (hips) and the two leg segments weighing most on this corner
        uint lw = pc.info.w != 0xFFFFFFFFu ? g_legs[pc.info.w + corner] : 0u;
        uint sa = lw & 255u, sb = (lw >> 8) & 255u;
        float wa = float((lw >> 16) & 255u) / 255.0, wb = float(lw >> 24) / 255.0, w0 = max(1.0 - wa - wb, 0.0);
        vec3 P = vec3(0.0), N = vec3(0.0);
        vec4 q = g_inst[ik], tr = g_inst[ik + 1u];
        P += w0 * (qrot(q, p) + tr.xyz), N += w0 * qrot(q, n);
        if (wa > 0.0) {
            q = g_inst[ik + 2u * sa], tr = g_inst[ik + 2u * sa + 1u];
            P += wa * (qrot(q, p) + tr.xyz), N += wa * qrot(q, n);
        }
        if (wb > 0.0) {
            q = g_inst[ik + 2u * sb], tr = g_inst[ik + 2u * sb + 1u];
            P += wb * (qrot(q, p) + tr.xyz), N += wb * qrot(q, n);
        }
        p = P, n = N;
    }
    vec3 up = normalize(vec3(b.x, b.y, 1.0));
    vec3 f0 = vec3(cos(a.w), sin(a.w), 0.0);
    vec3 l = normalize(cross(up, f0));
    vec3 f = cross(l, up);
    vec3 wp = a.xyz + (f * p.x + l * p.y + up * p.z) * b.z;
    gl_Position = pc.viewproj * vec4(wp, 1.0);
    v_wpos = wp;
    if (SHADOW != 0) {
        v_nrm = vec3(0.0, 0.0, 1.0);
        v_col = vec3(0.0);
        return;
    }
    v_nrm = normalize(f * n.x + l * n.y + up * n.z);
    if (pc.info.z < 8u) { // the agent's own color for this material (crowd_tint_of: its variation and its tint)
        vec4 tv = g_inst[base + 7u + pc.info.z / 4u];
        v_col = unpack_color(floatBitsToUint(tv[pc.info.z % 4u]));
        return;
    }
    // else the part's color with its hue turned about the gray axis, then its value
    float ang = c.x * 6.2831853, co = cos(ang), si = sin(ang), kk = (1.0 - co) / 3.0, qq = sqrt(1.0 / 3.0) * si;
    mat3 rot = mat3(co + kk, kk + qq, kk - qq, kk - qq, co + kk, kk + qq, kk + qq, kk - qq, co + kk);
    v_col = max(rot * pc.color.rgb * b.w, vec3(0.0));
}
