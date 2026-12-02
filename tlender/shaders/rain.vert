#version 450
// The rain in the viewport (rain_gpu.c): no vertex buffer and no simulation state. Each instance is a drop whose
// position is a hash moved by the time along the rain's direction, wrapped in a box around the camera (the "Easy Rain"
// volume): it stops at the scene's first surface (the rain's height map, rain.h) and becomes a splash there for a
// moment, shaped by the surface (its slope from the map) and the drop's angle. Snow (wave 0.11): flakes falling slowly
// and fluttering, settling on the surface. With the force fields on, the drift of the air the fields make is
// integrated along the way down (rain.c's rain_particle_at does the same on the CPU). The drips (rain.h's drip points:
// where the flow leaves an edge) fall from their points with gravity and splash on the ground below; the drops thrown
// off or dripping from the moving objects (rain_obj.h) fall from where they are. 6 vertices per instance (a quad).
layout(std430, set = 0, binding = 0) readonly buffer Height { vec2 g_h[]; };    // per cell: height, puddle (0..1)
layout(std430, set = 0, binding = 1) readonly buffer Drips { vec4 g_drip[]; };  // per drip: x, y, z, ground; rate, 0, 0, 0
layout(std430, set = 0, binding = 2) readonly buffer Params { vec4 g_p[]; };
layout(std430, set = 0, binding = 3) readonly buffer Fields { float g_f[]; };   // the particle kernel's system header, then the world
layout(std430, set = 0, binding = 4) readonly buffer Falls { vec4 g_fall[]; };  // per drop: pos, radius; vel, age

#define KERNEL_GLSL
float pks(int pk, int i);
float pkw(int pk, int i);
#include "kernel/particle_kernel.h"
float pks(int pk, int i) { return g_f[i]; }
float pkw(int pk, int i) { return g_f[PKS_HEADER + i]; }

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 eye;   // camera position; w: 2 / viewport height (a pixel in NDC)
    uvec4 info; // x: drops, y: first drip instance, z: drops in flight per drip, w: first falling drop instance
} pc;

// g_p[0]: time, fall speed, streak length (s of exposure), drop width (m)
// g_p[1]: direction (xyz), brightness
// g_p[2]: map x0, y0, size, cells
// g_p[3]: box half width, box height, splashes, drips
// g_p[4]: color (rgb), near fade
// g_p[5]: kind (0 rain, 1 snow), sway, fields on, fields' weight
// g_p[6]: flake size (m), splash size, falling drops, 0
#define P(i) g_p[i]
#define FIELD_STEPS 6 // rain.h's RAIN_FIELD_STEPS

layout(location = 0) out vec2 v_uv;    // across (-1..1), along (0..1)
layout(location = 1) out float v_alpha;
layout(location = 2) flat out int v_kind; // 0 streak, 1 splash, 2 flake
layout(location = 3) out float v_slant;   // a splash: how slanted the drop came (0: straight onto the surface)

uint hash(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
float hf(uint h) { return float(h & 0xffffffu) / 16777216.0; }

ivec2 cell_of(vec3 p, out bool inside) {
    vec4 m = P(2);
    vec3 dir = P(1).xyz;
    vec2 q = p.xy + dir.xy / max(-dir.z, 1e-3) * p.z;
    vec2 uv = (q - m.xy) / m.z;
    inside = !(uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0 || m.w < 1.0);
    return ivec2(uv * m.w);
}
vec2 cell_at(vec3 p) {
    bool inside;
    ivec2 c = cell_of(p, inside);
    if (!inside) return vec2(-1e30, 0.0);
    int n = int(P(2).w);
    return g_h[c.y * n + c.x];
}
float height_at(vec3 p) { return cell_at(p).x; }

// The surface's normal at a point of the map (its slope over two cells), facing up.
vec3 normal_at(vec3 p) {
    float c = P(2).z / max(P(2).w, 1.0);
    float hx0 = height_at(p - vec3(c, 0, 0)), hx1 = height_at(p + vec3(c, 0, 0));
    float hy0 = height_at(p - vec3(0, c, 0)), hy1 = height_at(p + vec3(0, c, 0));
    if (hx0 < -1e29 || hx1 < -1e29 || hy0 < -1e29 || hy1 < -1e29) return vec3(0, 0, 1);
    vec2 g = vec2(hx1 - hx0, hy1 - hy0) / (2.0 * c);
    g = clamp(g, vec2(-8.0), vec2(8.0)); // a wall's edge: a very steep slope, not a vertical one
    return normalize(vec3(-g, 1.0));
}

void hide() {
    gl_Position = vec4(0.0, 0.0, -2.0, 1.0);
    v_alpha = 0.0;
    v_uv = vec2(0.0);
    v_kind = 0;
    v_slant = 0.0;
}

// A quad from head to tail (a streak) or a splash (a small billboard on the surface), corner c of 6.
void emit_streak(vec3 head, vec3 tail, float width, float alpha, int c) {
    vec4 a = pc.viewproj * vec4(head, 1.0), b = pc.viewproj * vec4(tail, 1.0);
    if (a.w < 0.05 || b.w < 0.05) { hide(); return; }
    vec2 sa = a.xy / a.w, sb = b.xy / b.w;
    vec2 d = sb - sa;
    float l = length(d);
    vec2 n = l > 1e-6 ? vec2(-d.y, d.x) / l : vec2(1.0, 0.0);
    // at least a pixel and a half wide: thinner drops are fainter instead (by the square root: still visible far away)
    float wpx = width / a.w * abs(pc.viewproj[1][1]);
    float minw = 1.5 * pc.eye.w;
    float k = wpx < minw ? sqrt(wpx / minw) : 1.0;
    float w = max(wpx, minw);
    const vec2 Q[6] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));
    vec2 q = Q[c];
    vec4 p = mix(a, b, q.y);
    p.xy += n * q.x * w * p.w;
    gl_Position = p;
    v_uv = q;
    v_alpha = alpha * k;
    v_kind = 0;
    v_slant = 0.0;
}

