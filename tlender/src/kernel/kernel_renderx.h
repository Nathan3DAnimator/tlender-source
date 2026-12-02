// Render X: the biased, faster renderer inspired by Redshift (CLAUDE.md, "Redshift"). It shares everything with the
// Ray Tracing engine (closures, lights, nodes, volumes) and changes how the samples are spent:
//   - Irradiance cache (Redshift's Irradiance Point Cloud, the default "Secondary GI Engine"): a cheap prepass
//     stores indirect irradiance in a world-space hash grid; from the second diffuse bounce on, a path reads it
//     instead of tracing further. Cells are a few pixels wide at their distance (Redshift's "Screen Radius"),
//     and the lookup is jittered inside a cell, which filters the grid away.
//   - Adaptive sampling (Redshift's Unified Sampling): pixels stop once their noise is under a threshold.
//   - Gaussian pixel filter, 2.5 px wide (Redshift's default), by importance sampling the camera rays.
//   - Direct lighting cut-off: a light sample weaker than the cut-off traces its shadow ray only with
//     probability (contribution / cut-off) and is divided by it, so the cut-off saves rays without bias.
// Included by kernel_integrator.h, after the helpers it uses.
#ifndef KERNEL_RENDERX_H
#define KERNEL_RENDERX_H

// Cache entry (RX_CACHE_STRIDE uints): key, fixed-point sums of the irradiance (r, g, b), sample count. Sums are
// integers so that every thread can add with a plain atomic add on both sides; stochastic rounding keeps them
// unbiased.
#define RX_CACHE_SCALE 16.0f    // stochastic rounding keeps the averages exact; the headroom goes to the count
#define RX_CACHE_MAX_COUNT 4096u // later samples are dropped: the sums can't overflow (4096 * MAX_E * SCALE < 2^32)
#define RX_CACHE_MIN_COUNT 4u   // samples a cell needs before a path may stop on it
#define RX_CACHE_MAX_E 60000.0f // irradiance clamp of one sample (keeps the sums in 32 bits)
#define RX_CACHE_PROBES 8
#define RX_RETRACE 1.0f         // a lookup needs a ray at least this many cells long
#define RX_UPDATE_VERTICES 16   // points of one prepass path at most (the cache and the roulette stop it sooner)
#define RX_TAIL_NONE 0          // prepass: the last point of a walk has no indirect light (glossy, budget)
#define RX_TAIL_SAMPLE 1        // its sampled direction missed the scene: one irradiance sample of the World
#define RX_TAIL_CACHE 2         // the cache answered for it

KFN bool rx_engine(KG_ARG) { return KERNEL_FEATURE_RENDERX != 0 && kd_int(kg, KD_ENGINE) == KENGINE_X; }
KFN bool rx_cache_enabled(KG_ARG) { return rx_engine(kg) && (kd_int(kg, KD_X_FLAGS) & KD_X_CACHE) != 0; }

// --- Pixel filter ----------------------------------------------------------------------

// Offset (pixels) of a camera sample from the pixel center: the inverse CDF of the filter in the filter table.
KFN float rx_filter_offset(KG_ARG, float u) { return lut_1d(kg, FILTER_TABLE_OFFSET, FILTER_TABLE_SIZE, u); }

// --- Irradiance cache --------------------------------------------------------------------

KSTRUCT(RxCacheValue)
struct RxCacheValue {
    vec3 E;     // indirect irradiance (W/m^2)
    bool valid; // the cell has enough samples
};

// Cell size: cache radius in pixels, at the point's distance from the camera.
KFN float rx_cell_size(KG_ARG, vec3 P) {
    float dist = v3_len(v3_sub(P, kd_vec3(kg, KD_CAM_POS)));
    float s = (kd_float(kg, KD_PIXEL_BASE) + kd_float(kg, KD_PIXEL_SPREAD) * dist) * kd_float(kg, KD_X_CACHE_RADIUS);
    return fmaxf(s, 1e-4f);
}

// One of 6 bins by the dominant axis of the normal: the two sides of a wall don't share cells.
KFN kuint rx_normal_bin(vec3 n) {
    vec3 a = v3_abs(n);
    if (a.x >= a.y && a.x >= a.z) return n.x < 0.0f ? 1u : 0u;
    if (a.y >= a.z) return n.y < 0.0f ? 3u : 2u;
    return n.z < 0.0f ? 5u : 4u;
}

