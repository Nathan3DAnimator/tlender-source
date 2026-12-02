#version 450
// Grease Pencil strokes and fills from a storage buffer (gpencil_gpu.h). The math mirrors gp_expand_vertex
// (gpencil_gpu.c) line by line: the F12 raster runs the C one.

struct GpGpuPoint {
    vec3 pos;
    float radius;
    vec4 color;
    uint flags;
    int other;
    float u;
    float softness;
};

layout(std430, set = 0, binding = 0) readonly buffer GpPoints { GpGpuPoint pts[]; };

layout(push_constant) uniform GpPush {
    mat4 mvp;
    vec4 eye;
    vec4 tint;
    vec2 viewport;
    float opacity;
    float min_px;
    uint flags;
    uint pad0;
    vec2 pad1;
} pc;

const float MITER_LIMIT = 1.5; // GP_GPU_MITER_LIMIT
const uint PUSH_LAYER = 2u, PUSH_EDGES = 4u, PUSH_FRONT = 8u, PUSH_SELECT = 16u; // GPPUSH_*
const uint F_START = 1u, F_END = 2u, F_FLAT_START = 4u, F_FLAT_END = 8u, F_CYCLIC = 16u, F_FILL = 32u;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_across_along;
layout(location = 2) out float v_half_px;
layout(location = 3) out float v_fade;
layout(location = 4) flat out float v_softness;
layout(location = 5) flat out uint v_round;
layout(location = 6) out vec2 v_zw; // clip z and w before the layer pass replaces z: the true window depth

int pt_neighbor(int count, int i, int dir) {
    uint f = pts[i].flags;
    if (dir < 0 && (f & F_START) != 0u) return -1;
    if (dir > 0 && (f & F_END) != 0u) return -1;
    if ((f & F_CYCLIC) != 0u) {
        int o = pts[i].other;
        if (o >= 0 && (dir < 0 ? o > i : o < i)) return o;
    }
    int j = i + dir;
    return j >= 0 && j < count ? j : -1;
}

// the neighbor the tangent points to, -1 at an end
int pt_tangent(int count, int i, int dir, out vec3 t) {
    t = vec3(0.0);
    int j = pt_neighbor(count, i, dir);
    if (j >= 0 && pts[j].pos == pts[i].pos) j = pt_neighbor(count, j, dir);
    if (j < 0 || pts[j].pos == pts[i].pos) return -1;
    vec3 d = pts[j].pos - pts[i].pos;
    t = normalize(dir > 0 ? d : -d);
    return j;
}

// The position out. In the layer pass the depth is the stroke's band (gpencil_gpu.h): a later stroke always passes over
// an earlier one, and a stroke over itself only once per level (1 its fill, 2 its edges, 3 its interior).
void emit(vec4 clip, uint f) {
    v_zw = clip.zw;
    if ((pc.flags & PUSH_LAYER) != 0u) {
        uint n = pc.pad0 + (f >> 16);
        float level = (f & F_FILL) != 0u ? 1.0 : (pc.flags & PUSH_EDGES) != 0u ? 2.0 : 3.0;
        // a quarter of a step above the D16 code: the rounding of z * w / w and of the interpolation never leaves it,
        // so the fragments of one level of one stroke compare equal
        clip.z = (1.0 - pc.pad1.x * (3.0 * float(n) + level) + 0.25 / 65535.0) * clip.w;
    } else if ((pc.flags & PUSH_FRONT) != 0u) {
        clip.z = 0.0; // In Front: the near plane passes the scene's depth test
    }
    gl_Position = clip;
}

vec3 safe_normalize(vec3 a) {
    float l = length(a);
    return l > 1e-12 ? a / l : vec3(0.0);
}

float pixels_between(vec3 a, vec3 b) {
    vec4 ca = pc.mvp * vec4(a, 1.0), cb = pc.mvp * vec4(b, 1.0);
    if (ca.w <= 1e-6 || cb.w <= 1e-6) return 0.0;
    return length((cb.xy / cb.w - ca.xy / ca.w) * 0.5 * pc.viewport);
}

