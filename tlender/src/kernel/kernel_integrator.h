// Path tracer shared by the CPU and GPU renderers: camera ray, shading setup and the path loop
// with next event estimation and multiple importance sampling (power heuristic), through
// surfaces and participating media.
#ifndef KERNEL_INTEGRATOR_H
#define KERNEL_INTEGRATOR_H

#include "kernel_light.h"
#include "kernel_camera.h"
#include "kernel_motion.h"
#include "kernel_random.h"
#include "kernel_volume.h"
#include "kernel_fog.h"
#include "kernel_lighttree.h"

#define MAX_PATH_VERTICES 256
#define MAX_SHADOW_SURFACES 64

KSTRUCT(PathResult)
struct PathResult {
    vec3 L;
    vec3 albedo; // first-hit denoiser guides
    vec3 normal;
    float2 motion; // the Vector pass: the first hit's motion on the image over the motion interval (kernel_motion.h)
    float alpha;   // Film > Transparent: 1 - what of the camera ray reached the World (straight or through transparent
                   // surfaces and media), whose light is then left out (Cycles' L_transparent); 1 without it
};

// Film > Transparent (KD_FLAG_FILM_TRANSPARENT): a camera ray that leaves the scene without scattering shows no World;
// the transparency is the throughput it kept (Cycles' film_transparent: refraction and reflections still see it).
// Returns the pixel's alpha for this path, or -1 when the World shows (no Film > Transparent, or the path scattered).
// PATH_MONO_*: the throughput has one channel left (a dispersive glass then refracts that channel only). The extended
// module only (the dispersion is there).
KFN int path_mono_flag(vec3 T) {
    if (KERNEL_FEATURE_HAIR == 0) return 0;
    if (T.y == 0.0f && T.z == 0.0f) return T.x != 0.0f ? PATH_MONO_R : 0;
    if (T.x == 0.0f && T.z == 0.0f) return T.y != 0.0f ? PATH_MONO_G : 0;
    if (T.x == 0.0f && T.y == 0.0f) return T.z != 0.0f ? PATH_MONO_B : 0;
    return 0;
}

KFN float film_transparent_alpha(KG_ARG, int path_flag, vec3 T) {
    if (path_flag != PATH_CAMERA || (kd_int(kg, KD_FLAGS) & KD_FLAG_FILM_TRANSPARENT) == 0) return -1.0f;
    float t = (T.x + T.y + T.z) * (1.0f / 3.0f);
    return 1.0f - (t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t));
}

// A sphere (a particle): its "triangle" record holds the center (p0) and the radius (p1.x). The normal is the exact
// one (shading and geometric alike); UVs are longitude and latitude around its Z.
KFN ShadingData shading_setup_sphere(KG_ARG, Hit h, vec3 o, vec3 d) {
    KTriangle s = fetch_triangle(kg, h.prim);
    ShadingData sd;
    sd.P = v3_madd(o, d, h.t);
    vec3 n = v3_norm(v3_sub(sd.P, mb_sphere_center(kg, s.p0, v3(s.p1.y, s.p1.z, s.p2.x)))); // S35: where it is at the path's time
    sd.backfacing = v3_dot(n, d) > 0.0f;
    sd.Ng = sd.backfacing ? v3_neg(n) : n;
    sd.N = sd.Ng;
    sd.wo = v3_neg(d);
    sd.uv = make_float2(0.5f + atan2f(n.y, n.x) * (0.5f * K_1_PI), 0.5f + asinf(clampf(n.z, -1.0f, 1.0f)) * K_1_PI);
    vec3 t = v3(-n.y, n.x, 0.0f);
    sd.dPdu = v3_dot(t, t) > 1e-12f ? v3_norm(t) : v3(1.0f, 0.0f, 0.0f);
    sd.dudP = v3_zero();
    sd.dvdP = v3_zero();
    sd.Po = sd.P;
    sd.generated = object_generated(kg, s.object, sd.P);
    sd.mat = s.mat;
    sd.object = s.object;
    sd.prim = h.prim;
    sd.light = -1;
    sd.info = s.info;
    sd.kind = s.kind;
    sd.ray_t = h.t;
    sd.footprint = kd_float(kg, KD_PIXEL_BASE) + kd_float(kg, KD_PIXEL_SPREAD) * h.t;
    sd.path_flag = PATH_CAMERA;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    return sd;
}

KFN ShadingData shading_setup(KG_ARG, Hit h, vec3 o, vec3 d) {
    if (KERNEL_FEATURE_SPHERES != 0 && h.prim >= kd_int(kg, KD_NUM_TRIS)) return shading_setup_sphere(kg, h, o, d);
    KTriangle tri = fetch_triangle(kg, h.prim);
    float w = 1.0f - h.u - h.v;
    ShadingData sd;
    sd.P = v3_add(v3_add(v3_scale(tri.p0, w), v3_scale(tri.p1, h.u)), v3_scale(tri.p2, h.v));
    vec3 e1 = v3_sub(tri.p1, tri.p0), e2 = v3_sub(tri.p2, tri.p0);
    vec3 nc = v3_cross(e1, e2);
    vec3 ng = v3_norm(nc);
    sd.backfacing = v3_dot(ng, d) > 0.0f;
    sd.Ng = sd.backfacing ? v3_neg(ng) : ng;
    vec3 n = v3_norm(v3_add(v3_add(v3_scale(tri.n0, w), v3_scale(tri.n1, h.u)), v3_scale(tri.n2, h.v)));
    if (v3_dot(n, n) < 0.5f) n = ng;
    if (sd.backfacing) n = v3_neg(n);
    sd.wo = v3_neg(d);
    // Keep the shading normal facing the viewer (smooth normals near silhouettes).
    float cn = v3_dot(n, sd.wo);
    if (cn < 0.01f) n = v3_norm(v3_add(n, v3_scale(sd.wo, 0.01f - cn)));
    sd.N = n;
    sd.uv = make_float2(tri.uv0.x * w + tri.uv1.x * h.u + tri.uv2.x * h.v, tri.uv0.y * w + tri.uv1.y * h.u + tri.uv2.y * h.v);
    float du1 = tri.uv1.x - tri.uv0.x, dv1 = tri.uv1.y - tri.uv0.y, du2 = tri.uv2.x - tri.uv0.x, dv2 = tri.uv2.y - tri.uv0.y;
    float det = du1 * dv2 - dv1 * du2;
    sd.dPdu = fabsf(det) > 1e-12f ? v3_norm(v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), 1.0f / det))
                                  : v3_norm(e1);
    // Gradients of the barycentric coordinates in the triangle's plane give the UV gradients.
    float nn = v3_dot(nc, nc);
    vec3 ga = nn > 0.0f ? v3_scale(v3_cross(e2, nc), 1.0f / nn) : v3_zero();
    vec3 gb = nn > 0.0f ? v3_scale(v3_cross(nc, e1), 1.0f / nn) : v3_zero();
    sd.dudP = v3_add(v3_scale(ga, du1), v3_scale(gb, du2));
    sd.dvdP = v3_add(v3_scale(ga, dv1), v3_scale(gb, dv2));
    // Hair ribbons: dPdu is the fiber's tangent, root to tip (Cycles' curves; the hair closures read it)
    if (KERNEL_FEATURE_HAIR != 0 && tri.kind == KPRIM_HAIR && fabsf(det) > 1e-12f)
        sd.dPdu = v3_safe_normalize(v3_scale(v3_sub(v3_scale(e2, du1), v3_scale(e1, du2)), 1.0f / det));
    // A moving object's texture space moves with it (kernel_motion.h)
    sd.Po = KERNEL_FEATURE_SPHERES != 0 && mb_moving(kg, h.prim) ? mb_rest_point(kg, h.prim, tri.object, ktime(kg), h.u, h.v) : sd.P;
    sd.generated = object_generated(kg, tri.object, sd.Po);
    sd.mat = tri.mat;
    sd.object = tri.object;
    sd.prim = h.prim;
    sd.light = tri.light;
    sd.info = tri.info;
    sd.kind = tri.kind;
    sd.ray_t = h.t;
    sd.footprint = kd_float(kg, KD_PIXEL_BASE) + kd_float(kg, KD_PIXEL_SPREAD) * h.t;
    sd.path_flag = PATH_CAMERA;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    return sd;
}

// Ray origin just off the surface, on the side of direction `dir`.
KFN vec3 offset_ray(vec3 P, vec3 Ng, vec3 dir) {
    float eps = 1e-4f * fmaxf(1.0f, fmaxf(fabsf(P.x), fmaxf(fabsf(P.y), fabsf(P.z))));
    return v3_add(P, v3_scale(Ng, v3_dot(dir, Ng) > 0.0f ? eps : -eps));
}