// Hash of the cell (power-of-two size) holding P; never 0, which marks an empty entry. P moves half a cell off the
// surface first: a wall right on a cell boundary (z = 0, x = 3...) would otherwise fall on either side by rounding.
KFN kuint rx_cell_key(vec3 P, vec3 N, float size) {
    int level = KINT(floorf(log2f(size)));
    float cell = exp2f(KFLOAT(level));
    P = v3_add(P, v3_scale(N, 0.5f * cell));
    kuint h = hash_u32(KUINT(level + 128) * 8u + rx_normal_bin(N));
    h = hash_combine(h, KUINT(KINT(floorf(P.x / cell))));
    h = hash_combine(h, KUINT(KINT(floorf(P.y / cell))));
    h = hash_combine(h, KUINT(KINT(floorf(P.z / cell))));
    return h == 0u ? 1u : h;
}

// First uint of the entry holding key, -1 if absent. insert: in the table being built, claiming an empty entry (-1
// if the probes are full); otherwise in the finished cache. Both tables have the same layout: the finished one is a
// copy of the other.
KFN int rx_cache_find(KG_ARG, kuint key, bool insert) {
    kuint mask = KUINT(kd_int(kg, KD_X_CACHE_MASK));
    kuint slot = hash_u32(key ^ 0x68e31da4u) & mask;
    for (int i = 0; i < RX_CACHE_PROBES; i++) {
        int base = KINT(slot) * RX_CACHE_STRIDE;
        kuint k = insert ? kcache_wload(kg, base) : kcache_load(kg, base);
        if (k == key) return base;
        if (k == 0u) {
            if (!insert) return -1;
            kuint found = kcache_cas(kg, base, 0u, key);
            if (found == 0u || found == key) return base;
        }
        slot = (slot + 1u) & mask;
    }
    return -1;
}

// One irradiance sample into the table being built. Sums are integers: the result doesn't depend on the order of
// the threads.
KFN void rx_cache_add(KG_ARG, vec3 P, vec3 N, vec3 E, float u_round) {
    int base = rx_cache_find(kg, rx_cell_key(P, N, rx_cell_size(kg, P)), true);
    if (base < 0 || !v3_is_finite(E)) return;
    // The count goes first: a thread past the limit takes its increment back, so the sums can't overflow even when
    // many threads reach a full cell at once.
    if (kcache_add(kg, base + 4, 1u) >= RX_CACHE_MAX_COUNT) {
        kcache_add(kg, base + 4, 0xFFFFFFFFu);
        return;
    }
    E = v3_min(v3_clamp_min(E, 0.0f), v3_splat(RX_CACHE_MAX_E));
    kcache_add(kg, base + 1, KUINT(E.x * RX_CACHE_SCALE + u_round));
    kcache_add(kg, base + 2, KUINT(E.y * RX_CACHE_SCALE + u_round));
    kcache_add(kg, base + 3, KUINT(E.z * RX_CACHE_SCALE + u_round));
}

// Cached irradiance around P, reached by a ray of length ray_t: the lookup point moves randomly inside a cell in the
// tangent plane, so neighboring cells blend instead of showing their edges. A ray shorter than the cell (a corner, a
// contact) means the irradiance changes faster than the cache can follow: no answer, the path traces on (Redshift's
// Retrace Threshold, 1 cell).
KFN RxCacheValue rx_cache_lookup(KG_ARG, vec3 P, vec3 N, float ray_t, float2 u) {
    RxCacheValue r;
    r.E = v3_zero();
    r.valid = false;
    float size = rx_cell_size(kg, P);
    if (ray_t < RX_RETRACE * size) return r;
    Frame f = frame_from_normal(N);
    vec3 Pj = v3_add(P, v3_add(v3_scale(f.t, (u.x - 0.5f) * size), v3_scale(f.b, (u.y - 0.5f) * size)));
    int base = rx_cache_find(kg, rx_cell_key(Pj, N, size), false);
    if (base < 0) return r;
    kuint n = kcache_load(kg, base + 4);
    if (n < RX_CACHE_MIN_COUNT) return r;
    float inv = 1.0f / (KFLOAT(n) * RX_CACHE_SCALE);
    r.E = v3(KFLOAT(kcache_load(kg, base + 1)) * inv, KFLOAT(kcache_load(kg, base + 2)) * inv,
             KFLOAT(kcache_load(kg, base + 3)) * inv);
    r.valid = true;
    return r;
}

