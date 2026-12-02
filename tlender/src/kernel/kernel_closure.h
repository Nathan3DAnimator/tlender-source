// Closures: the list of weighted BSDF lobes (plus emission and transparency) at a shading point.
//
// This is the single entry point between materials and the integrator, on both CPU and GPU:
//   Closure shader_eval_surface(KG_ARG, ShadingData sd, bool lobes)
// It builds the closure from the material of sd.mat. Shader nodes add to the closure through
// the closure_add_* functions below (Principled BSDF, Diffuse, Glossy, Glass, Emission,
// Transparent), each with a weight, which is how Mix Shader / Add Shader combine them.
// On the GPU the lobes live in one private array instead of the struct: a closure passed by value
// would otherwise be copied whole at every call, which costs far more than the BSDF math.
#ifndef KERNEL_CLOSURE_H
#define KERNEL_CLOSURE_H

#include "kernel_bsdf.h"

#ifdef KERNEL_GLSL
Lobe g_lobes[KMAX_LOBES];
#define CLOSURE_LOBE(c, i) g_lobes[i]
#else
#define CLOSURE_LOBE(c, i) (c).lobes[i]
#endif

// lobes = false: shadow rays and light shaders only need emission and transparency.
KFN Closure closure_empty_mode(bool lobes) {
    Closure c;
    c.n = 0;
    c.lobes_enabled = lobes;
    c.sss_diffuse = false;
    c.emission = v3_zero();
    c.transparent = v3_zero();
    c.transparent_sample_weight = 0.0f;
    c.sum_sample_weight = 0.0f;
    c.albedo = v3_zero();
    return c;
}

KFN Closure closure_empty() { return closure_empty_mode(true); }

KFN Lobe lobe_new(int type, vec3 weight, vec3 N) {
    Lobe l;
    l.type = type;
    l.weight = weight;
    l.sample_weight = v3_avg(weight);
    l.N = N;
    l.T = v3(1.0f, 0.0f, 0.0f);
    l.alpha_x = l.alpha_y = 0.0f;
    l.eta = 1.0f;
    l.fresnel = FRESNEL_NONE;
    l.f0 = l.f90 = l.tint_t = v3_one();
    l.energy_scale = 1.0f;
    l.g = 0.0f;
    return l;
}

// `albedo` estimates the lobe's reflectance (relative to its weight): it scales the sampling
// probability and feeds the denoiser albedo guide.
KFN Closure closure_push(Closure c, Lobe l, vec3 albedo) {
    if (!c.lobes_enabled) return c;
    l.sample_weight = v3_avg(v3_mul(v3_abs(l.weight), albedo));
    if (!(l.sample_weight > CLOSURE_WEIGHT_CUTOFF) || c.n >= KMAX_LOBES) return c;
    c.albedo = v3_add(c.albedo, v3_mul(l.weight, albedo));
    c.sum_sample_weight += l.sample_weight;
    CLOSURE_LOBE(c, c.n) = l;
    c.n += 1;
    return c;
}

#include "kernel_hair.h" // the hair lobes (they use lobe_new)

// --- Microfacet roughness and energy compensation -------------------------------------

// Multiscatter GGX (Cycles' "preserve energy", after Kulla & Conty): the single-scattering lobe is
// scaled by 1 + Fms * (1 - E) / E, which is 1 / E for a white Fresnel (white furnace = 1).
KFN Lobe ggx_preserve_energy(KG_ARG, Lobe l, float cos_no, vec3 Fss) {
    float rough = sqrtf(sqrtf(l.alpha_x * l.alpha_y));
    float E = lut_2d(kg, LUT_GGX_E, 32, 32, rough, cos_no);
    float Eavg = lut_1d(kg, LUT_GGX_EAVG, 32, rough);
    float missing = (1.0f - E) / fmaxf(E, 1e-4f);
    vec3 Fms = v3_div(v3_scale(Fss, Eavg), v3_sub(v3_one(), v3_scale(Fss, 1.0f - Eavg)));
    l.weight = v3_mul(l.weight, v3_add(v3_one(), v3_scale(Fms, missing)));
    return l;
}

// Single-scattering albedo of the GGX lobe with F = 1 (to account for missing energy without compensation).
KFN float ggx_E(KG_ARG, Lobe l, float cos_no) {
    return lut_2d(kg, LUT_GGX_E, 32, 32, sqrtf(sqrtf(l.alpha_x * l.alpha_y)), cos_no);
}

// Reflectance of a dielectric reflection lobe (f0..f90 with the real Fresnel shape of eta).
KFN vec3 dielectric_layer_albedo(KG_ARG, Lobe l, float cos_no, bool compensated) {
    float rough = sqrtf(sqrtf(l.alpha_x * l.alpha_y));
    float s = lut_3d(kg, LUT_DIEL_S, 16, rough, cos_no, ior_to_z(l.eta));
    vec3 r = v3_mix(l.f0, l.f90, s);
    return compensated ? r : v3_scale(r, ggx_E(kg, l, cos_no));
}

