// Subsurface scattering by random walk (Cycles 5.1's subsurface_entry_bounce and subsurface_random_walk): a path that
// picks a subsurface lobe (LOBE_SUBSURFACE, closure_sample: LABEL_SUBSURFACE) refracts into the object, walks inside it as
// in a medium whose single scattering albedo makes the base color come back out (Chiang et al. 2016, "Practical and
// Controllable Subsurface Scattering for Production Path Tracing"), with Dwivedi guided sampling toward the entry plane and
// the opposite side (Křivánek & d'Eon 2014, Meng et al. 2016) and anisotropy by similarity after 9 bounces (Wrenninge et al.),
// until it reaches the same object's surface. The path continues from there with a white diffuse lobe (the integrator).
// Included by kernel_integrator.h (scene_intersect, fetch_triangle, offset_ray). KERNEL_FEATURE_SSS gates every use.
#ifndef KERNEL_SUBSURFACE_H
#define KERNEL_SUBSURFACE_H

#define SSS_MAX_BOUNCES 256       // Cycles' BSSRDF_MAX_BOUNCES
#define SSS_SIMILARITY_LEVEL 9    // past this bounce the walk is isotropic with the reduced coefficients
#define SSS_THROUGHPUT_EPSILON 1e-6f

KSTRUCT(SssWalk)
struct SssWalk {
    bool ok;
    Hit h;  // the exit point on the object's surface
    vec3 D; // direction of the walk's last step (the exit is shaded as seen along -D, from outside)
    vec3 T; // the path's throughput at the exit
};

KFN float sss_comp(vec3 v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); }

// Cycles' subsurface_random_walk_remap: the single scattering albedo (x) giving the multiple scattering albedo, and the
// extinction (y) of the mean free path d, by the anisotropy g.
KFN float2 sss_remap(float albedo, float d, float g) {
    float g2 = g * g, g3 = g2 * g, g4 = g3 * g, g5 = g4 * g, g6 = g5 * g, g7 = g6 * g;
    float A = 1.8260523782f + -1.28451056436f * g + -1.79904629312f * g2 + 9.19393289202f * g3 + -22.8215585862f * g4 +
              32.0234874259f * g5 + -23.6264803333f * g6 + 7.21067002658f * g7;
    float B = 4.98511194385f + 0.127355959438f * expf(31.1491581433f * g + -201.847017512f * g2 + 841.576016723f * g3 +
                                                      -2018.09288505f * g4 + 2731.71560286f * g5 + -1935.41424244f * g6 +
                                                      559.009054474f * g7);
    float C = 1.09686102424f + -0.394704063468f * g + 1.05258115941f * g2 + -8.83963712726f * g3 + 28.8643230661f * g4 +
              -46.8802913581f * g5 + 38.5402837518f * g6 + -12.7181042538f * g7;
    float D = 0.496310210422f + 0.360146581622f * g + -2.15139309747f * g2 + 17.8896899217f * g3 + -55.2984010333f * g4 +
              82.065982243f * g5 + -58.5106008578f * g6 + 15.8478295021f * g7;
    float E = 4.23190299701f + 0.00310603949088f * expf(76.7316253952f * g + -594.356773233f * g2 + 2448.8834203f * g3 +
                                                        -5576.68528998f * g4 + 7116.60171912f * g5 + -4763.54467887f * g6 +
                                                        1303.5318055f * g7);
    float F = 2.40602999408f + -2.51814844609f * g + 9.18494908356f * g2 + -79.2191708682f * g3 + 259.082868209f * g4 +
              -403.613804597f * g5 + 302.85712436f * g6 + -87.4370473567f * g7;
    float blend = powf(albedo, 0.25f);
    float alpha = (1.0f - blend) * A * powf(atanf(B * albedo), C) + blend * D * powf(atanf(E * albedo), F);
    alpha = clampf(alpha, 0.0f, 0.999999f);
    return make_float2(alpha, (1.0f / fmaxf(d, 1e-16f)) / (1.0f - g));
}

// Eq. 67 of d'Eon & Křivánek 2020
KFN float sss_diffusion_length(float alpha) { return 1.0f / sqrtf(1.0f - powf(alpha, 2.44294f - 0.0215813f * alpha + 0.578637f / alpha)); }

// The first hit of the walk's object along (o, d) up to tmax: other objects' surfaces inside it (an eye in a head) are
// passed through, as Cycles' local intersection only sees the object's own.
KFN Hit sss_intersect(KG_ARG, vec3 o, vec3 d, float tmax, int object) {
    float travelled = 0.0f;
    Hit h;
    h.hit = false;
    h.t = tmax;
    h.prim = 0;
    h.u = h.v = 0.0f;
    for (int i = 0; i < 16; i++) {
        Hit c = scene_intersect(kg, o, d, tmax - travelled);
        if (!c.hit) return h;
        bool mine = !(KERNEL_FEATURE_SPHERES != 0 && c.prim >= kd_int(kg, KD_NUM_TRIS)) && fetch_triangle(kg, c.prim).object == object;
        if (mine) {
            c.t += travelled;
            return c;
        }
        vec3 P = v3_madd(o, d, c.t);
        float eps = 1e-5f * fmaxf(1.0f, v3_max_comp(v3_abs(P)));
        o = v3_madd(P, d, eps);
        travelled += c.t + eps;
        if (travelled >= tmax) return h;
    }
    return h;
}