// Cycles' shadow_ray_smooth_surface_offset: how far the smooth surface the corner normals describe lies above the flat
// triangle t at P (a parabola over the triangle, held under the corners' linear envelope), along the interpolated
// normal. Ng: the geometric normal on the side the light is.
KFN vec3 smooth_surface_offset(KTriangle t, vec3 P, vec3 Ng) {
    vec3 e1 = v3_sub(t.p1, t.p0), e2 = v3_sub(t.p2, t.p0), ep = v3_sub(P, t.p0);
    float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), dp1 = v3_dot(ep, e1), dp2 = v3_dot(ep, e2);
    float den = d11 * d22 - d12 * d12;
    float v = den != 0.0f ? (d22 * dp1 - d12 * dp2) / den : 0.0f; // weights of p1 and p2 (Cycles' sd->u, sd->v)
    float w = den != 0.0f ? (d11 * dp2 - d12 * dp1) / den : 0.0f;
    float u = 1.0f - v - w;
    vec3 Pl = v3_add(v3_add(v3_scale(t.p0, u), v3_scale(t.p1, v)), v3_scale(t.p2, w));
    vec3 n = v3_add(v3_add(v3_scale(t.n0, u), v3_scale(t.n1, v)), v3_scale(t.n2, w)); // not normalized, as in Cycles
    float a = v3_dot(v3_sub(t.n2, t.n0), v3_sub(t.p0, t.p2));
    float b = v3_dot(v3_sub(t.n2, t.n1), v3_sub(t.p1, t.p2));
    float c = v3_dot(v3_sub(t.n1, t.n0), v3_sub(t.p1, t.p0));
    float h = a * u * (u - 1.0f) + (a + b + c) * u * v + b * v * (v - 1.0f);
    if (v3_dot(n, Ng) > 0.0f) {
        float h0 = fmaxf(fmaxf(v3_dot(v3_sub(t.p1, t.p0), t.n0), v3_dot(v3_sub(t.p2, t.p0), t.n0)), 0.0f);
        float h1 = fmaxf(fmaxf(v3_dot(v3_sub(t.p0, t.p1), t.n1), v3_dot(v3_sub(t.p2, t.p1), t.n1)), 0.0f);
        float h2 = fmaxf(fmaxf(v3_dot(v3_sub(t.p0, t.p2), t.n2), v3_dot(v3_sub(t.p1, t.p2), t.n2)), 0.0f);
        h0 = fmaxf(v3_dot(v3_sub(t.p0, Pl), t.n0) + h0, 0.0f);
        h1 = fmaxf(v3_dot(v3_sub(t.p1, Pl), t.n1) + h1, 0.0f);
        h2 = fmaxf(v3_dot(v3_sub(t.p2, Pl), t.n2) + h2, 0.0f);
        h = fmaxf(fminf(fminf(h0, h1), h2), h * 0.5f);
    } else { // the corner normals point against Ng (flipped faces)
        float h0 = fmaxf(fmaxf(v3_dot(v3_sub(t.p0, t.p1), t.n0), v3_dot(v3_sub(t.p0, t.p2), t.n0)), 0.0f);
        float h1 = fmaxf(fmaxf(v3_dot(v3_sub(t.p1, t.p0), t.n1), v3_dot(v3_sub(t.p1, t.p2), t.n1)), 0.0f);
        float h2 = fmaxf(fmaxf(v3_dot(v3_sub(t.p2, t.p0), t.n2), v3_dot(v3_sub(t.p2, t.p1), t.n2)), 0.0f);
        h0 = fmaxf(v3_dot(v3_sub(Pl, t.p0), t.n0) + h0, 0.0f);
        h1 = fmaxf(v3_dot(v3_sub(Pl, t.p1), t.n1) + h1, 0.0f);
        h2 = fmaxf(v3_dot(v3_sub(Pl, t.p2), t.n2) + h2, 0.0f);
        h = fminf(-fminf(fminf(h0, h1), h2), h * 0.5f);
    }
    return v3_scale(n, h);
}

// Origin of a shadow ray from surface point sd towards L. Cycles' shadow_ray_offset with its Shadow Terminator Geometry
// Offset (0.1, Blender's default): on a smooth triangle whose light is near the terminator (the shading or the geometric
// normal almost perpendicular to L) the ray starts on the smooth surface above the flat triangle, so the faces don't
// shadow themselves in steps. It skips its own triangle (the offset off the surface) unless L is behind the triangle,
// which then is meant to block it. Where the shading normal is the geometric one within 0.8 degrees (flat faces, and the
// middle of smooth ones) both see L on the same side but for a sliver of no light: the triangle isn't even fetched.
KFN vec3 shadow_ray_origin(KG_ARG, ShadingData sd, vec3 L) {
    const float cutoff = 0.1f;
    float NL = v3_dot(sd.N, L);
    vec3 Ng = NL < 0.0f ? v3_neg(sd.Ng) : sd.Ng;
    NL = fabsf(NL);
    float NgL = v3_dot(Ng, L);
    float amount = NL < cutoff ? clampf(2.0f - (NgL + NL) / cutoff, 0.0f, 1.0f) : clampf(1.0f - NgL / cutoff, 0.0f, 1.0f);
    if (amount > 0.0f && v3_dot(sd.N, sd.Ng) < 0.9999f) {
        KTriangle t = fetch_triangle(kg, sd.prim);
        // a flat face has the face normal at every corner
        bool curved = t.n0.x != t.n1.x || t.n0.y != t.n1.y || t.n0.z != t.n1.z || t.n0.x != t.n2.x || t.n0.y != t.n2.y ||
                      t.n0.z != t.n2.z;
        if (curved) {
            vec3 P = v3_add(sd.P, v3_scale(smooth_surface_offset(t, sd.P, Ng), amount));
            return NgL > 0.0f ? offset_ray(P, sd.Ng, L) : P;
        }
    }
    return offset_ray(sd.P, sd.Ng, L);
}

// Cycles' sample clamping: limit the sum of the channels. Emission a ray reaches counts at the bounce before it (as
// Cycles' kernel_accum_emission: what the first BSDF bounce sees of a light is direct light).
KFN vec3 clamp_contribution(KG_ARG, vec3 L, int bounce) {
    float limit = bounce > 0 ? kd_float(kg, KD_CLAMP_INDIRECT) : kd_float(kg, KD_CLAMP_DIRECT);
    float sum = v3_sum(v3_abs(L));
    if (limit > 0.0f && sum > limit) L = v3_scale(L, limit / sum);
    return L;
}

// Light channels (light groups, the light mixer): the renderers that accumulate them define kernel_lightgroup_add
// before including this file (render.c, pt.comp); a contribution goes to the image and to the channel of its light.
#ifndef KERNEL_LIGHTGROUPS_IMPL
KFN void kernel_lightgroup_add(KG_ARG, int channel, vec3 c) {}
#endif

// The first surface's guides for DLSS Ray Reconstruction (dlss.h): diffuse and specular albedo and roughness from the
// closure's lobes, and the hit position. The GPU path tracer defines KERNEL_GUIDES_ADD before including this file
// (pt.comp: written only while a DLSS view asks for them); elsewhere it is nothing (no copy of the closure).
#ifndef KERNEL_GUIDES_ADD
#define KERNEL_GUIDES_ADD(kg, c, P, N, d)
#endif

// A lighting flag of the scene (KD_FLAGS), read where it is used: kept in locals the flags would live across the inlined
// shading code, and the SSA pass of the modules with nodes went over SPIR-V's id limit.
KFN bool lt_flag(KG_ARG, int flag) { return KERNEL_FEATURE_LIGHT_EXTRA != 0 && (kd_int(kg, KD_FLAGS) & flag) != 0; }
#define LT_LINKING lt_flag(kg, KD_FLAG_LINKING)
#define LT_CHANNELS lt_flag(kg, KD_FLAG_LIGHTGROUPS)
#define LT_PORTALS (KERNEL_FEATURE_LAMPS != 0 && lt_flag(kg, KD_FLAG_PORTALS))
// A light's channel, shadow linking mask (-2: it casts no shadows) by index
KFN int light_shadow_mask(KG_ARG, int i) {
    int b = kd_int(kg, KD_LIGHT_OFFSET) + i * KL_SIZE;
    return (kfetch_int(kg, b + KL_FLAGS) & KLF_NO_SHADOW) != 0 ? -2 : lt_flag(kg, KD_FLAG_SHADOW_LINKING) ? kfetch_int(kg, b + KL_SHADOW_LINK) : -1;
}

// Visibility of a light sample through transparent surfaces and media, starting in medium vs. shadow_mask: the
// blocker light sets that shadow the light (shadow linking; -1: every object).
KFN vec3 shadow_transmittance(KG_ARG, VolumeStack vs, vec3 o, vec3 d, float dist, float u_jitter, int shadow_mask) {
    bool transparent = (kd_int(kg, KD_FLAGS) & KD_FLAG_TRANSPARENT_SHADOWS) != 0;
    bool volumes = KERNEL_FEATURE_VOLUME != 0 && (kd_int(kg, KD_FLAGS) & KD_FLAG_VOLUMES) != 0;
    bool linked = KERNEL_FEATURE_LIGHT_EXTRA != 0 && shadow_mask != -1;
    if (!transparent && !linked && !(volumes && volume_present(kg, vs)))
        return scene_occluded(kg, o, d, dist) ? v3_zero() : v3_one();
    int max_transparent = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TRANSPARENT);
    vec3 T = v3_one();
    int passed = 0; // transparent surfaces crossed (objects left out by shadow linking don't count)
    for (int i = 0; i <= MAX_SHADOW_SURFACES; i++) {
        Hit h = scene_intersect(kg, o, d, dist);
        float seg = h.hit ? h.t : dist;
        if (volumes && volume_present(kg, vs)) T = v3_mul(T, volume_transmittance(kg, vs, o, d, seg, u_jitter));
        if (!h.hit) return T;
        if (passed >= max_transparent || i == MAX_SHADOW_SURFACES || v3_max_comp(T) <= 0.0f) break;
        ShadingData sd = shading_setup(kg, h, o, d);
        if (linked && !light_set_has(shadow_mask, object_shadow_set(kg, sd.object))) { // casts no shadow of this light
            o = offset_ray(sd.P, sd.Ng, d);
            dist -= h.t;
            continue;
        }
        passed++;
        if ((material_flags(kg, sd.mat) & KMAT_FLAG_SHADOW_PASS) == 0) return v3_zero();
        sd.path_flag = PATH_SHADOW;
        Closure c = shader_eval_surface_site(kg, sd, false, SVMG_SHADOW);
        T = v3_mul(T, c.transparent);
        if (v3_max_comp(T) <= 0.0f) return T;
        vs = volume_stack_cross(kg, vs, sd);
        o = offset_ray(sd.P, sd.Ng, d);
        dist -= h.t;
    }
    return v3_zero();
}

// Radiance of an emissive triangle at a sampled point, seen from P.
KFN vec3 light_triangle_emission(KG_ARG, LightSample ls, vec3 P) {
    Hit h;
    h.hit = true;
    h.t = ls.dist;
    h.prim = ls.prim;
    h.u = ls.u;
    h.v = ls.v;
    ShadingData sd = shading_setup(kg, h, P, ls.wi);
    sd.path_flag = PATH_SHADOW;
    return shader_eval_surface_site(kg, sd, false, SVMG_EMIT).emission;
}

KFN float light_area(KG_ARG, int li) { return kfetch(kg, kd_int(kg, KD_LIGHT_OFFSET) + li * KL_SIZE + KL_AREA); }

#include "kernel_subsurface.h"
// --- Volumetric fog and light volumes (kernel_fog.h): part of the light extra feature, so scenes without them don't
// pay for the code (KD_FLAG_FOG, KD_FLAG_LVOL) ---------------------------------------------------------------------
#define LT_FOG lt_flag(kg, KD_FLAG_FOG)
#define LT_LVOL lt_flag(kg, KD_FLAG_LVOL)