// The cache stands in for points whose reflection is mostly diffuse: their indirect light is then albedo * E / pi.
// Glossy, glass and mirror points keep tracing.
KFN bool rx_diffuse_dominant(Closure c) {
    float d = 0.0f;
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        int t = CLOSURE_LOBE(c, i).type;
        if (t == LOBE_DIFFUSE || t == LOBE_SHEEN || t == LOBE_SUBSURFACE) d += CLOSURE_LOBE(c, i).sample_weight;
    }
    return d > 0.5f * c.sum_sample_weight;
}

// Direct light at a surface point from one sampled light, with full weight (the prepass adds no light hits).
KFN vec3 rx_direct_light(KG_ARG, ShadingData sd, Closure c, kuint seed, int sample_index, int dv) {
    if (kd_int(kg, KD_NUM_LIGHTS) <= 0 || !closure_has_nonsingular(c)) return v3_zero();
    float2 up = path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT_PICK));
    LightPick lpk = light_pick(kg, sd.P, closure_reflect_only(c) ? sd.N : v3_zero(), up.x);
    int li = lpk.li >= 0 ? lpk.li : 0;
    float sel = lpk.li >= 0 ? lpk.pdf : 0.0f;
    KLight l = light_fetch(kg, li);
    if (KERNEL_FEATURE_LIGHT_EXTRA != 0 && l.link != -1 && !light_set_has(l.link, object_light_set(kg, sd.object))) return v3_zero(); // light linking
    LightSample ls = light_sample(kg, l, sd.P, path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT)));
    if (!ls.valid || !(sel > 0.0f)) return v3_zero();
    BsdfEval e = closure_eval(kg, c, sd, ls.wi);
    if (v3_is_zero(e.f)) return v3_zero();
    vec3 Le = ls.prim >= 0 ? light_triangle_emission(kg, ls, sd.P) : ls.L;
    vec3 contrib = v3_scale(v3_mul(e.f, Le), 1.0f / (sel * (ls.pdf > 0.0f ? ls.pdf : 1.0f)));
    if (v3_is_zero(contrib)) return contrib;
    vec3 so = kd_smooth(kg) ? shadow_ray_origin(kg, sd, ls.wi) : offset_ray(sd.P, sd.Ng, ls.wi);
    if ((l.flags & KLF_NO_SHADOW) != 0) return contrib;
    return v3_mul(contrib, shadow_transmittance(kg, volume_stack_empty(), so, ls.wi, ls.dist * 0.9999f, 0.5f, l.shadow_link));
}

// Pixel (index inside its stride x stride block) that a prepass iteration traces from.
KFN int rx_block_pixel(int bx, int by, int iteration, int stride) {
    kuint h = hash_combine(hash_combine(KUINT(bx), KUINT(by)), KUINT(iteration));
    return KINT(h % KUINT(stride * stride));
}