// Cycles' subsurface_entry_bounce: a refraction through a GGX surface of the lobe's roughness and IOR into the object
// (Skin: half the entries diffuse, the other half roughness 1). Zero when it fails.
KFN vec3 sss_entry(Lobe l, ShadingData sd, float2 u) {
    vec3 N = l.N;
    if (l.fresnel == SSS_RANDOM_WALK_SKIN) {
        if (u.x < 0.5f) {
            u.x *= 2.0f;
            return frame_to_world(frame_from_normal(v3_neg(N)), sample_cos_hemisphere(u));
        }
        u.x = 2.0f * (u.x - 0.5f);
    }
    float cos_ni = v3_dot(N, sd.wo);
    if (cos_ni <= 0.0f) return v3_zero();
    Frame fr = frame_from_normal(N);
    float a = fmaxf(l.alpha_y, 1e-4f);
    vec3 H = frame_to_world(fr, ggx_sample_vndf(frame_to_local(fr, sd.wo), a, a, u.x, u.y));
    float neta = 1.0f / l.eta, cos_hi = v3_dot(H, sd.wo);
    float dnp = fmaxf(sqrtf(fmaxf(1.0f - neta * neta * (1.0f - cos_hi * cos_hi), 0.0f)), 1e-7f);
    return v3_norm(v3_add(v3_scale(sd.wo, -neta), v3_scale(H, neta * cos_hi - dnp)));
}

