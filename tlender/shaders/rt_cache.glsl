// Real-time engine: the world-space radiance cache (an adaptation of the idea of Lumen's radiance cache and of
// spatial hash radiance caches: irradiance kept in cells of a hash grid around the surfaces the indirect paths reach,
// sized by their distance to the camera, filled a little every frame and read back by the next frames' paths, which so
// gain one more bounce each frame). Two quantities per cell, each with its own samples: the direct irradiance of the
// lights and the indirect one.
// Entry: RTC_STRIDE uints (rt_engine.c allocates RTC_ENTRIES of them):
//   0 key (0 = free), 1 last frame touched, 2-4 direct sum (fixed point), 5 direct samples this frame, 6-8 indirect
//   sum, 9 indirect samples, 10-12 direct (float bits), 13-15 indirect, 16 frames behind the direct, 17 behind the
//   indirect, 18 training samples of the last frame (rt_cache.comp), 19 unused.
#ifndef RT_CACHE_GLSL
#define RT_CACHE_GLSL

#define RTC_STRIDE 20
#define RTC_PROBES 8
#define RTC_SCALE 64.0
#define RTC_SAMPLE_MAX 4000.0 // a sample's irradiance is clamped here (fixed point sums stay in range)

uint rtc_hash(uint a) {
    a ^= a >> 16u;
    a *= 0x7feb352du;
    a ^= a >> 15u;
    a *= 0x846ca68bu;
    a ^= a >> 16u;
    return a;
}

// Cell size at a point (meters, a power of two): F.p0.x pixels at its distance from the camera.
float rtc_cell_size(vec3 P) {
    float px = 2.0 * F.cam_right.w / float(F.res.y); // one pixel at unit distance (orthographic: in meters)
    float dist = F.cam_pos.w > 0.5 ? 1.0 : max(length(P - F.cam_pos.xyz), 0.05); // behind the camera too
    float s = max(F.p0.x * px * dist, 0.004);
    return exp2(ceil(log2(s)));
}

int rtc_face(vec3 N) {
    vec3 a = abs(N);
    if (a.x >= a.y && a.x >= a.z) return N.x >= 0.0 ? 0 : 1;
    if (a.y >= a.z) return N.y >= 0.0 ? 2 : 3;
    return N.z >= 0.0 ? 4 : 5;
}

// The cell's key (never 0) and its first table slot.
uint rtc_key(vec3 P, vec3 N, float cell, out uint slot) {
    ivec3 q = ivec3(floor(P / cell));
    int level = int(log2(cell)) + 64;
    uint h = rtc_hash(uint(q.x) * 0x8da6b343u ^ rtc_hash(uint(q.y) * 0xd8163841u ^ rtc_hash(uint(q.z) * 0xcb1ab31fu)));
    h = rtc_hash(h ^ uint(level * 6 + rtc_face(N)));
    uint mask = uint(PC.a.w) - 1u; // entries - 1
    slot = rtc_hash(h ^ 0x68e31da4u) & mask;
    return h | 1u;
}

// Cached irradiance at P: xyz direct, w frames of indirect (0: none yet); ind: indirect. Nothing found: w = -1.
vec4 rtc_lookup(vec3 P, vec3 N, float cell, out vec3 ind) {
    uint slot;
    uint key = rtc_key(P, N, cell, slot);
    uint mask = uint(PC.a.w) - 1u;
    ind = vec3(0.0);
    for (uint k = 0u; k < RTC_PROBES; k++) {
        uint e = ((slot + k) & mask) * RTC_STRIDE;
        if (g_rc[e] != key) continue;
        float nd = uintBitsToFloat(g_rc[e + 16u]), ni = uintBitsToFloat(g_rc[e + 17u]);
        if (!(nd > 0.0)) return vec4(0.0, 0.0, 0.0, -1.0);
        if (ni > 0.0) ind = uintBitsToFloat(uvec3(g_rc[e + 13u], g_rc[e + 14u], g_rc[e + 15u]));
        return vec4(uintBitsToFloat(uvec3(g_rc[e + 10u], g_rc[e + 11u], g_rc[e + 12u])), ni);
    }
    return vec4(0.0, 0.0, 0.0, -1.0);
}

// The probability that a pixel trains P's cell this frame: about RTC_TRAIN_ENOUGH samples a frame per cell. With the
// camera close to a character thousands of pixels fall in the same few cells, and their training rays (and the atomics
// on the same words) were most of the frame (relatório #88: 33 ms at 9 cm from the face against 6 ms at 3 m). By the
// cell's samples of the LAST frame (rt_cache.comp keeps them): 0.25 stopped at this frame's live count, which other
// threads were adding to, so which pixels trained depended on the GPU's order (two renders of a scene differed by up to
// 1.5% under load: test_rt_determinism).
#define RTC_TRAIN_ENOUGH 32u
float rtc_train_probability(vec3 P, vec3 N, float cell) {
    uint slot;
    uint key = rtc_key(P, N, cell, slot);
    uint mask = uint(PC.a.w) - 1u;
    for (uint k = 0u; k < RTC_PROBES; k++) {
        uint e = ((slot + k) & mask) * RTC_STRIDE;
        if (g_rc[e] == key) {
            uint n = g_rc[e + 18u];
            return n > RTC_TRAIN_ENOUGH ? float(RTC_TRAIN_ENOUGH) / float(n) : 1.0;
        }
    }
    return 1.0;
}

// Adds one sample of the irradiance at P to its cell (created when missing): the direct one, and the indirect one when
// has_ind.
void rtc_add(vec3 P, vec3 N, float cell, vec3 Edir, bool has_ind, vec3 Eind) {
    uint slot;
    uint key = rtc_key(P, N, cell, slot);
    uint mask = uint(PC.a.w) - 1u;
    int found = -1;
    for (uint k = 0u; k < RTC_PROBES && found < 0; k++) {
        uint e = ((slot + k) & mask) * RTC_STRIDE;
        uint cur = g_rc[e];
        if (cur == key) found = int(e);
        else if (cur == 0u) {
            uint prev = atomicCompSwap(g_rc[e], 0u, key);
            if (prev == 0u || prev == key) found = int(e);
        }
    }
    if (found < 0) return; // the probe run is full: dropped
    uint e = uint(found);
    Edir = clamp(Edir, vec3(0.0), vec3(RTC_SAMPLE_MAX));
    Eind = clamp(Eind, vec3(0.0), vec3(RTC_SAMPLE_MAX));
    if (any(isnan(Edir)) || any(isnan(Eind))) return;
    g_rc[e + 1u] = uint(F.frame.x);
    atomicAdd(g_rc[e + 2u], uint(Edir.x * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 3u], uint(Edir.y * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 4u], uint(Edir.z * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 5u], 1u);
    if (!has_ind) return;
    atomicAdd(g_rc[e + 6u], uint(Eind.x * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 7u], uint(Eind.y * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 8u], uint(Eind.z * RTC_SCALE + 0.5));
    atomicAdd(g_rc[e + 9u], 1u);
}

#endif