KFN Lobe lobe_set_roughness(Lobe l, float roughness, float anisotropic, float rotation, vec3 T) {
    float a = ksqr(ksaturate(roughness));
    l.alpha_x = a;
    l.alpha_y = a;
    l.T = T;
    if (anisotropic > 0.0f) {
        float aspect = sqrtf(1.0f - ksaturate(anisotropic) * 0.9f);
        l.alpha_x = a / aspect;
        l.alpha_y = a * aspect;
        if (rotation != 0.0f) { // rotate the tangent around N
            float ang = rotation * K_2PI;
            vec3 b = v3_cross(l.N, T);
            l.T = v3_add(v3_scale(T, cosf(ang)), v3_scale(b, sinf(ang)));
        }
    }
    return l;
}

// --- Closure building blocks (one per shader node) --------------------------------------

KFN Closure closure_add_emission(Closure c, vec3 emission) {
    c.emission = v3_add(c.emission, emission);
    return c;
}

KFN Closure closure_add_transparent(Closure c, vec3 weight) {
    c.transparent = v3_add(c.transparent, weight);
    float sw = v3_avg(weight);
    c.transparent_sample_weight += sw;
    c.sum_sample_weight += sw;
    return c;
}

KFN Closure closure_add_diffuse(KG_ARG, Closure c, vec3 weight, vec3 color, float roughness, vec3 N) {
    Lobe l = lobe_new(LOBE_DIFFUSE, weight, N);
    l.f0 = v3_saturate(color);
    l.alpha_x = ksaturate(roughness);
    return closure_push(c, l, l.f0);
}

KFN Closure closure_add_translucent(Closure c, vec3 weight, vec3 N) {
    return closure_push(c, lobe_new(LOBE_TRANSLUCENT, weight, N), v3_one());
}

// Glossy BSDF node: GGX reflection tinted by color (F = 1), multiscatter like Cycles' default.
KFN Closure closure_add_glossy(KG_ARG, Closure c, vec3 weight, vec3 color, float roughness, float anisotropy,
                               float rotation, vec3 N, vec3 T, vec3 wo, bool multiscatter) {
    Lobe l = lobe_new(LOBE_GGX, v3_mul(weight, v3_clamp_min(color, 0.0f)), N);
    l = lobe_set_roughness(l, roughness, anisotropy, rotation, T);
    float cos_no = fmaxf(v3_dot(N, wo), 1e-4f);
    if (multiscatter) l = ggx_preserve_energy(kg, l, cos_no, v3_one());
    return closure_push(c, l, multiscatter ? v3_one() : v3_splat(ggx_E(kg, l, cos_no)));
}

// Glass: reflection tinted by refl_tint, refraction by trans_tint. ior relative to the outside. Anisotropic as the
// Glossy (Blender 5.x's Glass BSDF: Anisotropy, Rotation, Tangent).
KFN Closure closure_add_glass_aniso(KG_ARG, Closure c, vec3 weight, vec3 refl_tint, vec3 trans_tint, float roughness,
                                    float anisotropy, float rotation, vec3 T, float ior, vec3 N, ShadingData sd) {
    Lobe l = lobe_new(LOBE_GLASS, weight, N);
    float eta = fmaxf(ior, 1e-5f);
    l.eta = sd.backfacing ? 1.0f / eta : eta;
    l = lobe_set_roughness(l, roughness, anisotropy, rotation, T);
    l.f0 = refl_tint;
    l.tint_t = trans_tint;
    float F = fresnel_dielectric(fmaxf(v3_dot(N, sd.wo), 1e-4f), l.eta);
    vec3 alb = v3_add(v3_scale(refl_tint, F), v3_scale(trans_tint, 1.0f - F));
    return closure_push(c, l, alb);
}
KFN Closure closure_add_glass(KG_ARG, Closure c, vec3 weight, vec3 refl_tint, vec3 trans_tint, float roughness,
                              float ior, vec3 N, ShadingData sd) {
    return closure_add_glass_aniso(kg, c, weight, refl_tint, trans_tint, roughness, 0.0f, 0.0f, sd.dPdu, ior, N, sd);
}

// The Principled's glass under a thin film (A4): `film` is the film's Fresnel at the normal (fresnel_thin_film); the
// lobe reflects that color and lets the rest through, whatever the microfacet (exact on smooth glass).
KFN Closure closure_add_glass_film(KG_ARG, Closure c, vec3 weight, vec3 refl_tint, vec3 trans_tint, float roughness,
                                   float ior, vec3 N, ShadingData sd, vec3 film) {
    Lobe l = lobe_new(LOBE_GLASS, weight, N);
    float eta = fmaxf(ior, 1e-5f);
    l.eta = sd.backfacing ? 1.0f / eta : eta;
    l = lobe_set_roughness(l, roughness, 0.0f, 0.0f, sd.dPdu);
    l.f0 = refl_tint;
    l.tint_t = trans_tint;
    l.fresnel = FRESNEL_THIN_FILM;
    l.f90 = film;
    vec3 alb = v3_add(v3_mul(refl_tint, film), v3_mul(trans_tint, v3_sub(v3_one(), film)));
    return closure_push(c, l, alb);
}