void main() {
    int i = gl_VertexIndex >> 2;
    int corner = gl_VertexIndex & 3;
    int count = pts.length();
    uint f = pts[i].flags;
    vec3 pos = pts[i].pos;
    v_color = pts[i].color;
    v_across_along = vec2(0.0);
    v_half_px = 0.0;
    v_fade = 1.0;
    v_softness = (pc.flags & 1u) != 0u ? 0.0 : pts[i].softness;
    // flat caps are never pushed out, so along stays 0 there and the disk test is the plain edge's
    v_round = 1u;
    if ((f & F_FILL) != 0u) {
        emit(pc.mvp * vec4(pos, 1.0), f);
        return;
    }
    vec3 e = safe_normalize(pc.eye.w != 0.0 ? pc.eye.xyz - pos : pc.eye.xyz);
    vec3 tin, tout;
    int jin = pt_tangent(count, i, -1, tin), jout = pt_tangent(count, i, 1, tout);
    if (jin < 0 && jout < 0) {
        vec3 x = vec3(pc.mvp[0][0], pc.mvp[1][0], pc.mvp[2][0]);
        x = x - e * dot(x, e);
        tout = safe_normalize(x);
        tin = tout;
    } else if (jin < 0) {
        tin = tout;
    } else if (jout < 0) {
        tout = tin;
    }
    vec3 n_in = safe_normalize(cross(tin, e)), n_out = safe_normalize(cross(tout, e));
    bool start = (f & F_START) != 0u, end = (f & F_END) != 0u;
    // an interior point: the miter direction m and its length L; past the limit, a bevel
    vec3 m = n_out, width_dir = start ? n_out : n_in;
    float L = 1.0, inner = 0.0; // inner: the inner side of a bevel (-1 left, +1 right), 0 no bevel
    if (!start && !end) {
        vec3 sum = n_in + n_out;
        bool back = !(dot(sum, sum) > 1e-8); // the stroke turns straight back
        if (!back) {
            m = safe_normalize(sum);
            L = 1.0 / max(dot(m, n_in), 1e-4);
        }
        width_dir = m;
        if (back || L > MITER_LIMIT) {
            inner = dot(tout, n_in) > 0.0 ? 1.0 : -1.0; // the side the stroke turns to
            if (back) {
                m = safe_normalize(cross(e, n_in)) * -inner;
                L = 1e4;
            }
            width_dir = n_out;
        }
    }
    float radius = pts[i].radius;
    float half_px = pixels_between(pos, pos + width_dir * radius);
    if ((pc.flags & PUSH_SELECT) != 0u && half_px > 1e-6) { // Edit Mode's highlight: min_px wide, whatever the radius
        radius *= pc.min_px / half_px;
        half_px = pc.min_px;
    } else if (half_px < pc.min_px && half_px > 1e-6) {
        float k = pc.min_px / half_px;
        radius *= k;
        v_fade = 1.0 / k;
        half_px = pc.min_px;
    } else if (half_px <= 1e-6) {
        v_fade = 0.0;
        half_px = 1e-6;
    }
    float grow = 1.0 + 1.0 / max(half_px, 0.5);
    float wide = radius * grow;
    float k = 1.0; // a bevel's inner corner never passes the neighbor points (on screen)
    if (inner != 0.0 && jin >= 0 && jout >= 0) {
        float room = min(pixels_between(pos, pts[jin].pos), pixels_between(pos, pts[jout].pos));
        float along_px = half_px * grow * sqrt(L * L - 1.0);
        if (along_px > room) k = along_px > 1e-6 ? room / along_px : 0.0;
    }
    float s = (corner & 1) != 0 ? 1.0 : -1.0;
    bool leaving = corner >= 2; // the out pair
    vec3 off;
    if (start || end) {
        off = (start ? n_out : n_in) * (s * wide);
        if (start && !leaving && (f & F_FLAT_START) == 0u) { // the round cap behind the start
            off -= tout * wide;
            v_across_along.y = -grow;
        }
        if (end && leaving && (f & F_FLAT_END) == 0u) { // and the one past the end
            off += tin * wide;
            v_across_along.y = grow;
        }
    } else if (inner == 0.0) {
        off = m * (s * wide * L);
    } else if (s == inner) {
        off = m * (inner * wide * L * k);
    } else {
        // the outer corners slide along their own segment until the coverage's edge is the true bevel's (gpencil_gpu.c)
        float c = max(dot(m, n_in), 0.0);
        float chord = wide * c, deep = wide * L * k, sine = sqrt(1.0 - c * c);
        float at = (2.0 * chord + deep * (grow - 1.0)) / (grow + 1.0);
        float slide = sine > 1e-3 ? (at - chord) / sine : 0.0;
        slide = clamp(slide, 0.0, 2.0 * (wide - radius));
        vec3 n = leaving ? n_out : n_in;
        off = n * (s * wide) + safe_normalize(cross(e, n)) * (leaving ? -slide : slide);
    }
    v_across_along.x = s * grow;
    v_half_px = half_px;
    emit(pc.mvp * vec4(pos + off, 1.0), f);
}