KFN KFog fog_fetch(KG_ARG) {
    KFog f = fog_empty();
    if (!LT_FOG) return f;
    int b = kd_int(kg, KD_FOG_OFFSET);
    f.density = kfetch(kg, b + KFOG_DENSITY);
    f.height = kfetch(kg, b + KFOG_HEIGHT);
    f.falloff = kfetch(kg, b + KFOG_FALLOFF);
    f.albedo = kfetch3(kg, b + KFOG_ALBEDO);
    f.g = kfetch(kg, b + KFOG_ANISO);
    f.emission = kfetch3(kg, b + KFOG_EMISSION);
    f.start = kfetch(kg, b + KFOG_START);
    f.dist = kfetch(kg, b + KFOG_DISTANCE);
    f.noise = kfetch(kg, b + KFOG_NOISE);
    f.noise_scale = kfetch(kg, b + KFOG_NOISE_SCALE);
    f.wind = kfetch3(kg, b + KFOG_WIND);
    f.time = kfetch(kg, b + KFOG_TIME);
    f.center = kfetch3(kg, b + KFOG_CENTER);
    return f;
}

// Lamp li's volumetric record (the defaults for triangle lights and scenes without any)
KFN KLightVol lvol_fetch(KG_ARG, int li) {
    KLightVol v = lvol_default();
    if (!LT_LVOL || li < 0 || li >= kd_int(kg, KD_NUM_LAMPS)) return v;
    int b = kd_int(kg, KD_LVOL_OFFSET) + li * KLV_SIZE;
    v.scatter = kfetch(kg, b + KLV_SCATTER);
    v.density = kfetch(kg, b + KLV_DENSITY);
    v.range = kfetch(kg, b + KLV_RANGE);
    v.g = kfetch(kg, b + KLV_ANISO);
    v.noise = kfetch(kg, b + KLV_NOISE);
    v.noise_scale = kfetch(kg, b + KLV_NOISE_SCALE);
    v.shadows = kfetch_int(kg, b + KLV_SHADOWS) != 0;
    v.soft = kfetch(kg, b + KLV_SOFT);
    return v;
}

// What lamp li sends into the fog (Unreal's volumetric scattering intensity)
KFN float lamp_fog_scatter(KG_ARG, int li) { return LT_LVOL ? lvol_fetch(kg, li).scatter : 1.0f; }

// The light the lamps' light volumes scatter toward the ray's origin over [0, tmax] (one equiangular sample and one
// shadow ray per lamp with a volume), through the fog (its height profile: the mean of the noise).
KFN vec3 lvol_segment(KG_ARG, KFog fg, vec3 o, vec3 d, float tmax, kuint seed, int sample_index, int dv) {
    vec3 L = v3_zero();
    int nlamps = kd_int(kg, KD_NUM_LAMPS);
    float2 ub = path_rng_2d(seed, sample_index, RNG_FOG + 4 * dv + 1);
    float2 ul = path_rng_2d(seed, sample_index, RNG_FOG + 4 * dv + 2);
    for (int li = 0; li < nlamps; li++) {
        KLightVol v = lvol_fetch(kg, li);
        if (v.density <= 0.0f) continue;
        KLight l = light_fetch(kg, li);
        float2 iv = lvol_interval(l, v, o, d, fminf(tmax, 1e7f));
        if (!(iv.x < iv.y)) continue;
        float r = u32_to_unit(hash_u32(KUINT(li) * 2654435761u + 7u)); // a lamp's own rotation of the sequence
        float ue = ub.x + r, u0 = ul.x + r, u1 = ul.y + r;
        ue -= floorf(ue);
        u0 -= floorf(u0);
        u1 -= floorf(u1);
        float2 te = equiangular_sample(o, d, l.P, iv.x, iv.y, ue);
        vec3 p = v3_madd(o, d, te.x);
        float sigma = lvol_sigma(l, v, p, fg.time);
        if (sigma <= 0.0f || te.y <= 0.0f) continue;
        LightSample ls = light_sample(kg, l, p, make_float2(u0, u1));
        if (!ls.valid) continue;
        vec3 Le = v3_scale(ls.L, 1.0f / (ls.pdf > 0.0f ? ls.pdf : 1.0f));
        if (v3_is_zero(Le)) continue;
        float dist = fminf(ls.dist, 1e7f);
        if (v.shadows && (kfetch_int(kg, kd_int(kg, KD_LIGHT_OFFSET) + li * KL_SIZE + KL_FLAGS) & KLF_NO_SHADOW) == 0 &&
            scene_occluded(kg, p, ls.wi, dist * 0.9999f))
            continue;
        float T = LT_FOG ? expf(-fog_tau(fg, o, d, te.x) - fog_tau(fg, p, ls.wi, dist)) : 1.0f;
        L = v3_add(L, v3_scale(Le, sigma * phase_hg(v3_dot(d, ls.wi), v.g) * T / te.y));
    }
    return L;
}

// A ray segment's random stream for the fog's tracking
KFN kuint fog_stream(kuint seed, int sample_index, int dv, int k) {
    return hash_combine(hash_combine(seed, KUINT(sample_index)), KUINT(dv * 8 + k));
}

#include "kernel_renderx.h"

// Two forms of the path loop, the same steps, random numbers and sums (a change to one goes to the other). The GPU
// modules with nodes and volumes use the state machine below: the volume march evaluates the media at several points,
// and with the node interpreter inlined at each of them a pipeline took 8 minutes to compile (with it, 17 s for a
// Principled + Principled Volume scene). Everywhere else the straight loop: the driver keeps it in registers (the state
// machine made the heavy benchmark 1.9x slower on the GPU), and with the scene's node groups (KERNEL_NODE_GROUPS) a
// surface-only scene compiles as fast either way (13.5 s straight, 12.2 s state machine; 2026-10-24).
#if defined(KERNEL_GLSL) && KERNEL_FEATURE_SVM && KERNEL_FEATURE_VOLUME && !defined(KERNEL_STRAIGHT_LOOP)
// The path loop as a state machine with a single shading point. Each iteration of the outer loop runs the machine until
// it needs one material evaluated (the path's surface, a light triangle's emission, a transparent surface on a shadow
// ray, or one medium at a point of a volume march), then evaluates it at the one call of shade_point. On the GPU the
// driver inlines the whole node interpreter at every call site, and compiling a pipeline with 7 of them took 2 minutes;
// with one, the interpreter is compiled once whatever the scene uses. The steps, random numbers and sums are the ones of
// the straight loop this replaced, in the same order.
#define IP_VERTEX 0       // trace the path's ray
#define IP_LAMPS 1        // the lamps it passes (one per step)
#define IP_LAMP_VOL 2     // a lamp's light through the media (march)
#define IP_MEDIA 3        // the media before the surface
#define IP_MEDIA_DONE 4   // their march
#define IP_HIT 5          // the world, or the point to shade
#define IP_SURFACE 6      // the surface's closure (shaded)
#define IP_SHADED 7       // emission done: next event estimation, roulette, next direction
#define IP_EMIT 8         // the light triangle's emission (shaded)
#define IP_SHADOW 9       // the shadow ray starts
#define IP_SH_TRACE 10    // its next segment
#define IP_SH_VOL 11      // the segment's media (march)
#define IP_SH_AFTER 12    // the surface at its end
#define IP_SH_SURF 13     // that surface's transparency (shaded)
#define IP_NEE_ADD 14     // the light sample's contribution
#define IP_NEXT 15        // cache, roulette, the next ray
#define IP_DONE 16