// Refraction BSDF (Cycles' refraction closure): the glass lobe without its reflection; the tint passes whole (no Fresnel)
// but at total internal reflection. The extended module (FRESNEL_REFRACTION); without it, the glass lobe's refraction.
KFN Closure closure_add_refraction(KG_ARG, Closure c, vec3 weight, vec3 tint, float roughness, float ior, vec3 N, ShadingData sd) {
    Lobe l = lobe_new(LOBE_GLASS, weight, N);
    float eta = fmaxf(ior, 1e-5f);
    l.eta = sd.backfacing ? 1.0f / eta : eta;
    l = lobe_set_roughness(l, roughness, 0.0f, 0.0f, sd.dPdu);
    l.f0 = v3_zero();
    l.tint_t = tint;
    if (KERNEL_FEATURE_HAIR != 0) l.fresnel = FRESNEL_REFRACTION;
    float F = fresnel_dielectric(fmaxf(v3_dot(N, sd.wo), 1e-4f), l.eta);
    return closure_push(c, l, KERNEL_FEATURE_HAIR != 0 ? (F < 1.0f ? tint : v3_zero()) : v3_scale(tint, 1.0f - F));
}

// Dispersion (OpenPBR's transmission_dispersion, Blender's Principled Transmission Dispersion): the IOR varies with the
// wavelength by Cauchy's n = A + B / lambda^2, with n(587.6 nm) = ior and the Abbe number V = (n_d - 1) / (n_F - n_C)
// (486.1 and 656.3 nm). Each color channel refracts at its own wavelength: one glass lobe per channel, of that channel's
// weight, so picking a lobe picks the wavelength (and the light that reaches it through rough glass is that channel's).
// A path down to one channel (PATH_MONO_*) keeps it: only that lobe. inv_abbe = scale / Abbe number.
#define DISPERSION_LAMBDA_R 0.6100f // micrometers: the channels' wavelengths
#define DISPERSION_LAMBDA_G 0.5490f
#define DISPERSION_LAMBDA_B 0.4660f
KFN float dispersion_ior(float ior, float inv_abbe, float lambda) {
    float b = (ior - 1.0f) * inv_abbe / (1.0f / (0.48613f * 0.48613f) - 1.0f / (0.65627f * 0.65627f));
    return ior + b * (1.0f / (lambda * lambda) - 1.0f / (0.58756f * 0.58756f));
}
KFN Closure closure_add_dispersive_glass(KG_ARG, Closure c, vec3 weight, vec3 refl_tint, vec3 trans_tint, float roughness,
                                         float ior, float inv_abbe, vec3 N, ShadingData sd) {
    int mono = sd.path_flag & PATH_MONO;
    for (int ch = 0; ch < 3 + KINT(roughness < -1.0f); ch++) { // a runtime bound: not unrolled
        int bit = ch == 0 ? PATH_MONO_R : ch == 1 ? PATH_MONO_G : PATH_MONO_B;
        if (mono != 0 && mono != bit) continue;
        vec3 mask = v3(ch == 0 ? 1.0f : 0.0f, ch == 1 ? 1.0f : 0.0f, ch == 2 ? 1.0f : 0.0f);
        float lambda = ch == 0 ? DISPERSION_LAMBDA_R : ch == 1 ? DISPERSION_LAMBDA_G : DISPERSION_LAMBDA_B;
        c = closure_add_glass(kg, c, v3_mul(weight, mask), refl_tint, trans_tint, roughness,
                              fmaxf(dispersion_ior(ior, inv_abbe, lambda), 1.0001f), N, sd);
    }
    return c;
}

// Toon BSDF (Cycles' svm: size clamped to 1e-5..1, smooth to 0..1): a lobe constant inside its cone. Without the extended
// module, a Lambert (diffuse) or a GGX of roughness = size (glossy).
KFN Closure closure_add_toon(KG_ARG, Closure c, vec3 weight, float size, float smth, vec3 N, bool glossy) {
    if (KERNEL_FEATURE_HAIR == 0) {
        Lobe f = lobe_new(glossy ? LOBE_GGX : LOBE_DIFFUSE, weight, N);
        if (glossy) f = lobe_set_roughness(f, size, 0.0f, 0.0f, v3(1.0f, 0.0f, 0.0f));
        return closure_push(c, f, v3_one());
    }
    Lobe l = lobe_new(glossy ? LOBE_TOON_GLOSSY : LOBE_TOON_DIFFUSE, weight, N);
    l.alpha_x = clampf(size, 1e-5f, 1.0f);
    l.alpha_y = ksaturate(smth);
    return closure_push(c, l, v3_one());
}

// The F82 fit of a conductor's Fresnel (Cycles: its value at 0 and ~82 degrees), as the b term of fresnel_f82.
KFN vec3 conductor_f82_b(vec3 n, vec3 k, vec3 F0) {
    vec3 F82 = fresnel_conductor(1.0f / 7.0f, n, k);
    return v3_scale(v3_sub(v3_mix(F0, v3_one(), 0.46266436f), F82), 17.651384f);
}