// A splash at `at` rising along `axis` (the surface's normal bent forward along the drop's way when it came
// slanted), `size` m high; its crown is drawn wider than high on flat ground, thrown to one side on a slope.
void emit_splash(vec3 at, vec3 axis, float size, float alpha, float slant, int c) {
    vec4 a = pc.viewproj * vec4(at, 1.0), t = pc.viewproj * vec4(at + axis * size, 1.0);
    if (a.w < 0.05 || t.w < 0.05) { hide(); return; }
    vec2 sa = a.xy / a.w, st = t.xy / t.w;
    vec2 up = st - sa;
    float l = length(up);
    float minl = 2.0 * pc.eye.w;
    up = l > 1e-6 ? up / l : vec2(0.0, 1.0);
    l = max(l, minl);
    vec2 side = vec2(up.y, -up.x);
    const vec2 Q[6] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));
    vec2 q = Q[c];
    vec2 s = sa + side * q.x * l * (1.3 + 0.5 * slant) + up * q.y * l * 1.2;
    gl_Position = vec4(s * a.w, a.z - 0.0005 * a.w, a.w);
    v_uv = q;
    v_alpha = alpha;
    v_kind = 1;
    v_slant = slant;
}

// A snow flake: a soft round billboard of `size` m (at least a pixel and a half), turning slowly.
void emit_flake(vec3 at, float size, float alpha, float spin, int c) {
    vec4 a = pc.viewproj * vec4(at, 1.0);
    if (a.w < 0.05) { hide(); return; }
    float spx = size / a.w * abs(pc.viewproj[1][1]);
    float minw = 1.5 * pc.eye.w;
    float k = spx < minw ? spx / minw : 1.0;
    float s = max(spx, minw);
    const vec2 Q[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 q = Q[c];
    vec2 r = vec2(q.x * cos(spin) - q.y * sin(spin), q.x * sin(spin) + q.y * cos(spin));
    gl_Position = vec4(a.xy + r * s * a.w, a.z, a.w);
    v_uv = q;
    v_alpha = alpha * k;
    v_kind = 2;
    v_slant = 0.0;
}

// The air's drift the force fields make at p (m/s): their acceleration over 1 s, times the weight.
vec3 drift(vec3 p, float t) { return pk_effectors(0, p, vec3(0.0), 0.001, 0.0, 0, int(floor(t * 24.0))) * P(5).w; }

void main() {
    int c = gl_VertexIndex;
    uint id = uint(gl_InstanceIndex);
    float t = P(0).x, speed = P(0).y;
    vec3 dir = P(1).xyz;
    bool snow = P(5).x > 0.5;
    float splash_life = 0.14;
    if (id < pc.info.x) { // a drop of the rain (or a flake)
        uint h = hash(id * 747796405u + 2891336453u);
        vec3 r = vec3(hf(h), hf(hash(h)), hf(hash(h ^ 0x9e3779b9u)));
        float hw = P(3).x, hz = P(3).y;
        vec3 box = vec3(2.0 * hw, 2.0 * hw, hz);
        vec3 lo = pc.eye.xyz - vec3(hw, hw, 0.35 * hz);
        vec3 p = r * box + dir * (speed * t);
        p = lo + mod(p - lo, box);
        vec3 vel = dir * speed;
        if (snow && P(5).y > 0.0) { // fluttering
            uint g = hash(h ^ 0x51ed270bu);
            float a = 0.25 * P(5).y * (0.5 + hf(g)), f1 = 6.2831853 * (0.35 + 0.5 * hf(hash(g))), f2 = 6.2831853 * (0.3 + 0.5 * hf(hash(g + 1u)));
            float p1 = 6.2831853 * hf(hash(g + 2u)), p2 = 6.2831853 * hf(hash(g + 3u));
            p.x += a * sin(f1 * t + p1);
            p.y += a * cos(f2 * t + p2);
            vel.x += a * f1 * cos(f1 * t + p1);
            vel.y -= a * f2 * sin(f2 * t + p2);
        }
        if (P(5).z > 0.5) { // the fields' drift along the way down from the box's top
            float tau = (lo.z + hz - p.z) / max(speed * -dir.z, 1e-3);
            vec3 D = vec3(0.0);
            for (int k = 0; k < FIELD_STEPS; k++) {
                float ago = tau * (1.0 - (float(k) + 0.5) / float(FIELD_STEPS));
                D += drift(p - dir * (speed * ago), t - ago) * (tau / float(FIELD_STEPS));
            }
            p.xy = lo.xy + mod(p.xy + D.xy - lo.xy, box.xy);
            p.z += D.z;
            vel += drift(p, t);
        }
        float dist = distance(p, pc.eye.xyz);
        if (dist < P(4).w) { hide(); return; }
        float fade = clamp(1.0 - dist / hw, 0.0, 1.0);
        vec2 hc = cell_at(p);
        float H = hc.x;
        float vl = length(vel);
        vec3 vdir = vl > 1e-4 ? vel / vl : dir;
        if (p.z < H) { // it hit the surface
            float s = (H - p.z) / max(-dir.z, 1e-3);
            float tau = s / speed;
            vec3 at = p - dir * s;
            if (snow) { // a flake settles and fades
                if (tau > 0.4) { hide(); return; }
                emit_flake(at, P(6).x * 0.5, (1.0 - tau / 0.4) * fade * P(1).w * 0.6, 0.0, c);
                return;
            }
            if (tau > splash_life || P(3).z <= 0.0) { hide(); return; }
            vec3 n = normal_at(at);
            float cn = dot(-dir, n);
            vec3 tang = dir + n * cn; // the way the drop goes on along the surface
            float slant = clamp(length(tang) * 1.4, 0.0, 1.0);
            vec3 axis = normalize(n * (1.0 - 0.45 * slant) + (length(tang) > 1e-4 ? normalize(tang) : vec3(0.0)) * 0.6 * slant);
            float k = tau / splash_life;
            float water = hc.y; // a puddle: a wider crown
            float sz = (0.02 + 0.06 * k) * P(6).y * (1.0 + 0.6 * water) * (0.6 + 0.4 * clamp(cn * 1.5, 0.0, 1.0));
            emit_splash(at, axis, sz, (1.0 - k) * fade * P(3).z, slant, c);
            return;
        }
        if (snow) {
            uint g = hash(h ^ 0x2545f491u);
            emit_flake(p, P(6).x * (0.6 + 0.8 * hf(g)), fade * P(1).w * 0.85, t * (hf(hash(g)) - 0.5) * 3.0 + 6.28 * hf(g), c);
            return;
        }
        float len = vl * P(0).z;
        vec3 tail = p - vdir * len;
        emit_streak(p, tail, P(0).w, fade * P(1).w * 0.8, c);
        return;
    }
    if (id >= pc.info.w) { // a drop falling off a moving object
        uint k = id - pc.info.w;
        vec4 a = g_fall[k * 2u], b = g_fall[k * 2u + 1u];
        float dist = distance(a.xyz, pc.eye.xyz);
        float fade = clamp(1.0 - dist / (P(3).x * 2.0), 0.0, 1.0);
        if (fade <= 0.0) { hide(); return; }
        vec3 head = a.xyz;
        vec3 tail = head - b.xyz * max(P(0).z, 0.01);
        emit_streak(head, tail, max(a.w * 2.0, 0.002), fade * 0.85, c);
        return;
    }
    // a drop of a drip
    uint k = id - pc.info.y;
    uint inflight = max(pc.info.z, 1u);
    uint d = k / inflight, j = k % inflight;
    vec4 a = g_drip[d * 2u], b = g_drip[d * 2u + 1u];
    float rate = max(b.x, 0.01);
    float fall = max(a.z - a.w, 0.01);
    float T = sqrt(2.0 * fall / 9.81);
    float period = float(inflight) / rate;
    float ph = hf(hash(d * 0x632be5abu + 17u)) * period;
    float age = mod(t + ph + float(j) / rate, period);
    float dist = distance(a.xyz, pc.eye.xyz);
    float fade = clamp(1.0 - dist / (P(3).x * 2.0), 0.0, 1.0) * P(3).w;
    if (fade <= 0.0) { hide(); return; }
    if (age < T) {
        float z = a.z - 0.5 * 9.81 * age * age;
        float v = 9.81 * age;
        vec3 head = vec3(a.x, a.y, z);
        vec3 tail = head + vec3(0.0, 0.0, max(v * P(0).z, 0.02));
        emit_streak(head, tail, 0.004, fade * 0.8, c);
    } else if (age < T + splash_life * 1.4) {
        float kk = (age - T) / (splash_life * 1.4);
        vec3 at = vec3(a.x, a.y, a.w);
        emit_splash(at, normal_at(at), (0.03 + 0.09 * kk) * P(6).y, (1.0 - kk) * fade, 0.0, c);
    } else {
        hide();
    }
}