KFN PathResult integrate_path(KG_ARG, Ray ray, kuint seed, int sample_index) {
    PathResult r;
    r.L = v3_zero();
    r.albedo = v3_zero();
    r.normal = v3_zero();
    // The volume AOV (S36, KD_AOV_VOLUME): what the media seen from the camera emit and scatter. 0: nothing but the
    // camera ray so far; 1: the path scattered in such a medium (all it gathers from there on is the media's);
    // 2: it bounced on a surface first (the media it meets later are that surface's light)
    vec3 vol_L = v3_zero(), vol_snap = v3_zero();
    int vol_state = 0;
    r.motion = make_float2(0.0f, 0.0f);
    r.alpha = 1.0f;
    vec3 o = ray.o, d = ray.d;
    if (ray.tmax < 0.0f) return r; // no camera ray (outside a fisheye's circle): black
    vec3 T = v3_one();
    float mis_pdf = 0.0f; // pdf of the BSDF / phase sample that made this ray (0: camera or singular)
    vec3 sel_P = v3_zero(), sel_N = v3_zero(); // where that sample was made: the light tree's pick pdf for MIS
    int bounce = 0, diffuse = 0, glossy = 0, transmission = 0, volume_b = 0, transparent = 0;
    int path_flag = PATH_CAMERA;
    float path_len = 0.0f;
    bool terminate = false, guides = false;
    int max_total = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TOTAL);
    int max_diffuse = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_DIFFUSE);
    int max_glossy = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_GLOSSY);
    int max_transmission = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TRANSMISSION);
    int max_volume = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_VOLUME);
    int max_transparent = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TRANSPARENT);
    int nlights = kd_int(kg, KD_NUM_LIGHTS), nlamps = kd_int(kg, KD_NUM_LAMPS);
    bool scene_volumes = KERNEL_FEATURE_VOLUME != 0 && (kd_int(kg, KD_FLAGS) & KD_FLAG_VOLUMES) != 0;
    bool transparent_shadows = (kd_int(kg, KD_FLAGS) & KD_FLAG_TRANSPARENT_SHADOWS) != 0;
    vec3 world = kd_vec3(kg, KD_WORLD);
    VolumeStack vs = volume_stack_empty();
    bool rx_cache = rx_cache_enabled(kg);
    bool rx = rx_engine(kg);
    float rx_cutoff = rx ? kd_float(kg, KD_X_DIRECT_CUTOFF) : 0.0f;
    // Lighting (as the straight loop): the light linking set of the surface the ray left, the light of the shadow ray
    int prev_set = 0, nee_li = -1;
    // A key plane's footage (KMAT_FLAG_EMIT_SHADOWED): its emission waits for the shadow ray of the light sample (se), or
    // is added whole when no light in front of the surface was picked
    bool emit_shadowed = (kd_int(kg, KD_FLAGS) & KD_FLAG_EMIT_SHADOWED) != 0;
    vec3 se = v3_zero();
    // Subsurface scattering (as the straight loop): the next vertex is the walk's exit; the picked lobe, kept for the walk
    bool sss_exit = false, walked = false;
    Lobe sss_lobe = lobe_new(LOBE_SUBSURFACE, v3_zero(), v3(0.0f, 0.0f, 1.0f));

    // The vertex being worked on
    int vertex = 0, dv = 0, lamp = 0;
    Hit h;
    h.hit = false;
    h.t = 0.0f;
    h.prim = 0;
    h.u = h.v = 0.0f;
    float tsurf = K_INF, u_jitter = 0.0f, g = 0.0f;
    bool in_volume = false, scattered = false, cached = false, kill = false;
    vec3 lamp_L = v3_zero(), cache_E = v3_zero();
    ShadingData sd;
    Closure c = closure_empty();
    float rr_q = 1.0f;
    BsdfSample bs;
    bs.label = LABEL_NONE;
    // Its light sample and shadow ray
    LightSample ls = light_sample_empty();
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 0.0f;
    float sel = 0.0f;
    vec3 Le = v3_zero(), nee_unocc = v3_zero(), vis = v3_zero(), sh_T = v3_one(), sh_o = o;
    float sh_dist = 0.0f;
    float sh_fog = 1.0f;
    int sh_i = 0;
    VolumeStack sh_vs = vs;
    Hit sh_h = h;
    ShadingData sh_sd;
    // The volume march in progress (vm_on), and the evaluation asked for
    VolMarch vm;
    bool vm_on = false;
    vm.done = true;
    SvmResult res;
    res.c = closure_empty_mode(false);
    res.v = volume_coeffs_empty();
    // Volumetric fog (kernel_fog.h): this vertex's collision with it, and whether the path scattered there
    KFog fg = fog_fetch(kg);
    float fog_t = K_INF;
    bool fog_scatter = false;
    int state = IP_VERTEX;

    for (int iter = 0; iter < 1 << 26; iter++) {
        bool want = false;
        int want_kind = SHADE_SURFACE;
        ShadingData want_sd;
        for (int adv = 0; adv < 1024; adv++) {
            if (want || state == IP_DONE) break;
            if (vm_on) {
                if (!vm.done && vm.k < vm.n) {
                    want = true;
                    want_kind = SHADE_VOLUME;
                    want_sd = vm_shading(kg, vm);
                    continue;
                }
                if (!vm.done) {
                    vm = vm_feed(kg, vm, volume_coeffs_empty()); // a point with no media
                    continue;
                }
                vm_on = false; // done: the state that started it reads it
            }
            if (state == IP_VERTEX) {
                if (vertex >= MAX_PATH_VERTICES) {
                    state = IP_DONE;
                    break;
                }
                dv = vertex;
                walked = KERNEL_FEATURE_SSS != 0 && sss_exit; // h is the walk's exit (no ray, no lamps, no media)
                sss_exit = false;
                if (!walked) h = scene_intersect(kg, o, d, vertex == 0 ? ray.tmax : K_INF); // the camera's far clip
                tsurf = h.hit ? h.t : K_INF;
                in_volume = !walked && scene_volumes && volume_present(kg, vs);
                u_jitter = path_rng_2d(seed, sample_index, path_dim(dv, RNG_VOL_LIGHT_PICK)).y;
                // light volumes along camera rays and mirror chains, then the fog's collision (as the straight loop)
                fog_t = K_INF;
                fog_scatter = false;
                if (LT_LVOL && (path_flag == PATH_CAMERA || (path_flag & PATH_SINGULAR) != 0)) {
                    vec3 Lv = lvol_segment(kg, fg, o, d, tsurf, seed, sample_index, dv);
                    if (!v3_is_zero(Lv)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, Lv), bounce - 1));
                }
                if (LT_FOG) {
                    if (terminate) T = v3_scale(T, fog_transmittance(fg, o, d, tsurf, fog_stream(seed, sample_index, dv, 0)));
                    else fog_t = fog_sample(fg, o, d, tsurf, path_rng_2d(seed, sample_index, RNG_FOG + 4 * dv).x, fog_stream(seed, sample_index, dv, 0));
                    if (v3_max_comp(T) <= 0.0f) {
                        state = IP_DONE;
                        continue;
                    }
                }
                lamp = 0;
                state = IP_LAMPS;
            } else if (state == IP_LAMPS) {
                // Lights the ray passes (they do not block it, as in Cycles), seen through the media. Camera rays
                // do not see lamps, as in Cycles.
                if (path_flag == PATH_CAMERA || lamp >= nlamps || walked) {
                    state = IP_MEDIA;
                    continue;
                }
                int li = lamp;
                lamp += 1;
                KLight ll = light_fetch(kg, li);
                if (LT_LINKING && !light_set_has(ll.link, prev_set)) continue; // light linking: it doesn't light that surface
                LightHit lh = light_intersect(kg, ll, o, d, tsurf);
                if (!lh.hit || lh.t > fog_t) continue;
                float w = mis_pdf > 0.0f ? power_heuristic(mis_pdf, lh.pdf * light_pick_pdf(kg, sel_P, sel_N, li)) : 1.0f;
                lamp_L = v3_scale(v3_mul(T, lh.L), w);
                if (in_volume) {
                    vm = vm_begin(kg, vs, o, d, lh.t, false, T, make_float2(0.0f, 0.0f), u_jitter);
                    vm_on = true;
                    state = IP_LAMP_VOL;
                    continue;
                }
                lamp_L = clamp_contribution(kg, lamp_L, bounce - 1);
                r.L = v3_add(r.L, lamp_L);
                if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, lamp - 1), lamp_L);
            } else if (state == IP_LAMP_VOL) {
                lamp_L = clamp_contribution(kg, v3_mul(lamp_L, vm_transmittance(vm)), bounce - 1);
                r.L = v3_add(r.L, lamp_L);
                if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, lamp - 1), lamp_L);
                state = IP_LAMPS;
            } else if (state == IP_MEDIA) {
                // Media before the surface: emission, then scatter inside or pass through.
                scattered = false;
                g = 0.0f;
                state = IP_HIT;
                if (in_volume) { // past the bounce limits the media only absorb (Cycles: no more scattering)
                    vm = vm_begin(kg, vs, o, d, fminf(tsurf, fog_t), !terminate, T, path_rng_2d(seed, sample_index, path_dim(dv, RNG_VOLUME)),
                                  u_jitter);
                    vm_on = true;
                    state = IP_MEDIA_DONE;
                }
            } else if (state == IP_MEDIA_DONE) {
                state = IP_HIT;
                if (!vm.integrate) {
                    T = v3_mul(T, vm_transmittance(vm));
                    if (v3_max_comp(T) <= 0.0f) state = IP_DONE;
                } else {
                    VolumeSegment seg = vm.seg;
                    if (!v3_is_zero(seg.L)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, seg.L), bounce - 1));
                    if (vol_state == 0 && !v3_is_zero(seg.L)) vol_L = v3_add(vol_L, clamp_contribution(kg, v3_mul(T, seg.L), bounce - 1));
                    T = v3_mul(T, seg.weight);
                    if (!v3_is_finite(T) || v3_max_comp(T) <= 0.0f) state = IP_DONE;
                    else if (seg.scattered) {
                        scattered = true;
                        if (vol_state == 0) { // the volume AOV: from here on the path is the media's
                            vol_state = 1;
                            vol_snap = r.L;
                        }
                        g = seg.g;
                        tsurf = seg.t;
                        if (!guides) {
                            guides = true;
                            r.albedo = v3_saturate(seg.albedo);
                        }
                    }
                }
            } else if (state == IP_HIT) {
                if (!scattered && fog_t < K_INF) { // the fog's collision: its emission, then a scatter of its albedo
                    if (!v3_is_zero(fg.emission)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, fg.emission), bounce - 1));
                    if (vol_state == 0 && !v3_is_zero(fg.emission)) vol_L = v3_add(vol_L, clamp_contribution(kg, v3_mul(T, fg.emission), bounce - 1));
                    scattered = true;
                    fog_scatter = true;
                    if (vol_state == 0) { // the volume AOV: from here on the path is the media's
                        vol_state = 1;
                        vol_snap = r.L;
                    }
                    g = fg.g;
                    tsurf = fog_t;
                    T = v3_mul(T, fg.albedo);
                    if (!guides) {
                        guides = true;
                        r.albedo = v3_saturate(fg.albedo);
                    }
                    if (v3_max_comp(T) <= 0.0f) {
                        state = IP_DONE;
                        continue;
                    }
                }
                if (!scattered && !h.hit) {
                    float film_a = film_transparent_alpha(kg, path_flag, T);
                    if (film_a >= 0.0f) { // Film > Transparent: no World behind the camera's straight path
                        r.alpha = film_a;
                        state = IP_DONE;
                        continue;
                    }
                    // the World, weighted against portal sampling when the ray leaves through a portal
                    float world_lpdf = 0.0f;
                    for (int li = 0; li < (LT_PORTALS && mis_pdf > 0.0f ? nlamps : 0); li++) {
                        float pp = portal_pdf(light_fetch(kg, li), o, d);
                        if (pp > 0.0f) world_lpdf += pp * light_pick_pdf(kg, sel_P, sel_N, li);
                    }
                    float ww = world_lpdf > 0.0f ? power_heuristic(mis_pdf, world_lpdf) : 1.0f;
                    vec3 Lw = clamp_contribution(kg, v3_scale(v3_mul(T, world), ww), bounce - 1);
                    r.L = v3_add(r.L, Lw);
                    if (LT_CHANNELS) kernel_lightgroup_add(kg, kd_int(kg, KD_LG_WORLD), Lw);
                    for (int li = 0; li < (KERNEL_FEATURE_LAMPS != 0 && path_flag != PATH_CAMERA ? nlamps : 0); li++) { // suns with an angle
                        KLight ls_ = light_fetch(kg, li);
                        if (LT_LINKING && !light_set_has(ls_.link, prev_set)) continue;
                        LightHit sh = sun_hit(kg, ls_, o, d);
                        if (!sh.hit) continue;
                        float w = mis_pdf > 0.0f ? power_heuristic(mis_pdf, sh.pdf * light_pick_pdf(kg, sel_P, sel_N, li)) : 1.0f;
                        vec3 Ls = clamp_contribution(kg, v3_scale(v3_mul(T, sh.L), w), bounce - 1);
                        r.L = v3_add(r.L, Ls);
                        if (LT_CHANNELS) kernel_lightgroup_add(kg, ls_.group, Ls);
                    }
                    if (!guides) r.albedo = v3_saturate(world);
                    state = IP_DONE;
                    continue;
                }
                if (vertex == 0 && !scattered && (kd_int(kg, KD_MB_FLAGS) & KD_MB_VECTOR) != 0) r.motion = mb_pixel_motion(kg, h, o, d);
                c = closure_empty();
                path_len += tsurf;
                state = IP_SHADED;
                if (scattered) {
                    sd.P = v3_add(o, v3_scale(d, tsurf));
                    sd.wo = v3_neg(d);
                    sd.Ng = sd.wo;
                    sd.N = sd.wo;
                } else {
                    sd = shading_setup(kg, h, o, d);
                    sd.footprint = fmaxf(kd_float(kg, KD_PIXEL_BASE) + kd_float(kg, KD_PIXEL_SPREAD) * path_len,
                                         1e-5f * fmaxf(1.0f, v3_max_comp(v3_abs(sd.P))));
                    sd.path_flag = path_flag | path_mono_flag(T);
                    sd.ray_depth = bounce;
                    sd.diffuse_depth = diffuse;
                    sd.glossy_depth = glossy;
                    sd.transmission_depth = transmission;
                    sd.transparent_depth = transparent;
                    if (walked) { // the walk's exit: a white diffuse lobe, no shading (no emission, guides already set)
                        c = closure_add_diffuse(kg, c, v3_one(), v3_one(), 0.0f, sd.N);
                    } else {
                        want = true;
                        want_kind = SHADE_SURFACE_LOBES;
                        want_sd = sd;
                        state = IP_SURFACE;
                    }
                }
            } else if (state == IP_SURFACE) {
                c = res.c;
                se = v3_zero();
                // Emission (an emissive triangle is a light: linked to some surfaces only, in its light channel)
                if (!v3_is_zero(c.emission) &&
                    !(LT_LINKING && sd.light >= 0 && path_flag != PATH_CAMERA && !light_set_has(light_link_mask(kg, sd.light), prev_set))) {
                    float w = 1.0f;
                    if (sd.light >= 0 && mis_pdf > 0.0f) {
                        float lpdf = light_pick_pdf(kg, sel_P, sel_N, sd.light) *
                                     triangle_light_pdf(light_area(kg, sd.light), h.t, fabsf(v3_dot(sd.Ng, d)));
                        w = power_heuristic(mis_pdf, lpdf);
                    }
                    vec3 Le_ = clamp_contribution(kg, v3_scale(v3_mul(T, c.emission), w), bounce - 1);
                    if (emit_shadowed && nlights > 0 && !terminate && (material_flags(kg, sd.mat) & KMAT_FLAG_EMIT_SHADOWED) != 0)
                        se = Le_; // added with the light sample's visibility (IP_NEE_ADD)
                    else r.L = v3_add(r.L, Le_);
                    if (LT_CHANNELS && sd.light >= 0) kernel_lightgroup_add(kg, light_channel(kg, sd.light), Le_);
                }
                if (!guides) {
                    guides = true;
                    r.albedo = v3_saturate(v3_add(c.albedo, c.transparent));
                    r.normal = sd.N;
                    KERNEL_GUIDES_ADD(kg, c, sd.P, sd.N, d);
                }
                state = IP_SHADED;
            } else if (state == IP_SHADED) {
                // A terminated path still passes transparent surfaces (Cycles' PATH_RAY_TERMINATE_AFTER_TRANSPARENT): the
                // boundary of a volume after its last scatter, a cutout, reach the world or the emission behind them
                if (terminate && (scattered || c.n > 0 || v3_is_zero(c.transparent))) {
                    state = IP_DONE;
                    continue;
                }
                // Render X: from the second diffuse bounce on, the irradiance cache answers for the indirect light. NEE
                // then takes the full weight, since no BSDF ray will go looking for the lights.
                cached = false;
                cache_E = v3_zero();
                if (rx_cache && !scattered && diffuse > 0 && rx_diffuse_dominant(c)) {
                    RxCacheValue cv = rx_cache_lookup(kg, sd.P, sd.Ng, h.t, path_rng_2d(seed, sample_index, path_dim(dv, RNG_RX_CACHE)));
                    cached = cv.valid;
                    cache_E = cv.E;
                }
                // Next event estimation: one light, phase function or BSDF (shadow ray below).
                bool nee = false;
                if (nlights > 0 && (scattered || closure_has_nonsingular(c) || !v3_is_zero(se))) {
                    float2 up = path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT_PICK));
                    LightPick lpk = light_pick(kg, sd.P, scattered || !closure_reflect_only(c) ? v3_zero() : sd.N, up.x);
                    int li = lpk.li >= 0 ? lpk.li : 0;
                    sel = lpk.li >= 0 ? lpk.pdf : 0.0f;
                    KLight lt = light_fetch(kg, li);
                    ls = light_sample(kg, lt, sd.P, path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT)));
                    if (LT_LINKING && !light_set_has(lt.link, scattered ? 0 : object_light_set(kg, sd.object))) ls.valid = false;
                    nee_li = li;
                    if (ls.valid && sel > 0.0f) {
                        if (scattered) {
                            float ph = phase_hg(v3_dot(d, ls.wi), g);
                            e.f = v3_splat(ph);
                            e.pdf = ph;
                        } else {
                            e = closure_eval(kg, c, sd, ls.wi);
                        }
                        nee = !v3_is_zero(e.f);
                        // the footage's shadow: only a light in front of the surface (one behind it lights nothing there)
                        if (!v3_is_zero(se)) {
                            if (v3_dot(ls.wi, sd.Ng) * v3_dot(sd.wo, sd.Ng) > 0.0f) {
                                nee = true;
                            } else {
                                r.L = v3_add(r.L, se);
                                se = v3_zero();
                            }
                        }
                    }
                }
                if (!nee && !v3_is_zero(se)) { // no light sample for it: unshadowed
                    r.L = v3_add(r.L, se);
                    se = v3_zero();
                }
                // Russian roulette (Cycles: survival probability sqrt of the throughput) and the next direction, while
                // the closure is at hand: the light's emission and the shadow ray shade other points.
                kill = false;
                if (!cached) {
                    float2 ul = path_rng_2d(seed, sample_index, path_dim(dv, RNG_LOBE));
                    if (bounce > 0) {
                        rr_q = fminf(sqrtf(fmaxf(v3_max_comp(T), 0.0f)), 1.0f);
                        kill = ul.y >= rr_q;
                    }
                    if (!kill && !scattered) {
                        float2 ub = path_rng_2d(seed, sample_index, path_dim(dv, RNG_BSDF));
                        bs = closure_sample(kg, c, sd, ul.x, ub, path_rng_2d(seed, sample_index, path_dim(dv, RNG_PHASE)).x);
                        if (KERNEL_FEATURE_SSS != 0 && (bs.label & LABEL_SUBSURFACE) != 0) sss_lobe = CLOSURE_LOBE(c, bs.lobe);
                    }
                }
                state = IP_NEXT;
                if (nee) {
                    state = IP_SHADOW;
                    Le = ls.L;
                    if (ls.prim >= 0) { // an emissive triangle: its emission at the sampled point
                        Hit lh;
                        lh.hit = true;
                        lh.t = ls.dist;
                        lh.prim = ls.prim;
                        lh.u = ls.u;
                        lh.v = ls.v;
                        want_sd = shading_setup(kg, lh, sd.P, ls.wi);
                        want_sd.path_flag = PATH_SHADOW;
                        want = true;
                        want_kind = SHADE_SURFACE;
                        state = IP_EMIT;
                    }
                }
            } else if (state == IP_EMIT) {
                Le = res.c.emission;
                state = IP_SHADOW;
            } else if (state == IP_SHADOW) {
                state = IP_NEXT;
                if (v3_is_zero(Le)) {
                    r.L = v3_add(r.L, se); // the footage, unshadowed
                    se = v3_zero();
                    continue;
                }
                if (fog_scatter) Le = v3_scale(Le, lamp_fog_scatter(kg, nee_li)); // what the lamp sends into the fog
                sh_vs = scattered ? vs : volume_stack_for_dir(kg, vs, sd, ls.wi);
                sh_o = scattered ? sd.P : offset_ray(sd.P, sd.Ng, ls.wi);
                if (!scattered && kd_smooth(kg)) sh_o = shadow_ray_origin(kg, sd, ls.wi);
                sh_dist = ls.dist * 0.9999f;
                sh_fog = LT_FOG ? fog_transmittance(fg, sh_o, ls.wi, ls.dist, fog_stream(seed, sample_index, dv, 1)) : 1.0f;
                if (rx) {
                    // Render X: MIS off at a cached point; the direct lighting cut-off as roulette.
                    float w = ls.pdf > 0.0f && !cached ? power_heuristic(ls.pdf * sel, e.pdf) : 1.0f;
                    float inv = 1.0f / (sel * (ls.pdf > 0.0f ? ls.pdf : 1.0f));
                    nee_unocc = v3_scale(v3_mul(v3_mul(T, e.f), Le), w * inv);
                    float strength = v3_max_comp(nee_unocc);
                    if (strength < rx_cutoff && v3_is_zero(se)) {
                        float p = strength / rx_cutoff;
                        if (!(path_rng_2d(seed, sample_index, path_dim(dv, RNG_RX_SHADOW)).x < p)) continue; // not traced
                        nee_unocc = v3_scale(nee_unocc, 1.0f / fmaxf(p, 1e-8f));
                    }
                }
                // Visibility through transparent surfaces and media (shadow_transmittance)
                state = IP_NEE_ADD;
                int nee_shadow = KERNEL_FEATURE_LIGHT_EXTRA != 0 ? light_shadow_mask(kg, nee_li) : -1;
                if (nee_shadow == -2) { // the light casts no shadows
                    vis = v3_one();
                    continue;
                }
                bool linked = KERNEL_FEATURE_LIGHT_EXTRA != 0 && nee_shadow != -1;
                if (!transparent_shadows && !linked && !(scene_volumes && volume_present(kg, sh_vs))) {
                    vis = scene_occluded(kg, sh_o, ls.wi, sh_dist) ? v3_zero() : v3_one();
                    continue;
                }
                sh_T = v3_one();
                sh_i = 0;
                state = IP_SH_TRACE;
            } else if (state == IP_SH_TRACE) {
                sh_h = scene_intersect(kg, sh_o, ls.wi, sh_dist);
                float seg = sh_h.hit ? sh_h.t : sh_dist;
                state = IP_SH_AFTER;
                if (scene_volumes && volume_present(kg, sh_vs)) {
                    vm = vm_begin(kg, sh_vs, sh_o, ls.wi, seg, false, T, make_float2(0.0f, 0.0f), u_jitter);
                    vm_on = true;
                    state = IP_SH_VOL;
                }
            } else if (state == IP_SH_VOL) {
                sh_T = v3_mul(sh_T, vm_transmittance(vm));
                state = IP_SH_AFTER;
            } else if (state == IP_SH_AFTER) {
                state = IP_NEE_ADD;
                vis = v3_zero();
                if (!sh_h.hit) {
                    vis = sh_T;
                    continue;
                }
                if (sh_i >= max_transparent || sh_i == MAX_SHADOW_SURFACES || v3_max_comp(sh_T) <= 0.0f) continue;
                sh_sd = shading_setup(kg, sh_h, sh_o, ls.wi);
                int nee_shadow = KERNEL_FEATURE_LIGHT_EXTRA != 0 ? light_shadow_mask(kg, nee_li) : -1;
                if (nee_shadow >= 0 && !light_set_has(nee_shadow, object_shadow_set(kg, sh_sd.object))) {
                    sh_o = offset_ray(sh_sd.P, sh_sd.Ng, ls.wi); // casts no shadow of this light: passed (not counted)
                    sh_dist -= sh_h.t;
                    state = IP_SH_TRACE;
                    continue;
                }
                if ((material_flags(kg, sh_sd.mat) & KMAT_FLAG_SHADOW_PASS) == 0) continue;
                sh_sd.path_flag = PATH_SHADOW;
                want = true;
                want_kind = SHADE_SURFACE;
                want_sd = sh_sd;
                state = IP_SH_SURF;
            } else if (state == IP_SH_SURF) {
                sh_T = v3_mul(sh_T, res.c.transparent);
                if (v3_max_comp(sh_T) <= 0.0f) {
                    vis = sh_T;
                    state = IP_NEE_ADD;
                    continue;
                }
                sh_vs = volume_stack_cross(kg, sh_vs, sh_sd);
                sh_o = offset_ray(sh_sd.P, sh_sd.Ng, ls.wi);
                sh_dist -= sh_h.t;
                sh_i += 1;
                state = IP_SH_TRACE;
            } else if (state == IP_NEE_ADD) {
                if (LT_FOG) vis = v3_scale(vis, sh_fog);
                if (!v3_is_zero(se)) { // the footage, darkened by the light's shadow
                    r.L = v3_add(r.L, v3_mul(se, vis));
                    se = v3_zero();
                }
                if (rx) {
                    if (!v3_is_zero(vis)) {
                        vec3 contrib = clamp_contribution(kg, v3_mul(nee_unocc, vis), bounce);
                        r.L = v3_add(r.L, contrib);
                        if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, nee_li), contrib);
                    }
                } else if (!v3_is_zero(vis)) {
                    float w = ls.pdf > 0.0f ? power_heuristic(ls.pdf * sel, e.pdf) : 1.0f;
                    float inv = 1.0f / (sel * (ls.pdf > 0.0f ? ls.pdf : 1.0f));
                    vec3 contrib = clamp_contribution(kg, v3_scale(v3_mul(v3_mul(T, e.f), v3_mul(Le, vis)), w * inv), bounce);
                    r.L = v3_add(r.L, contrib);
                    if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, nee_li), contrib);
                }
                state = IP_NEXT;
            } else if (state == IP_NEXT) {
                state = IP_DONE;
                if (cached) { // an average over many paths: no sample clamp
                    r.L = v3_add(r.L, v3_scale(v3_mul(T, v3_mul(c.albedo, cache_E)), K_1_PI));
                    continue;
                }
                if (bounce > 0) {
                    if (kill) continue;
                    T = v3_scale(T, 1.0f / rr_q);
                }
                vertex += 1;
                if (scattered) {
                    vec3 nd = phase_hg_sample(d, g, path_rng_2d(seed, sample_index, path_dim(dv, RNG_PHASE)));
                    mis_pdf = phase_hg(v3_dot(d, nd), g);
                    sel_P = sd.P;
                    sel_N = v3_zero();
                    prev_set = 0;
                    o = sd.P;
                    d = nd;
                    bounce++;
                    volume_b++;
                    path_flag = PATH_VOLUME;
                    if (bounce > max_total || volume_b > max_volume) terminate = true; // only emission at the next hit
                    state = IP_VERTEX;
                    continue;
                }
                if (bs.label == LABEL_NONE) continue;
                T = v3_mul(T, bs.weight);
                if (!v3_is_finite(T) || v3_max_comp(T) <= 0.0f) continue;
                if (KERNEL_FEATURE_SSS != 0 && (bs.label & LABEL_SUBSURFACE) != 0) { // the random walk (no bounce counted)
                    SssWalk sw = subsurface_walk(kg, sss_lobe, sd, T, seed, sample_index, dv);
                    if (!sw.ok) continue;
                    T = sw.T;
                    sss_exit = true;
                    h = sw.h;
                    d = v3_neg(sw.D);
                    o = sd.P;
                    mis_pdf = 0.0f;
                    state = IP_VERTEX;
                    continue;
                }
                state = IP_VERTEX;
                if ((bs.label & LABEL_TRANSPARENT) != 0) {
                    transparent++;
                    if (transparent > max_transparent) terminate = true;
                    vs = volume_stack_cross(kg, vs, sd);
                    o = offset_ray(sd.P, sd.Ng, d); // mis_pdf and the path flags are kept: the ray continues straight
                    continue;
                }
                bounce++;
                if ((bs.label & LABEL_DIFFUSE) != 0) diffuse++;
                else if ((bs.label & LABEL_TRANSMIT) != 0) transmission++;
                else glossy++;
                if (bounce > max_total || diffuse > max_diffuse || glossy > max_glossy || transmission > max_transmission)
                    terminate = true; // only emission at the next hit
                path_flag = ((bs.label & LABEL_DIFFUSE) != 0 ? PATH_DIFFUSE : 0) | ((bs.label & LABEL_GLOSSY) != 0 ? PATH_GLOSSY : 0) |
                            ((bs.label & LABEL_SINGULAR) != 0 ? PATH_SINGULAR : 0) |
                            ((bs.label & LABEL_REFLECT) != 0 ? PATH_REFLECT : 0) | ((bs.label & LABEL_TRANSMIT) != 0 ? PATH_TRANSMIT : 0);
                mis_pdf = bs.pdf;
                sel_P = sd.P;
                sel_N = closure_reflect_only(c) ? sd.N : v3_zero();
                if (vol_state == 0) vol_state = 2; // the volume AOV: a surface came first
                prev_set = LT_LINKING ? object_light_set(kg, sd.object) : 0;
                vs = volume_stack_for_dir(kg, vs, sd, bs.wi);
                o = offset_ray(sd.P, sd.Ng, bs.wi);
                d = bs.wi;
            }
        }
        if (state == IP_DONE && !want) break;
        if (want) {
            res = shade_point(kg, want_sd, want_kind); // the one shading point
            if (want_kind == SHADE_VOLUME) vm = vm_feed(kg, vm, res.v);
        }
    }
    if (LT_CHANNELS) { // the volume AOV: the media's emission on the camera ray and what the path gathered after scattering there
        int vol_ch = kd_int(kg, KD_AOV_VOLUME);
        if (vol_ch >= 0) {
            if (vol_state == 1) vol_L = v3_add(vol_L, v3_sub(r.L, vol_snap));
            if (v3_is_finite(vol_L)) kernel_lightgroup_add(kg, vol_ch, vol_L);
        }
    }
    if (!v3_is_finite(r.L)) r.L = v3_zero();
    return r;
}