// Metallic BSDF (Blender 4.2+): F82 Tint (base color and edge tint, as the Principled's metallic) or Physical Conductor
// (complex IOR n + ik per channel; the extended module, else its F82 fit), anisotropic GGX, multiscatter as Cycles (the
// conductor's Fss from its F82 fit).
KFN Closure closure_add_metallic(KG_ARG, Closure c, vec3 weight, vec3 base, vec3 edge, vec3 n, vec3 k, float roughness,
                                 float anisotropy, float rotation, vec3 N, vec3 T, vec3 wo, bool multiscatter, bool physical) {
    Lobe l = lobe_new(LOBE_GGX, weight, N);
    l = lobe_set_roughness(l, roughness, anisotropy, rotation, T);
    float cos_no = fmaxf(v3_dot(N, wo), 1e-4f);
    vec3 F0, B;
    if (physical) {
        n = v3_clamp_min(n, 0.0f);
        k = v3_clamp_min(k, 0.0f);
        F0 = fresnel_conductor(1.0f, n, k);
        B = conductor_f82_b(n, k, F0);
    } else {
        F0 = v3_saturate(base);
        B = f82_tint_b(F0, v3_saturate(edge));
    }
    bool exact = physical && KERNEL_FEATURE_HAIR != 0;
    l.fresnel = exact ? FRESNEL_CONDUCTOR : FRESNEL_F82;
    l.f0 = exact ? n : F0;
    l.f90 = exact ? k : B;
    if (multiscatter) {
        vec3 Fss = v3_saturate(v3_sub(v3_mix(F0, v3_one(), 1.0f / 21.0f), v3_scale(B, 1.0f / 126.0f)));
        l = ggx_preserve_energy(kg, l, cos_no, Fss);
    }
    return closure_push(c, l, exact ? fresnel_conductor(cos_no, n, k) : fresnel_f82(F0, B, cos_no));
}

// Sheen BSDF node and the Principled sheen layer: microfiber lobe. Its albedo (from a table) also
// darkens the layers below it in the Principled BSDF.
KFN float sheen_albedo(KG_ARG, float roughness, float cos_no) {
    return lut_2d(kg, LUT_SHEEN_E, 32, 32, ksaturate(roughness), cos_no);
}

KFN Closure closure_add_sheen(KG_ARG, Closure c, vec3 weight, float roughness, vec3 N, vec3 wo) {
    Lobe l = lobe_new(LOBE_SHEEN, weight, N);
    l.alpha_x = ksaturate(roughness);
    return closure_push(c, l, v3_splat(sheen_albedo(kg, roughness, fmaxf(v3_dot(N, wo), 1e-4f))));
}

// Dielectric GGX reflection layer (Principled specular and coat). The caller scales the layers below
// by 1 - its albedo (dielectric_layer_albedo).
KFN Lobe dielectric_lobe(KG_ARG, vec3 weight, vec3 N, vec3 T, float roughness, float anisotropic, float rotation,
                         float eta, vec3 tint, bool multiscatter, float cos_no) {
    Lobe l = lobe_new(LOBE_GGX, weight, N);
    l = lobe_set_roughness(l, roughness, anisotropic, rotation, T);
    l.fresnel = FRESNEL_SCHLICK_IOR;
    l.eta = eta;
    l.f0 = v3_scale(v3_clamp_min(tint, 0.0f), F0_from_ior(eta));
    l.f90 = v3_one();
    if (multiscatter) {
        float savg = lut_1d(kg, LUT_DIEL_SAVG, 32, ior_to_z(eta));
        l = ggx_preserve_energy(kg, l, cos_no, v3_mix(l.f0, l.f90, savg));
    }
    return l;
}

// Subsurface scattering (Cycles' bssrdf_setup + bssrdf_setup_radius): a BSSRDF lobe of weight `weight` x albedo, walked
// under the surface by kernel_subsurface.h. Channels with no radius go to a diffuse lobe; the radius is the mean free path
// of Random Walk and Christensen-Burley (x 1 / 4 pi, Cycles 4+), and for Random Walk (Skin) the diffusion length of the
// albedo by the dipole (Jensen's Fdr of the IOR). Without the feature (the realtime engine) the lobe is the diffuse.
KFN float bssrdf_dipole_rd(float ap, float fourthird_a) {
    float s = sqrtf(3.0f * (1.0f - ap));
    return 0.5f * ap * (1.0f + expf(-fourthird_a * s)) * expf(-s);
}
KFN float bssrdf_dipole_alpha_prime(float rd, float fourthird_a) {
    if (rd < 1e-4f) return 0.0f;
    if (rd >= 0.995f) return 0.999999f;
    float x0 = 0.0f, x1 = 1.0f, xmid = 0.5f;
    for (int i = 0; i < 12 + KINT(rd < 0.0f); i++) { // bisection (a runtime bound: not unrolled)
        xmid = 0.5f * (x0 + x1);
        if (bssrdf_dipole_rd(xmid, fourthird_a) < rd) x0 = xmid;
        else x1 = xmid;
    }
    return xmid;
}