// One prepass path from pixel (px, py): a cosine-weighted walk over diffuse points, each of which gets one
// irradiance sample. The light reflected by a point is computed backwards along the walk. From its third point on,
// the walk stops at the first cell the cache can already answer for (earlier iterations), or else plays Russian
// roulette: every sample is then unbiased (a fixed length would leave the deep points without their last bounces,
// and their dark samples would stay in the cells).
KFN void rx_cache_update_path(KG_ARG, int px, int py, int iteration) {
    kuint seed = hash_combine(hash_u32(KUINT(py * kd_int(kg, KD_WIDTH) + px)), 0x52584341u);
    Ray ray = camera_ray(kg, px, py, seed, iteration);
    if (ray.tmax < 0.0f) return; // outside a fisheye's circle
    vec3 o = ray.o, d = ray.d;
    vec3 vP[RX_UPDATE_VERTICES], vN[RX_UPDATE_VERTICES], vDirect[RX_UPDATE_VERTICES], vAlbedo[RX_UPDATE_VERTICES];
    float vRR[RX_UPDATE_VERTICES]; // 1 / survival probability of the roulette at the point (1: no roulette)
    bool vCache[RX_UPDATE_VERTICES];
    int nv = 0;
    int tail = RX_TAIL_NONE; // what the last point's irradiance is
    vec3 tail_E = v3_zero();
    for (int k = 0; k < RX_UPDATE_VERTICES + 4; k++) {
        Hit h = scene_intersect(kg, o, d, k == 0 ? ray.tmax : K_INF);
        if (!h.hit) {
            if (nv > 0) {
                tail = RX_TAIL_SAMPLE;
                tail_E = v3_scale(world_map_radiance(kg, d), K_PI); // cosine sampling: E = pi * L (the World's map)
            }
            break;
        }
        ShadingData sd = shading_setup(kg, h, o, d);
        sd.path_flag = nv == 0 ? PATH_CAMERA : PATH_DIFFUSE | PATH_REFLECT;
        sd.ray_depth = sd.diffuse_depth = nv;
        Closure c = shader_eval_surface(kg, sd, true);
        c.sss_diffuse = true; // the cache stores irradiance: a subsurface lobe counts as the diffuse it averages to
        bool cacheable = closure_has_nonsingular(c) && rx_diffuse_dominant(c);
        if (nv == 0 && !cacheable) { // glass or mirror in front of the camera: find what it shows
            BsdfSample bs = closure_sample(kg, c, sd, path_rng_2d(seed, iteration, path_dim(k, RNG_LOBE)).x,
                                           path_rng_2d(seed, iteration, path_dim(k, RNG_BSDF)),
                                           path_rng_2d(seed, iteration, path_dim(k, RNG_PHASE)).x);
            if (bs.label == LABEL_NONE) break;
            o = offset_ray(sd.P, sd.Ng, bs.wi);
            d = bs.wi;
            continue;
        }
        vP[nv] = sd.P;
        vN[nv] = sd.Ng;
        vAlbedo[nv] = c.albedo;
        vCache[nv] = cacheable;
        vRR[nv] = 1.0f;
        vDirect[nv] = nv > 0 ? rx_direct_light(kg, sd, c, seed, iteration, k) : v3_zero();
        nv++;
        if (!cacheable || nv == RX_UPDATE_VERTICES) break; // glossy point: its own indirect light is dropped
        if (nv >= 3) {
            RxCacheValue cv = rx_cache_lookup(kg, sd.P, sd.Ng, h.t, path_rng_2d(seed, iteration, path_dim(k, RNG_RX_CACHE)));
            if (cv.valid) {
                tail = RX_TAIL_CACHE;
                tail_E = cv.E;
                break;
            }
            float q = clampf(v3_max_comp(c.albedo), 0.05f, 0.95f);
            if (path_rng_2d(seed, iteration, path_dim(k, RNG_LOBE)).y >= q) break;
            vRR[nv - 1] = 1.0f / q;
        }
        Frame f = frame_from_normal(sd.N);
        vec3 wi = frame_to_world(f, sample_cos_hemisphere(path_rng_2d(seed, iteration, path_dim(k, RNG_BSDF))));
        if (v3_dot(wi, sd.Ng) <= 0.0f) break;
        o = offset_ray(sd.P, sd.Ng, wi);
        d = wi;
    }
    // Backwards. E: irradiance at point j through the direction it sampled (the next point's light, or the tail for
    // the last point), written as the point's sample; the roulette weight goes only into what j sends back, which keeps
    // the earlier points unbiased. Lout: light leaving j toward the previous point.
    vec3 Lout = v3_zero();
    for (int j = RX_UPDATE_VERTICES - 1; j >= 0; j--) {
        if (j >= nv) continue;
        bool last = j == nv - 1;
        vec3 E = last ? tail_E : v3_scale(Lout, K_PI);
        bool known = !last || tail != RX_TAIL_NONE;
        if (vCache[j] && (!last || tail == RX_TAIL_SAMPLE))
            rx_cache_add(kg, vP[j], vN[j], E, path_rng_2d(seed, iteration, path_dim(j, RNG_RX_CACHE)).x);
        float rr = last && tail == RX_TAIL_CACHE ? 1.0f : vRR[j];
        Lout = v3_add(vDirect[j], known && vCache[j] ? v3_scale(v3_mul(vAlbedo[j], E), rr * K_1_PI) : v3_zero());
    }
}

// --- Adaptive sampling ---------------------------------------------------------------------

KFN vec3 rx_display(vec3 x) { // x / (1 + x): saturates like a view transform, so overexposed pixels can stop
    x = v3_clamp_min(x, 0.0f);
    return v3_div(x, v3_add(x, v3_one()));
}

// Noise of a pixel from the mean of all its samples (I) and of the even ones (A): Cycles' formula (the difference
// relative to the square root of the brightness), on display-like values.
KFN float rx_pixel_error(vec3 sum, float n, vec3 even_sum, float n_even) {
    if (n < 2.0f || n_even < 1.0f) return K_INF;
    vec3 I = rx_display(v3_scale(sum, 1.0f / n)), A = rx_display(v3_scale(even_sum, 1.0f / n_even));
    vec3 diff = v3_abs(v3_sub(I, A));
    return (diff.x + diff.y + diff.z) / (1e-4f + sqrtf(I.x + I.y + I.z));
}

#endif