#else
// The straight loop.
// The end of a path that leaves the scene (both World forms of the straight loop): the World seen in direction d (MIS
// against the background light and the portals), the suns with an angle, and the albedo guide.
#define PATH_ESCAPE(world_seen) \
    { \
    float world_lpdf = 0.0f; \
    if (mis_pdf > 0.0f) { \
        if (world_light >= 0) world_lpdf = world_light_pdf(kg, d) * light_pick_pdf(kg, sel_P, sel_N, world_light); \
        for (int li = 0; li < (LT_PORTALS ? nlamps : 0); li++) { \
            float pp = portal_pdf(light_fetch(kg, li), o, d); \
            if (pp > 0.0f) world_lpdf += pp * light_pick_pdf(kg, sel_P, sel_N, li); \
        } \
    } \
    float ww = world_lpdf > 0.0f ? power_heuristic(mis_pdf, world_lpdf) : 1.0f; \
    vec3 Lw = clamp_contribution(kg, v3_scale(v3_mul(T, world_seen), ww), bounce - 1); \
    r.L = v3_add(r.L, Lw); \
    if (LT_CHANNELS) kernel_lightgroup_add(kg, kd_int(kg, KD_LG_WORLD), Lw); \
    for (int li = 0; li < (KERNEL_FEATURE_LAMPS != 0 && path_flag != PATH_CAMERA ? nlamps : 0); li++) { /* suns, an angle */ \
        KLight ls_ = light_fetch(kg, li); \
        if (LT_LINKING && !light_set_has(ls_.link, prev_set)) continue; \
        LightHit sh = sun_hit(kg, ls_, o, d); \
        if (!sh.hit) continue; \
        float w = mis_pdf > 0.0f ? power_heuristic(mis_pdf, sh.pdf * light_pick_pdf(kg, sel_P, sel_N, li)) : 1.0f; \
        vec3 Ls = clamp_contribution(kg, v3_scale(v3_mul(T, sh.L), w), bounce - 1); \
        r.L = v3_add(r.L, Ls); \
        if (LT_CHANNELS) kernel_lightgroup_add(kg, ls_.group, Ls); \
    } \
    if (!guides) r.albedo = v3_saturate(world_seen); \
    break; \
    }