KFN Closure closure_add_subsurface(KG_ARG, Closure c, vec3 weight, vec3 albedo, vec3 radius, float ior, float alpha,
                                   float anisotropy, int method, vec3 N) {
    albedo = v3_saturate(albedo);
    if (KERNEL_FEATURE_SSS == 0) return closure_add_diffuse(kg, c, weight, albedo, 0.0f, N);
    radius = v3_clamp_min(radius, 0.0f);
    // channels too small to sample (Cycles' BSSRDF_MIN_RADIUS) are diffuse
    vec3 dw = v3(radius.x < 1e-8f ? weight.x : 0.0f, radius.y < 1e-8f ? weight.y : 0.0f, radius.z < 1e-8f ? weight.z : 0.0f);
    int channels = (radius.x < 1e-8f ? 0 : 1) + (radius.y < 1e-8f ? 0 : 1) + (radius.z < 1e-8f ? 0 : 1);
    if (channels < 3) c = closure_add_diffuse(kg, c, dw, albedo, 0.0f, N);
    if (channels == 0) return c;
    Lobe l = lobe_new(LOBE_SUBSURFACE, v3_sub(weight, dw), N);
    l.f0 = albedo;
    l.eta = clampf(ior, 1.01f, 3.8f);
    l.g = clampf(anisotropy, 0.0f, 0.9f);
    l.fresnel = method;
    l.alpha_x = 0.0f; // the diffuse fallback reads it as the roughness: Lambert
    l.alpha_y = method == SSS_RANDOM_WALK_SKIN ? 1.0f : ksaturate(alpha);
    if (method == SSS_RANDOM_WALK_SKIN) {
        float inv = 1.0f / l.eta;
        float fdr = inv * (-1.440f * inv + 0.710f) + 0.668f + 0.0636f * l.eta;
        float fa = (4.0f / 3.0f) * (1.0f + fdr) / (1.0f - fdr);
        radius = v3(radius.x * sqrtf(3.0f * (1.0f - bssrdf_dipole_alpha_prime(albedo.x, fa))),
                    radius.y * sqrtf(3.0f * (1.0f - bssrdf_dipole_alpha_prime(albedo.y, fa))),
                    radius.z * sqrtf(3.0f * (1.0f - bssrdf_dipole_alpha_prime(albedo.z, fa))));
    } else {
        radius = v3_scale(radius, 0.25f * K_1_PI);
    }
    l.f90 = radius;
    // Cycles: sample weight |average(weight x albedo)| x the channels it samples
    l.sample_weight = fabsf(v3_avg(v3_mul(l.weight, albedo))) * KFLOAT(channels);
    if (!c.lobes_enabled || !(l.sample_weight > CLOSURE_WEIGHT_CUTOFF) || c.n >= KMAX_LOBES) return c;
    c.albedo = v3_add(c.albedo, v3_mul(l.weight, albedo));
    c.sum_sample_weight += l.sample_weight;
    CLOSURE_LOBE(c, c.n) = l;
    c.n += 1;
    return c;
}