// The walk from surface point sd (picked lobe l) with path throughput T (the lobe's weight already in it). RNG: the
// vertex's RNG_SSS_ENTRY, then 3 pairs per step in their own range (RNG_SSS_BASE).
KFN SssWalk subsurface_walk(KG_ARG, Lobe l, ShadingData sd, vec3 T, kuint seed, int sample_index, int dv) {
    SssWalk w;
    w.ok = false;
    w.h.hit = false;
    w.h.t = 0.0f;
    w.h.prim = 0;
    w.h.u = w.h.v = 0.0f;
    w.D = v3_zero();
    w.T = v3_zero();
    vec3 D = sss_entry(l, sd, path_rng_2d(seed, sample_index, path_dim(dv, RNG_SSS_ENTRY)));
    if (!(v3_dot(sd.Ng, D) < 0.0f)) return w; // sampling failed, or the refraction stays outside
    vec3 N = l.N, P0 = sd.P;
    vec3 P = offset_ray(sd.P, sd.Ng, D);
    // Volume coefficients of the walk (the albedo comes back by the scattering: the lobe's weight is without it)
    float g = l.g;
    float2 cr = sss_remap(l.f0.x, l.f90.x, g), cg = sss_remap(l.f0.y, l.f90.y, g), cb = sss_remap(l.f0.z, l.f90.z, g);
    vec3 alpha = v3(cr.x, cg.x, cb.x), sigma_t = v3(cr.y, cg.y, cb.y);
    // low albedos (diffusion length 1: an infinite phase) take a higher alpha and less throughput
    const float min_alpha = 0.2f;
    if (alpha.x < min_alpha) {
        T.x *= alpha.x / min_alpha;
        alpha.x = min_alpha;
    }
    if (alpha.y < min_alpha) {
        T.y *= alpha.y / min_alpha;
        alpha.y = min_alpha;
    }
    if (alpha.z < min_alpha) {
        T.z *= alpha.z / min_alpha;
        alpha.z = min_alpha;
    }
    vec3 sigma_s = v3_mul(sigma_t, alpha);
    float dl = sss_diffusion_length(v3_max_comp(alpha));
    if (!(dl > 1.0f)) return w;
    float phase_log = logf((dl + 1.0f) / (dl - 1.0f));
    float guided_org = 1.0f - fmaxf(0.5f, powf(fabsf(g), 0.125f));
    vec3 sigma_s_star = v3_scale(sigma_s, 1.0f - g);
    vec3 sigma_t_star = v3_add(v3_sub(sigma_t, sigma_s), sigma_s_star);
    bool hit = false, opposite = false;
    float opposite_dist = 0.0f;
    int object = sd.object;
    for (int b = 0; b < SSS_MAX_BOUNCES; b++) {
        bool similar = b > SSS_SIMILARITY_LEVEL;
        float gb = similar ? 0.0f : g, guided_fraction = similar ? 0.75f : guided_org;
        vec3 st = similar ? sigma_t_star : sigma_t, ss = similar ? sigma_s_star : sigma_s;
        int dim = RNG_SSS_BASE + (dv * SSS_MAX_BOUNCES + b) * 3;
        float2 u0 = path_rng_2d(seed, sample_index, dim);     // color channel, distance
        float2 u1 = path_rng_2d(seed, sample_index, dim + 1); // guide strategy, guide direction
        // Color channel by throughput x albedo (MIS by the balance heuristic over the three)
        vec3 cw = v3_abs(v3_mul(T, alpha));
        float csum = cw.x + cw.y + cw.z;
        vec3 cpdf = (1.0f - csum) < 1.0f ? v3_scale(cw, 1.0f / csum) : v3_splat(1.0f / 3.0f);
        int ch = u0.x < cpdf.x ? 0 : (u0.x < cpdf.x + cpdf.y ? 1 : 2);
        float sample_st = sss_comp(st, ch);
        float back_fraction = 0.0f, fwd_factor = 0.0f, back_factor = 0.0f, fwd_stretch = 1.0f, back_stretch = 1.0f;
        if (b > 0) { // the first step keeps the entry direction (classic distance sampling)
            bool guided = u1.x < guided_fraction;
            bool backward = false;
            if (opposite) {
                float x = clampf(v3_dot(v3_sub(P, P0), v3_neg(N)), 0.0f, opposite_dist);
                back_fraction = 1.0f / (1.0f + expf((opposite_dist - 2.0f * x) / dl));
                backward = u1.y < back_fraction;
            }
            float2 us = path_rng_2d(seed, sample_index, dim + 2);
            float cos_t, hg_pdf;
            vec3 nd;
            if (guided) {
                cos_t = dl - (dl + 1.0f) * expf(-us.x * phase_log);
                if (backward) cos_t = -cos_t;
                float sin_t = ksafe_sqrt(1.0f - cos_t * cos_t), phi = K_2PI * us.y;
                nd = frame_to_world(frame_from_normal(N), v3(sin_t * cosf(phi), sin_t * sinf(phi), cos_t));
                hg_pdf = phase_hg(v3_dot(D, nd), gb);
            } else {
                nd = phase_hg_sample(D, gb, us);
                hg_pdf = phase_hg(v3_dot(D, nd), gb);
                cos_t = v3_dot(nd, N);
            }
            D = nd;
            float inv_hg = 1.0f / fmaxf(hg_pdf, 1e-20f);
            fwd_factor = (0.5f * K_1_PI) / ((dl - cos_t) * phase_log) * inv_hg;
            back_factor = (0.5f * K_1_PI) / ((dl + cos_t) * phase_log) * inv_hg;
            fwd_stretch = 1.0f - cos_t / dl;
            back_stretch = 1.0f + cos_t / dl;
            if (guided) sample_st *= backward ? back_stretch : fwd_stretch;
        }
        float t = -logf(1.0f - u0.y) / sample_st;
        // the first step looks 10 mean free paths ahead for the opposite side (it guides back toward it)
        float tmax = b == 0 ? fmaxf(t, 10.0f / fminf(st.x, fminf(st.y, st.z))) : t;
        Hit h = sss_intersect(kg, P, D, tmax, object);
        hit = h.hit;
        float thit = hit ? h.t : tmax;
        if (b == 0) {
            if (hit) {
                opposite = true;
                opposite_dist = v3_dot(v3_sub(v3_madd(P, D, thit), P0), v3_neg(N));
            }
            hit = hit && thit < t;
        }
        if (hit) {
            t = thit;
            w.h = h;
        }
        P = v3_madd(P, D, t);
        vec3 tr = v3_exp(v3_scale(st, -t));
        vec3 pdf = hit ? tr : v3_mul(st, tr);
        if (b > 0) {
            vec3 sf = v3_scale(st, fwd_stretch);
            vec3 gpdf = hit ? v3_exp(v3_scale(sf, -t)) : v3_mul(sf, v3_exp(v3_scale(sf, -t)));
            if (opposite) {
                vec3 sbk = v3_scale(st, back_stretch);
                vec3 bpdf = hit ? v3_exp(v3_scale(sbk, -t)) : v3_mul(sbk, v3_exp(v3_scale(sbk, -t)));
                gpdf = v3_mix(v3_scale(gpdf, fwd_factor), v3_scale(bpdf, back_factor), back_fraction);
            } else {
                gpdf = v3_scale(gpdf, fwd_factor);
            }
            pdf = v3_mix(pdf, gpdf, guided_fraction);
        }
        float den = v3_dot(cpdf, pdf);
        T = v3_scale(hit ? v3_mul(T, tr) : v3_mul(T, v3_mul(ss, tr)), den > 0.0f ? 1.0f / den : 0.0f);
        if (hit) break;
        if (!(v3_max_comp(T) >= SSS_THROUGHPUT_EPSILON)) break; // also NaN
    }
    if (!hit || !v3_is_finite(T)) return w;
    w.ok = true;
    w.D = D;
    w.T = T;
    return w;
}

#endif