KFN PathResult integrate_path(KG_ARG, Ray ray, kuint seed, int sample_index) {
    PathResult r;
    r.L = v3_zero();
    r.albedo = v3_zero();
    r.normal = v3_zero();
    // The volume AOV (S36, KD_AOV_VOLUME): what the media seen from the camera emit and scatter. 0: nothing but the
    // camera ray so far; 1: the path scattered in such a medium (all it gathers from there on is the media's);
    // 2: it bounced on a surface first (the media it meets later are that surface's light)
    vec3 vol_L = v3_zero(), vol_snap = v3_zero();
    int vol_state = 0;
    r.motion = make_float2(0.0f, 0.0f);
    r.alpha = 1.0f;
    vec3 o = ray.o, d = ray.d;
    if (ray.tmax < 0.0f) return r; // no camera ray (outside a fisheye's circle): black
    vec3 T = v3_one();
    float mis_pdf = 0.0f; // pdf of the BSDF / phase sample that made this ray (0: camera or singular)
    vec3 sel_P = v3_zero(), sel_N = v3_zero(); // where that sample was made: the light tree's pick pdf for MIS
    int bounce = 0, diffuse = 0, glossy = 0, transmission = 0, volume_b = 0, transparent = 0;
    int path_flag = PATH_CAMERA;
    float path_len = 0.0f;
    bool terminate = false, guides = false;
    int max_total = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TOTAL);
    int max_diffuse = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_DIFFUSE);
    int max_glossy = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_GLOSSY);
    int max_transmission = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TRANSMISSION);
    int max_volume = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_VOLUME);
    int max_transparent = kd_int(kg, KD_MAX_BOUNCE + BOUNCE_TRANSPARENT);
    int nlights = kd_int(kg, KD_NUM_LIGHTS), nlamps = kd_int(kg, KD_NUM_LAMPS);
    bool scene_volumes = KERNEL_FEATURE_VOLUME != 0 && (kd_int(kg, KD_FLAGS) & KD_FLAG_VOLUMES) != 0;
    vec3 world = kd_vec3(kg, KD_WORLD);
    bool world_svm = world_has_program(kg);
    int world_light = kd_int(kg, KD_WORLD_LIGHT);
    VolumeStack vs = volume_stack_empty();
    bool rx_cache = rx_cache_enabled(kg);
    float rx_cutoff = rx_engine(kg) ? kd_float(kg, KD_X_DIRECT_CUTOFF) : 0.0f;
    // Light linking: the receiver set of the surface the ray left (camera rays see every emitter)
    int prev_set = 0;
    // A key plane's footage (KMAT_FLAG_EMIT_SHADOWED): its emission waits for the light sample's shadow ray
    bool emit_shadowed = (kd_int(kg, KD_FLAGS) & KD_FLAG_EMIT_SHADOWED) != 0;
    // Subsurface scattering: the next vertex is the random walk's exit (kernel_subsurface.h), shaded as a white diffuse
    bool sss_exit = false;
    Hit sss_hit;
    sss_hit.hit = false;
    sss_hit.t = 0.0f;
    sss_hit.prim = 0;
    sss_hit.u = sss_hit.v = 0.0f;

    for (int vertex = 0; vertex < MAX_PATH_VERTICES; vertex++) {
        int dv = vertex;
        bool walked = KERNEL_FEATURE_SSS != 0 && sss_exit; // the walk found this hit (no ray: lamps and media skipped)
        sss_exit = false;
        Hit h = sss_hit;
        if (!walked) h = scene_intersect(kg, o, d, vertex == 0 ? ray.tmax : K_INF); // the camera's far clip
        float tsurf = h.hit ? h.t : K_INF;
        bool in_volume = !walked && scene_volumes && volume_present(kg, vs);
        float u_jitter = path_rng_2d(seed, sample_index, path_dim(dv, RNG_VOL_LIGHT_PICK)).y;
        vec3 se = v3_zero(); // this vertex's footage emission waiting for the shadow ray (emit_shadowed)

        // Light volumes (kernel_fog.h) along camera rays and mirror chains, then the fog: a real collision before the
        // surface (fog_t), or past the bounce limits only its transmittance
        KFog fg = fog_fetch(kg);
        float fog_t = K_INF;
        if (LT_LVOL && (path_flag == PATH_CAMERA || (path_flag & PATH_SINGULAR) != 0)) {
            vec3 Lv = lvol_segment(kg, fg, o, d, tsurf, seed, sample_index, dv);
            if (!v3_is_zero(Lv)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, Lv), bounce - 1));
        }
        if (LT_FOG) {
            if (terminate) T = v3_scale(T, fog_transmittance(fg, o, d, tsurf, fog_stream(seed, sample_index, dv, 0)));
            else fog_t = fog_sample(fg, o, d, tsurf, path_rng_2d(seed, sample_index, RNG_FOG + 4 * dv).x, fog_stream(seed, sample_index, dv, 0));
            if (v3_max_comp(T) <= 0.0f) break;
        }

        // Lights the ray passes (they do not block it, as in Cycles), seen through the media. Camera rays
        // do not see lamps, as in Cycles.
        for (int li = 0; li < (path_flag != PATH_CAMERA && !walked ? nlamps : 0); li++) {
            KLight ll = light_fetch(kg, li);
            if (LT_LINKING && !light_set_has(ll.link, prev_set)) continue; // light linking: it doesn't light that surface
            LightHit lh = light_intersect(kg, ll, o, d, tsurf);
            if (!lh.hit || lh.t > fog_t) continue; // a fog collision before it: the ray doesn't reach it
            float w = mis_pdf > 0.0f ? power_heuristic(mis_pdf, lh.pdf * light_pick_pdf(kg, sel_P, sel_N, li)) : 1.0f;
            vec3 Lh = v3_scale(v3_mul(T, lh.L), w);
            if (in_volume) Lh = v3_mul(Lh, volume_transmittance(kg, vs, o, d, lh.t, u_jitter));
            Lh = clamp_contribution(kg, Lh, bounce - 1);
            r.L = v3_add(r.L, Lh);
            if (LT_CHANNELS) kernel_lightgroup_add(kg, ll.group, Lh);
        }

        // Media before the surface: emission, then scatter inside or pass through.
        bool scattered = false;
        float g = 0.0f;
        if (in_volume && terminate) { // past the bounce limits the media only absorb (Cycles: no more scattering)
            T = v3_mul(T, volume_transmittance(kg, vs, o, d, tsurf, u_jitter));
            if (v3_max_comp(T) <= 0.0f) break;
        } else if (in_volume) {
            VolumeSegment seg = volume_integrate(kg, vs, o, d, fminf(tsurf, fog_t), T,
                                                 path_rng_2d(seed, sample_index, path_dim(dv, RNG_VOLUME)), u_jitter);
            if (!v3_is_zero(seg.L)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, seg.L), bounce - 1));
            if (vol_state == 0 && !v3_is_zero(seg.L)) vol_L = v3_add(vol_L, clamp_contribution(kg, v3_mul(T, seg.L), bounce - 1));
            T = v3_mul(T, seg.weight);
            if (!v3_is_finite(T) || v3_max_comp(T) <= 0.0f) break;
            if (seg.scattered) {
                scattered = true;
                if (vol_state == 0) { // the volume AOV: from here on the path is the media's
                    vol_state = 1;
                    vol_snap = r.L;
                }
                g = seg.g;
                tsurf = seg.t;
                if (!guides) {
                    guides = true;
                    r.albedo = v3_saturate(seg.albedo);
                }
            }
        }
        // the fog's collision (the media before it didn't scatter): its emission, then a scatter of its albedo
        bool fog_scatter = false;
        if (!scattered && fog_t < K_INF) {
            if (!v3_is_zero(fg.emission)) r.L = v3_add(r.L, clamp_contribution(kg, v3_mul(T, fg.emission), bounce - 1));
            if (vol_state == 0 && !v3_is_zero(fg.emission)) vol_L = v3_add(vol_L, clamp_contribution(kg, v3_mul(T, fg.emission), bounce - 1));
            scattered = true;
            fog_scatter = true;
            if (vol_state == 0) { // the volume AOV: from here on the path is the media's
                vol_state = 1;
                vol_snap = r.L;
            }
            g = fg.g;
            tsurf = fog_t;
            T = v3_mul(T, fg.albedo);
            if (!guides) {
                guides = true;
                r.albedo = v3_saturate(fg.albedo);
            }
            if (v3_max_comp(T) <= 0.0f) break;
        }

        // A World made of nodes is shaded like a surface below (one shader call site: the interpreter is inlined)
        bool background = !scattered && !h.hit;
        if (background) { // Film > Transparent: no World behind the camera's straight path
            float film_a = film_transparent_alpha(kg, path_flag, T);
            if (film_a >= 0.0f) {
                r.alpha = film_a;
                break;
            }
        }
        if (background && !world_svm) PATH_ESCAPE(world) // a World of one color: no shading
        if (vertex == 0 && !scattered && (!background || world_svm) && (kd_int(kg, KD_MB_FLAGS) & KD_MB_VECTOR) != 0)
            r.motion = mb_pixel_motion(kg, h, o, d);

        ShadingData sd;
        Closure c = closure_empty();
        if (!background) path_len += tsurf;
        if (scattered) {
            sd.P = v3_add(o, v3_scale(d, tsurf));
            sd.wo = v3_neg(d);
            sd.Ng = sd.wo;
            sd.N = sd.wo;
        } else if (!background || world_svm) {
            if (background) {
                sd = shading_setup_background(kg, d);
            } else {
                sd = shading_setup(kg, h, o, d);
                sd.footprint = fmaxf(kd_float(kg, KD_PIXEL_BASE) + kd_float(kg, KD_PIXEL_SPREAD) * path_len,
                                     1e-5f * fmaxf(1.0f, v3_max_comp(v3_abs(sd.P))));
            }
            sd.path_flag = path_flag | path_mono_flag(T);
            sd.ray_depth = bounce;
            sd.diffuse_depth = diffuse;
            sd.glossy_depth = glossy;
            sd.transmission_depth = transmission;
            sd.transparent_depth = transparent;
            // the walk's exit: a white diffuse lobe instead of the material (Cycles' subsurface_shader_data_setup)
            if (walked) c = closure_add_diffuse(kg, c, v3_one(), v3_one(), 0.0f, sd.N);
            else c = shader_eval_surface(kg, sd, !background);
            if (!background && !walked) {
                // Emission (an emissive triangle is a light: linked to some surfaces only, in its light channel)
                if (!v3_is_zero(c.emission) &&
                    !(LT_LINKING && sd.light >= 0 && path_flag != PATH_CAMERA && !light_set_has(light_link_mask(kg, sd.light), prev_set))) {
                    float w = 1.0f;
                    if (sd.light >= 0 && mis_pdf > 0.0f) {
                        float lpdf = light_pick_pdf(kg, sel_P, sel_N, sd.light) *
                                     triangle_light_pdf(light_area(kg, sd.light), h.t, fabsf(v3_dot(sd.Ng, d)));
                        w = power_heuristic(mis_pdf, lpdf);
                    }
                    vec3 Le = clamp_contribution(kg, v3_scale(v3_mul(T, c.emission), w), bounce - 1);
                    if (emit_shadowed && nlights > 0 && !terminate && (material_flags(kg, sd.mat) & KMAT_FLAG_EMIT_SHADOWED) != 0)
                        se = Le; // added with the light sample's visibility (below)
                    else r.L = v3_add(r.L, Le);
                    if (LT_CHANNELS && sd.light >= 0) kernel_lightgroup_add(kg, light_channel(kg, sd.light), Le);
                }
                if (!guides) {
                    guides = true;
                    r.albedo = v3_saturate(v3_add(c.albedo, c.transparent));
                    r.normal = sd.N;
                    KERNEL_GUIDES_ADD(kg, c, sd.P, sd.N, d);
                }
            }
        }
        if (background) { // the World of nodes (shaded above), then the suns, and the path ends
            PATH_ESCAPE(c.emission)
        }
        // A terminated path still passes transparent surfaces (Cycles' PATH_RAY_TERMINATE_AFTER_TRANSPARENT): the
        // boundary of a volume after its last scatter, a cutout, reach the world or the emission behind them
        if (terminate && (scattered || c.n > 0 || v3_is_zero(c.transparent))) break;

        // Render X: from the second diffuse bounce on, the irradiance cache answers for the indirect light. NEE then
        // takes the full weight, since no BSDF ray will go looking for the lights.
        bool cached = false;
        vec3 cache_E = v3_zero();
        if (rx_cache && !scattered && diffuse > 0 && rx_diffuse_dominant(c)) {
            RxCacheValue cv = rx_cache_lookup(kg, sd.P, sd.Ng, h.t, path_rng_2d(seed, sample_index, path_dim(dv, RNG_RX_CACHE)));
            cached = cv.valid;
            cache_E = cv.E;
        }

        // Next event estimation: one light, phase function or BSDF, shadow ray through media.
        bool se_on = !v3_is_zero(se);
        if (nlights > 0 && (scattered || closure_has_nonsingular(c) || se_on)) {
            float2 up = path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT_PICK));
            LightPick lpk = light_pick(kg, sd.P, scattered || !closure_reflect_only(c) ? v3_zero() : sd.N, up.x);
            int li = lpk.li >= 0 ? lpk.li : 0;
            float sel = lpk.li >= 0 ? lpk.pdf : 0.0f;
            LightSample ls = light_sample(kg, light_fetch(kg, li), sd.P, path_rng_2d(seed, sample_index, path_dim(dv, RNG_LIGHT)));
            if (LT_LINKING && !light_set_has(light_link_mask(kg, li), scattered ? 0 : object_light_set(kg, sd.object)))
                ls.valid = false; // light linking
            if (ls.valid && sel > 0.0f) {
                BsdfEval e;
                if (scattered) {
                    float ph = phase_hg(v3_dot(d, ls.wi), g);
                    e.f = v3_splat(ph);
                    e.pdf = ph;
                } else {
                    e = closure_eval(kg, c, sd, ls.wi);
                }
                // the footage's shadow: only a light in front of the surface (one behind it lights nothing there)
                if (se_on && !(v3_dot(ls.wi, sd.Ng) * v3_dot(sd.wo, sd.Ng) > 0.0f)) {
                    r.L = v3_add(r.L, se);
                    se_on = false;
                }
                if (!v3_is_zero(e.f) || se_on) {
                    vec3 Le = ls.prim >= 0 ? light_triangle_emission(kg, ls, sd.P) : ls.L;
                    if (fog_scatter) Le = v3_scale(Le, lamp_fog_scatter(kg, li)); // what the lamp sends into the fog
                    if (v3_is_zero(Le) && se_on) {
                        r.L = v3_add(r.L, se);
                        se_on = false;
                    }
                    if (!v3_is_zero(Le)) {
                        VolumeStack svs = scattered ? vs : volume_stack_for_dir(kg, vs, sd, ls.wi);
                        vec3 so = scattered ? sd.P : offset_ray(sd.P, sd.Ng, ls.wi);
                        if (!scattered && kd_smooth(kg)) so = shadow_ray_origin(kg, sd, ls.wi);
                        // shadow linking (-1: every object shadows the light, -2: it casts no shadows)
                        int smask = KERNEL_FEATURE_LIGHT_EXTRA != 0 ? light_shadow_mask(kg, li) : -1;
                        bool no_shadow = smask == -2;
                        if (rx_engine(kg)) {
                            // Render X: MIS off at a cached point; the direct lighting cut-off as roulette.
                            float w = ls.pdf > 0.0f && !cached ? power_heuristic(ls.pdf * sel, e.pdf) : 1.0f;
                            float inv = 1.0f / (sel * (ls.pdf > 0.0f ? ls.pdf : 1.0f));
                            vec3 unoccluded = v3_scale(v3_mul(v3_mul(T, e.f), Le), w * inv);
                            float strength = v3_max_comp(unoccluded);
                            bool trace = true;
                            if (strength < rx_cutoff && !se_on) {
                                float p = strength / rx_cutoff;
                                trace = path_rng_2d(seed, sample_index, path_dim(dv, RNG_RX_SHADOW)).x < p;
                                unoccluded = v3_scale(unoccluded, 1.0f / fmaxf(p, 1e-8f));
                            }
                            vec3 vis = !trace ? v3_zero() : no_shadow ? v3_one()
                                                                      : shadow_transmittance(kg, svs, so, ls.wi, ls.dist * 0.9999f, u_jitter, smask);
                            if (LT_FOG && !v3_is_zero(vis)) vis = v3_scale(vis, fog_transmittance(fg, so, ls.wi, ls.dist, fog_stream(seed, sample_index, dv, 1)));
                            if (se_on) { // the footage, shadowed
                                r.L = v3_add(r.L, v3_mul(se, vis));
                                se_on = false;
                            }
                            if (!v3_is_zero(vis)) {
                                vec3 contrib = clamp_contribution(kg, v3_mul(unoccluded, vis), bounce);
                                r.L = v3_add(r.L, contrib);
                                if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, li), contrib);
                            }
                        } else {
                            vec3 vis = no_shadow ? v3_one() : shadow_transmittance(kg, svs, so, ls.wi, ls.dist * 0.9999f, u_jitter, smask);
                            if (LT_FOG && !v3_is_zero(vis)) vis = v3_scale(vis, fog_transmittance(fg, so, ls.wi, ls.dist, fog_stream(seed, sample_index, dv, 1)));
                            if (se_on) { // the footage, shadowed
                                r.L = v3_add(r.L, v3_mul(se, vis));
                                se_on = false;
                            }
                            if (!v3_is_zero(vis)) {
                                float w = ls.pdf > 0.0f ? power_heuristic(ls.pdf * sel, e.pdf) : 1.0f;
                                float inv = 1.0f / (sel * (ls.pdf > 0.0f ? ls.pdf : 1.0f));
                                vec3 contrib = clamp_contribution(kg, v3_scale(v3_mul(v3_mul(T, e.f), v3_mul(Le, vis)), w * inv), bounce);
                                r.L = v3_add(r.L, contrib);
                                if (LT_CHANNELS) kernel_lightgroup_add(kg, light_channel(kg, li), contrib);
                            }
                        }
                    }
                }
            }
        }

        if (se_on) r.L = v3_add(r.L, se); // no light sample for the footage: unshadowed
        if (cached) { // an average over many paths: no sample clamp
            r.L = v3_add(r.L, v3_scale(v3_mul(T, v3_mul(c.albedo, cache_E)), K_1_PI));
            break;
        }

        // Russian roulette (Cycles: survival probability sqrt of the throughput).
        float2 ul = path_rng_2d(seed, sample_index, path_dim(dv, RNG_LOBE));
        if (bounce > 0) {
            float q = fminf(sqrtf(fmaxf(v3_max_comp(T), 0.0f)), 1.0f);
            if (ul.y >= q) break;
            T = v3_scale(T, 1.0f / q);
        }

        if (scattered) {
            vec3 nd = phase_hg_sample(d, g, path_rng_2d(seed, sample_index, path_dim(dv, RNG_PHASE)));
            mis_pdf = phase_hg(v3_dot(d, nd), g);
            sel_P = sd.P;
            sel_N = v3_zero();
            prev_set = 0;
            o = sd.P;
            d = nd;
            bounce++;
            volume_b++;
            path_flag = PATH_VOLUME;
            if (bounce > max_total || volume_b > max_volume) terminate = true; // only emission at the next hit
            continue;
        }

        float2 ub = path_rng_2d(seed, sample_index, path_dim(dv, RNG_BSDF));
        BsdfSample bs = closure_sample(kg, c, sd, ul.x, ub, path_rng_2d(seed, sample_index, path_dim(dv, RNG_PHASE)).x);
        if (bs.label == LABEL_NONE) break;
        T = v3_mul(T, bs.weight);
        if (!v3_is_finite(T) || v3_max_comp(T) <= 0.0f) break;
        if (KERNEL_FEATURE_SSS != 0 && (bs.label & LABEL_SUBSURFACE) != 0) {
            // under the surface: the random walk to where it comes out (no bounce counted, as Cycles)
            SssWalk sw = subsurface_walk(kg, CLOSURE_LOBE(c, bs.lobe), sd, T, seed, sample_index, dv);
            if (!sw.ok) break;
            T = sw.T;
            sss_exit = true;
            sss_hit = sw.h;
            d = v3_neg(sw.D); // the exit is shaded as seen from outside
            o = sd.P;
            mis_pdf = 0.0f;
            continue;
        }
        if ((bs.label & LABEL_TRANSPARENT) != 0) {
            transparent++;
            if (transparent > max_transparent) terminate = true;
            vs = volume_stack_cross(kg, vs, sd);
            o = offset_ray(sd.P, sd.Ng, d); // mis_pdf and the path flags are kept: the ray continues straight
            continue;
        }
        bounce++;
        if ((bs.label & LABEL_DIFFUSE) != 0) diffuse++;
        else if ((bs.label & LABEL_TRANSMIT) != 0) transmission++;
        else glossy++;
        if (bounce > max_total || diffuse > max_diffuse || glossy > max_glossy || transmission > max_transmission)
            terminate = true; // only emission at the next hit
        path_flag = ((bs.label & LABEL_DIFFUSE) != 0 ? PATH_DIFFUSE : 0) | ((bs.label & LABEL_GLOSSY) != 0 ? PATH_GLOSSY : 0) |
                    ((bs.label & LABEL_SINGULAR) != 0 ? PATH_SINGULAR : 0) |
                    ((bs.label & LABEL_REFLECT) != 0 ? PATH_REFLECT : 0) | ((bs.label & LABEL_TRANSMIT) != 0 ? PATH_TRANSMIT : 0);
        mis_pdf = bs.pdf;
        sel_P = sd.P;
        sel_N = closure_reflect_only(c) ? sd.N : v3_zero();
        if (vol_state == 0) vol_state = 2; // the volume AOV: a surface came first
        prev_set = LT_LINKING ? object_light_set(kg, sd.object) : 0;
        vs = volume_stack_for_dir(kg, vs, sd, bs.wi);
        o = offset_ray(sd.P, sd.Ng, bs.wi);
        d = bs.wi;
    }
    if (LT_CHANNELS) { // the volume AOV: the media's emission on the camera ray and what the path gathered after scattering there
        int vol_ch = kd_int(kg, KD_AOV_VOLUME);
        if (vol_ch >= 0) {
            if (vol_state == 1) vol_L = v3_add(vol_L, v3_sub(r.L, vol_snap));
            if (v3_is_finite(vol_L)) kernel_lightgroup_add(kg, vol_ch, vol_L);
        }
    }
    if (!v3_is_finite(r.L)) r.L = v3_zero();
    return r;
}
#endif // the two path loops

#endif