// Principled BSDF (Blender 4.x layering): coat over sheen over emission over metallic, transmission
// and the specular layer over subsurface and diffuse.
// Thin film (A4): with a thickness above 0.1 nm the Fresnel of the specular layer and of the transmission is the film's
// interference color (fresnel_thin_film), taken at the layer's normal: exact on a smooth surface (a soap bubble); on a
// rough one the color does not change from microfacet to microfacet. The metallic layer has no film.
KFN Closure closure_add_principled(KG_ARG, Closure c, KPrincipled p, vec3 weight, bool multiscatter,
                                   ShadingData sd, vec3 N, vec3 T, vec3 coat_N) {
    vec3 wo = sd.wo;
    float cos_no = fmaxf(v3_dot(N, wo), 1e-4f);
    vec3 base = v3_saturate(p.base_color);
    float alpha = ksaturate(p.alpha);
    if (alpha < 1.0f) {
        c = closure_add_transparent(c, v3_scale(weight, 1.0f - alpha));
        weight = v3_scale(weight, alpha);
    }
    float ior = fmaxf(p.ior, 1e-5f);
    float roughness = ksaturate(p.roughness);
    float metallic = ksaturate(p.metallic), transmission = ksaturate(p.transmission_weight);

    // Coat: a clear dielectric layer with its own normal, tinting what is below it.
    float coat = ksaturate(p.coat_weight);
    if (coat > CLOSURE_WEIGHT_CUTOFF) {
        float coat_ior = fmaxf(p.coat_ior, 1.0f);
        float ceta = sd.backfacing ? 1.0f / coat_ior : coat_ior;
        float ccos = fmaxf(v3_dot(coat_N, wo), 1e-4f);
        if (ceta != 1.0f) {
            Lobe l = dielectric_lobe(kg, v3_scale(weight, coat), coat_N, T, p.coat_roughness, 0.0f, 0.0f, ceta, v3_one(),
                                     multiscatter, ccos);
            vec3 alb = dielectric_layer_albedo(kg, l, ccos, multiscatter);
            c = closure_push(c, l, alb);
            weight = v3_scale(weight, 1.0f - coat * ksaturate(v3_max_comp(alb)));
        }
        vec3 tint = v3_clamp_min(p.coat_tint, 0.0f);
        if (!(tint.x == 1.0f && tint.y == 1.0f && tint.z == 1.0f)) {
            // Absorption along the refracted path through the coat (Cycles: optical depth 1 / cos).
            float cos_t = ksafe_sqrt(1.0f - (1.0f - ccos * ccos) / (coat_ior * coat_ior));
            vec3 absorbed = v3_pow(tint, 1.0f / fmaxf(cos_t, 1e-4f));
            weight = v3_mul(weight, v3_mix(v3_one(), absorbed, coat));
        }
    }

    // Sheen: microfiber layer.
    float sheen = fmaxf(p.sheen_weight, 0.0f);
    if (sheen > CLOSURE_WEIGHT_CUTOFF) {
        vec3 sw = v3_scale(v3_clamp_min(p.sheen_tint, 0.0f), sheen);
        float e = sheen_albedo(kg, p.sheen_roughness, cos_no);
        c = closure_add_sheen(kg, c, v3_mul(weight, sw), p.sheen_roughness, N, wo);
        weight = v3_scale(weight, ksaturate(1.0f - v3_max_comp(sw) * e));
    }

    // Emission, under coat and sheen.
    c = closure_add_emission(c, v3_mul(weight, v3_scale(p.emission_color, p.emission_strength)));

    // Metallic: F82-tint conductor.
    if (metallic > CLOSURE_WEIGHT_CUTOFF) {
        Lobe l = lobe_new(LOBE_GGX, v3_scale(weight, metallic), N);
        l = lobe_set_roughness(l, roughness, p.anisotropic, p.anisotropic_rotation, T);
        l.fresnel = FRESNEL_F82;
        l.f0 = base;
        l.f90 = f82_tint_b(base, v3_saturate(p.specular_tint));
        if (multiscatter) {
            vec3 Fss = v3_sub(v3_mix(l.f0, v3_one(), 1.0f / 21.0f), v3_scale(l.f90, 1.0f / 126.0f));
            l = ggx_preserve_energy(kg, l, cos_no, Fss);
        }
        c = closure_push(c, l, fresnel_f82(l.f0, l.f90, cos_no));
        weight = v3_scale(weight, 1.0f - metallic);
    }

    // Thin film: the IORs over the incident side's (on a back face, the material's)
    bool film = p.thin_film_thickness > 0.1f;
    float film_eta = fmaxf(p.thin_film_ior, 1e-5f) / (sd.backfacing ? ior : 1.0f);

    // Transmission: glass, refraction tinted by sqrt(base color) (a closed object is crossed twice).
    if (transmission > CLOSURE_WEIGHT_CUTOFF) {
        if (film)
            c = closure_add_glass_film(kg, c, v3_scale(weight, transmission), v3_saturate(p.specular_tint), v3_sqrt(base), roughness,
                                       ior, N, sd, fresnel_thin_film(cos_no, film_eta, sd.backfacing ? 1.0f / ior : ior, p.thin_film_thickness));
        else if (KERNEL_FEATURE_HAIR != 0 && p.dispersion_scale > 0.0f && p.dispersion_abbe > 0.0f)
            c = closure_add_dispersive_glass(kg, c, v3_scale(weight, transmission), v3_saturate(p.specular_tint), v3_sqrt(base),
                                             roughness, ior, ksaturate(p.dispersion_scale) / p.dispersion_abbe, N, sd);
        else
            c = closure_add_glass(kg, c, v3_scale(weight, transmission), v3_saturate(p.specular_tint), v3_sqrt(base),
                                  roughness, ior, N, sd);
        weight = v3_scale(weight, 1.0f - transmission);
    }

    // Specular layer: dielectric reflection over diffuse, IOR scaled by Specular IOR Level.
    float eta = sd.backfacing ? 1.0f / ior : ior;
    float f0 = F0_from_ior(eta);
    if (p.specular_ior_level != 0.5f) {
        f0 *= 2.0f * fmaxf(p.specular_ior_level, 0.0f);
        eta = ior_from_F0(f0);
        if (ior < 1.0f) eta = 1.0f / eta;
    }
    if (film) {
        Lobe l = lobe_new(LOBE_GGX, weight, N);
        l = lobe_set_roughness(l, roughness, p.anisotropic, p.anisotropic_rotation, T);
        l.fresnel = FRESNEL_THIN_FILM;
        l.eta = eta;
        l.f0 = v3_mul(v3_clamp_min(p.specular_tint, 0.0f), fresnel_thin_film(cos_no, film_eta, eta, p.thin_film_thickness));
        l.f90 = l.f0;
        c = closure_push(c, l, l.f0);
        weight = v3_mul(weight, v3_splat(1.0f - ksaturate(v3_max_comp(l.f0))));
    } else if (eta != 1.0f && f0 > 0.0f) {
        Lobe l = dielectric_lobe(kg, weight, N, T, roughness, p.anisotropic, p.anisotropic_rotation, eta, p.specular_tint,
                                 multiscatter, cos_no);
        vec3 alb = dielectric_layer_albedo(kg, l, cos_no, multiscatter);
        c = closure_push(c, l, alb);
        weight = v3_mul(weight, v3_splat(1.0f - ksaturate(v3_max_comp(alb))));
    }

    // Subsurface (Cycles: base color x Subsurface Weight, radius x scale, the surface's roughness and IOR for the entry,
    // the Subsurface IOR for Skin), then diffuse (Lambert, or energy-preserving Oren-Nayar with Diffuse Roughness).
    float sss = ksaturate(p.subsurface_weight);
    if (sss > CLOSURE_WEIGHT_CUTOFF) {
        float sss_ior = ior; // the IOR adjusted by the level, not flipped on back faces (Cycles' eta)
        if (p.specular_ior_level != 0.5f) {
            sss_ior = ior_from_F0(F0_from_ior(ior) * 2.0f * fmaxf(p.specular_ior_level, 0.0f));
            if (ior < 1.0f) sss_ior = 1.0f / sss_ior;
        }
        c = closure_add_subsurface(kg, c, v3_scale(weight, sss), base, v3_scale(p.subsurface_radius, p.subsurface_scale),
                                   p.subsurface_method == SSS_RANDOM_WALK_SKIN ? p.subsurface_ior : sss_ior, ksqr(roughness),
                                   p.subsurface_anisotropy, p.subsurface_method, N);
        weight = v3_scale(weight, 1.0f - sss);
    }
    c = closure_add_diffuse(kg, c, weight, base, p.diffuse_roughness, N);
    return c;
}

// --- Layer Shader (MaterialX's layer, OpenPBR's vertical layering): a top shader over a bottom one ---------------------
// The bottom gets what the top lets through, per channel, over the layer's weight w (the top was made with wt = w x
// coverage): outside the coverage, everything (1 - wt / w); inside, a top of only dielectric reflections (GGX with the
// dielectric Fresnel, F = 1 or a thin film) and sheen lets through what its lobes do not reflect (albedo scaling: energy
// conserving, white furnace <= 1), and a top with any other lobe (diffuse, metal, glass, toon, hair) is opaque; what the
// top passes straight (Transparent) reaches the bottom too. Lobes [a, b) are the top's, [b, c.n) the bottom's; tr_a is
// the pass-through when the top began; em_b, tr_b and alb_b the emission, pass-through and albedo guide when the bottom
// began (they are scaled too).
KFN vec3 lobe_layer_reflectance(KG_ARG, Lobe l, vec3 wo) {
    float cos_no = fmaxf(v3_dot(l.N, wo), 1e-4f);
    if (l.type == LOBE_SHEEN) return v3_splat(sheen_albedo(kg, l.alpha_x, cos_no));
    if (l.type != LOBE_GGX || l.fresnel == FRESNEL_F82 || l.fresnel == FRESNEL_CONDUCTOR) return v3_one();
    if (l.fresnel == FRESNEL_SCHLICK_IOR) return dielectric_layer_albedo(kg, l, cos_no, false);
    float E = ggx_E(kg, l, cos_no);
    return l.fresnel == FRESNEL_THIN_FILM ? v3_scale(l.f0, E) : v3_splat(E);
}

KFN Closure closure_layer_apply(KG_ARG, Closure c, ShadingData sd, int a, int b, float w, float wt, vec3 tr_a, vec3 em_b,
                                vec3 tr_b, vec3 alb_b) {
    if (!(w > CLOSURE_WEIGHT_CUTOFF)) return c;
    vec3 blocked = v3_zero();
    bool opaque = false;
    for (int i = a; i < KMAX_LOBES; i++) {
        if (i >= b || i >= c.n) break;
        Lobe l = CLOSURE_LOBE(c, i);
        bool diel = l.type == LOBE_SHEEN || (l.type == LOBE_GGX && l.fresnel != FRESNEL_F82 && l.fresnel != FRESNEL_CONDUCTOR);
        opaque = opaque || !diel;
        if (diel) blocked = v3_add(blocked, v3_mul(v3_abs(l.weight), lobe_layer_reflectance(kg, l, sd.wo)));
    }
    if (opaque) blocked = v3_splat(wt);
    blocked = v3_sub(blocked, v3_clamp_min(v3_sub(tr_b, tr_a), 0.0f)); // the top's straight pass-through
    vec3 T = v3_saturate(v3_sub(v3_one(), v3_scale(blocked, 1.0f / w)));
    float tav = v3_avg(T);
    for (int i = b; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        float sw = CLOSURE_LOBE(c, i).sample_weight;
        CLOSURE_LOBE(c, i).weight = v3_mul(CLOSURE_LOBE(c, i).weight, T);
        CLOSURE_LOBE(c, i).sample_weight = sw * tav;
        c.sum_sample_weight -= sw * (1.0f - tav);
    }
    c.emission = v3_add(em_b, v3_mul(v3_sub(c.emission, em_b), T));
    c.transparent = v3_add(tr_b, v3_mul(v3_sub(c.transparent, tr_b), T));
    c.albedo = v3_add(alb_b, v3_mul(v3_sub(c.albedo, alb_b), T));
    return c;
}

// --- Closure evaluation and sampling ------------------------------------------------------

KFN Frame lobe_frame(Lobe l) {
    if ((l.type == LOBE_GGX || l.type == LOBE_GLASS) && l.alpha_x != l.alpha_y) return frame_from_normal_tangent(l.N, l.T);
    return frame_from_normal(l.N);
}

// Sum of all lobes for direction wi, and the pdf closure_sample would have for it.
// As in Cycles (in scenes with smooth faces, kd_smooth), a direction is reflected or transmitted by the side of the
// smooth shading normal sd.N, not of the flat triangle: light reaching a smooth face from below its triangle near the
// terminator still shades it (the faces would go black in steps otherwise); a bump-mapped lobe also needs wi on the
// same side of its normal (Cycles' bump_shadowing_term).
KFN BsdfEval closure_eval(KG_ARG, Closure c, ShadingData sd, vec3 wi) {
    BsdfEval r;
    r.f = v3_zero();
    r.pdf = 0.0f;
    bool geom_reflect = v3_dot(wi, kd_smooth(kg) ? sd.N : sd.Ng) > 0.0f; // flat scenes: the same
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        Lobe l = CLOSURE_LOBE(c, i);
        // a BSSRDF gives no light where it enters (Cycles: it counts in the pdf's sum only); it's the random walk's
        if (KERNEL_FEATURE_SSS != 0 && l.type == LOBE_SUBSURFACE && !c.sss_diffuse) continue;
        if (KERNEL_FEATURE_HAIR != 0 && lobe_is_hair(l)) { // around the fiber, both sides
            BsdfEval h = hair_lobe_eval(kg, l, sd, wi);
            r.f = v3_add(r.f, v3_mul(l.weight, h.f));
            r.pdf += l.sample_weight * h.pdf;
            continue;
        }
        Frame fr = lobe_frame(l);
        BsdfEval e = lobe_eval_local(kg, l, frame_to_local(fr, sd.wo), frame_to_local(fr, wi), geom_reflect);
        r.f = v3_add(r.f, v3_mul(l.weight, e.f));
        r.pdf += l.sample_weight * e.pdf;
    }
    if (c.sum_sample_weight > 0.0f) r.pdf /= c.sum_sample_weight;
    return r;
}

// Picks a lobe (or the transparent pass-through) by sample weight and samples it. Non-singular
// samples are weighted with every lobe's contribution (one-sample MIS over the lobes).
KFN BsdfSample closure_sample(KG_ARG, Closure c, ShadingData sd, float u_lobe, float2 u, float u_extra) {
    BsdfSample s;
    s.wi = sd.wo;
    s.weight = v3_zero();
    s.pdf = 0.0f;
    s.label = LABEL_NONE;
    s.lobe = -1;
    if (!(c.sum_sample_weight > 0.0f)) return s;
    float x = u_lobe * c.sum_sample_weight;
    if (x < c.transparent_sample_weight) {
        s.wi = v3_neg(sd.wo);
        s.weight = v3_scale(c.transparent, c.sum_sample_weight / c.transparent_sample_weight);
        s.label = LABEL_TRANSMIT | LABEL_TRANSPARENT;
        return s;
    }
    x -= c.transparent_sample_weight;
    int pick = -1;
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n || pick >= 0) break;
        if (x < CLOSURE_LOBE(c, i).sample_weight || i == c.n - 1) pick = i;
        else x -= CLOSURE_LOBE(c, i).sample_weight;
    }
    if (pick < 0) return s;
    Lobe l = CLOSURE_LOBE(c, pick);
    if (KERNEL_FEATURE_SSS != 0 && l.type == LOBE_SUBSURFACE && !c.sss_diffuse) {
        // the path goes under the surface (kernel_subsurface.h samples the entry and walks): Cycles' subsurface_bounce
        // weight, the lobe's over its share of the picks
        s.weight = v3_scale(l.weight, c.sum_sample_weight / l.sample_weight);
        s.label = LABEL_SUBSURFACE;
        s.lobe = pick;
        return s;
    }
    if (KERNEL_FEATURE_HAIR != 0 && lobe_is_hair(l)) {
        HairSample hs = hair_lobe_sample(kg, l, sd, u, u_extra);
        if (!hs.ok) return s;
        s.wi = hs.wi;
        s.label = hs.label;
        s.lobe = pick;
        if (l.type == LOBE_HAIR_HUANG) { // stochastic evaluation: its own estimate, pdf 1 for MIS (as Cycles)
            s.weight = v3_scale(v3_mul(l.weight, hs.weight), c.sum_sample_weight / l.sample_weight);
            s.pdf = l.sample_weight / c.sum_sample_weight;
            return s;
        }
        BsdfEval he = closure_eval(kg, c, sd, s.wi);
        if (!(he.pdf > 0.0f)) {
            s.label = LABEL_NONE;
            return s;
        }
        s.weight = v3_scale(he.f, 1.0f / he.pdf);
        s.pdf = he.pdf;
        return s;
    }
    Frame fr = lobe_frame(l);
    LobeSample ls = lobe_sample_local(kg, l, frame_to_local(fr, sd.wo), u, u_extra);
    if (!ls.ok) return s;
    vec3 wi = frame_to_world(fr, ls.wi);
    bool geom_reflect = v3_dot(wi, sd.Ng) > 0.0f;
    if (geom_reflect != ((ls.label & LABEL_REFLECT) != 0)) return s; // shading normal went past the surface
    s.wi = wi;
    s.label = ls.label;
    s.lobe = pick;
    if ((ls.label & LABEL_SINGULAR) != 0) {
        s.weight = v3_scale(v3_mul(l.weight, ls.weight), c.sum_sample_weight / l.sample_weight);
        s.pdf = 0.0f;
        return s;
    }
    BsdfEval e = closure_eval(kg, c, sd, wi);
    if (!(e.pdf > 0.0f)) {
        s.label = LABEL_NONE;
        return s;
    }
    s.weight = v3_scale(e.f, 1.0f / e.pdf);
    s.pdf = e.pdf;
    return s;
}

// True when every lobe only reflects (the light tree then skips the lights behind the surface).
KFN bool closure_reflect_only(Closure c) {
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        int t = CLOSURE_LOBE(c, i).type;
        if (t != LOBE_DIFFUSE && t != LOBE_SHEEN && t != LOBE_GGX) return false;
    }
    return true;
}

// True when NEE can contribute (some lobe is not singular).
KFN bool closure_has_nonsingular(Closure c) {
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        if (!lobe_is_singular(CLOSURE_LOBE(c, i))) return true;
    }
    return false;
}

#endif
