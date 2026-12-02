// BSDF lobes: evaluation and importance sampling in the lobe's local frame (z = normal).
// Conventions follow Cycles: wo points to the viewer, wi to the light; "f" values below are
// BSDF * |cos(wi)|; refraction uses the symmetric form (no 1/eta^2 radiance scaling), so a
// VNDF-sampled refraction has weight G2/G1 exactly like a reflection.
#ifndef KERNEL_BSDF_H
#define KERNEL_BSDF_H

#include "kernel_globals.h"

#define CLOSURE_WEIGHT_CUTOFF 1e-5f
#define ALPHA_SINGULAR 1e-7f // alpha_x * alpha_y at or below this is a perfect mirror / smooth glass

// --- Fresnel --------------------------------------------------------------------------

// Unpolarized dielectric Fresnel. eta = n_transmitted / n_incident, cosi = cosine on the incident side.
KFN float fresnel_dielectric(float cosi, float eta) {
    float c = fabsf(cosi);
    float g = eta * eta - 1.0f + c * c;
    if (g <= 0.0f) return 1.0f; // total internal reflection
    g = sqrtf(g);
    float a = (g - c) / (g + c);
    float b = (c * (g + c) - 1.0f) / (c * (g - c) + 1.0f);
    return 0.5f * a * a * (1.0f + b * b);
}

KFN float F0_from_ior(float eta) { return ksqr((eta - 1.0f) / (eta + 1.0f)); }
KFN float ior_from_F0(float f0) {
    float s = sqrtf(clampf(f0, 0.0f, 0.9999f));
    return (1.0f + s) / (1.0f - s);
}
// Table coordinate for an IOR (same for eta and 1 / eta).
KFN float ior_to_z(float eta) { return sqrtf(fabsf((eta - 1.0f) / (eta + 1.0f))); }

// F82-tint conductor model (Hoffman; Cycles' metallic Fresnel). b from f0 and the tint at 82 degrees.
KFN vec3 f82_tint_b(vec3 f0, vec3 f82) {
    float f = 6.0f / 7.0f;
    float f5 = ksqr(ksqr(f)) * f;
    vec3 schlick = v3_mix(f0, v3_one(), f5);
    return v3_mul(v3_scale(schlick, 7.0f / (f5 * f)), v3_sub(v3_one(), f82));
}
KFN vec3 fresnel_f82(vec3 f0, vec3 b, float cosi) {
    float s = ksaturate(1.0f - cosi);
    float s5 = ksqr(ksqr(s)) * s;
    vec3 schlick = v3_mix(f0, v3_one(), s5);
    return v3_saturate(v3_sub(schlick, v3_scale(b, cosi * s5 * s)));
}

// Physical conductor (the Metallic BSDF's Physical Conductor): the unpolarized Fresnel of a complex IOR n + ik, per
// channel (Cycles' fresnel_conductor).
KFN float fresnel_conductor_1(float cosi, float eta, float k) {
    float c2 = cosi * cosi, s2 = 1.0f - c2;
    float eta2 = eta * eta, k2 = k * k;
    float t0 = eta2 - k2 - s2;
    float a2b2 = sqrtf(fmaxf(t0 * t0 + 4.0f * eta2 * k2, 0.0f));
    float t1 = a2b2 + c2;
    float a = sqrtf(fmaxf(0.5f * (a2b2 + t0), 0.0f));
    float t2 = 2.0f * cosi * a;
    float rs = (t1 - t2) / fmaxf(t1 + t2, 1e-12f);
    float t3 = c2 * a2b2 + s2 * s2;
    float t4 = t2 * s2;
    float rp = rs * (t3 - t4) / fmaxf(t3 + t4, 1e-12f);
    return ksaturate(0.5f * (rp + rs));
}
KFN vec3 fresnel_conductor(float cosi, vec3 eta, vec3 k) {
    float c = ksaturate(fabsf(cosi));
    return v3(fresnel_conductor_1(c, eta.x, k.x), fresnel_conductor_1(c, eta.y, k.y), fresnel_conductor_1(c, eta.z, k.z));
}

// Dielectric-shaped curve between f0 and f90 (Cycles' generalized Schlick with negative exponent).
KFN vec3 fresnel_schlick_ior(vec3 f0, vec3 f90, float eta, float cosi) {
    float real_f0 = F0_from_ior(eta);
    float s = ksaturate(kinverse_lerp(real_f0, 1.0f, fresnel_dielectric(cosi, eta)));
    return v3_mix(f0, f90, s);
}

// --- Thin film interference (A4) ------------------------------------------------------------------------------------
// The reflectance of a thin film between two dielectrics (Airy), as its Fourier series over the phase (the terms decay
// with r12 r23), each term integrated over the visible spectrum in closed form: the color matching functions as
// Gaussians, whose Fourier transform is a Gaussian again (Belcour & Barla 2017, "A Practical Extension to Microfacet
// Theory for the Modeling of Varying Iridescence"). RGB is linear Rec.709 with a flat spectrum as white.

// The spectrum cos(2 pi opd / lambda) seen as RGB (opd in micrometers; 0: white).
KFN vec3 thin_film_cos_rgb(float opd) {
    float q = opd * opd;
    float x = 0.846590f * cosf(10.562035f * opd) * expf(-0.170855f * q) + 0.153868f * cosf(14.073707f * opd) * expf(-0.178766f * q);
    float y = 1.000222f * cosf(11.280203f * opd) * expf(-0.367331f * q);
    float z = 1.001122f * cosf(13.875786f * opd) * expf(-0.261035f * q);
    return v3(2.689655f * x - 1.275862f * y - 0.413793f * z, -1.022108f * x + 1.978287f * y + 0.043822f * z,
              0.061224f * x - 0.224490f * y + 1.163265f * z);
}

// One polarization: the amplitude coefficients of the two interfaces (signed) and the optical path difference.
KFN vec3 thin_film_polarized(float r12, float r23, float opd) {
    float a = r12 * r23, den = 1.0f - a * a;
    if (den < 1e-6f) return v3_one();
    float base = (1.0f - r12 * r12) * (1.0f - r23 * r23) / den;
    vec3 R = v3_splat(1.0f - base);
    float cm = -base;
    for (int m = 1; m <= 3; m++) {
        cm *= -a;
        R = v3_add(R, v3_scale(thin_film_cos_rgb(opd * KFLOAT(m)), 2.0f * cm));
    }
    return R;
}

// Unpolarized reflectance of a film of `thickness` nm; eta_film and eta_base are the IORs of the film and of what is
// under it over the IOR of the incident side (as Cycles: on a back face both are divided by the material's IOR).
KFN vec3 fresnel_thin_film(float cosi, float eta_film, float eta_base, float thickness) {
    float c1 = fabsf(cosi), s1 = 1.0f - c1 * c1;
    float s2 = s1 / (eta_film * eta_film);
    if (s2 >= 1.0f) return v3_one(); // total internal reflection at the film
    float c2 = sqrtf(1.0f - s2);
    float s3 = s1 / (eta_base * eta_base);
    float rs12 = (c1 - eta_film * c2) / (c1 + eta_film * c2), rp12 = (eta_film * c1 - c2) / (eta_film * c1 + c2);
    float rs23 = 1.0f, rp23 = 1.0f; // total internal reflection under the film
    if (s3 < 1.0f) {
        float c3 = sqrtf(1.0f - s3);
        rs23 = (eta_film * c2 - eta_base * c3) / (eta_film * c2 + eta_base * c3);
        rp23 = (eta_base * c2 - eta_film * c3) / (eta_base * c2 + eta_film * c3);
    }
    float opd = 2.0f * eta_film * thickness * c2 * 1e-3f;
    return v3_saturate(v3_scale(v3_add(thin_film_polarized(rs12, rs23, opd), thin_film_polarized(rp12, rp23, opd)), 0.5f));
}

KFN vec3 lobe_fresnel(Lobe l, float cosi) {
    if (l.fresnel == FRESNEL_THIN_FILM) return l.f0;
    if (l.fresnel == FRESNEL_F82) return fresnel_f82(l.f0, l.f90, cosi);
    if (l.fresnel == FRESNEL_SCHLICK_IOR) return fresnel_schlick_ior(l.f0, l.f90, l.eta, cosi);
    if (KERNEL_FEATURE_HAIR != 0 && l.fresnel == FRESNEL_CONDUCTOR) return fresnel_conductor(cosi, l.f0, l.f90);
    return v3_one();
}

// --- GGX microfacet distribution -----------------------------------------------------

KFN float ggx_D(vec3 m, float ax, float ay) {
    float t = ksqr(m.x / ax) + ksqr(m.y / ay) + ksqr(m.z);
    return 1.0f / (K_PI * ax * ay * t * t);
}

KFN float ggx_lambda(vec3 w, float ax, float ay) {
    float z2 = w.z * w.z;
    if (z2 <= 0.0f) return 1e10f;
    float a2 = (ksqr(w.x * ax) + ksqr(w.y * ay)) / z2;
    return 0.5f * (-1.0f + sqrtf(1.0f + a2));
}

KFN float ggx_G1(vec3 w, float ax, float ay) { return 1.0f / (1.0f + ggx_lambda(w, ax, ay)); }
KFN float ggx_G2(vec3 wo, vec3 wi, float ax, float ay) {
    return 1.0f / (1.0f + ggx_lambda(wo, ax, ay) + ggx_lambda(wi, ax, ay));
}

// Visible normal sampling (Heitz 2018). wo in the upper hemisphere.
KFN vec3 ggx_sample_vndf(vec3 wo, float ax, float ay, float u1, float u2) {
    vec3 vh = v3_norm(v3(ax * wo.x, ay * wo.y, wo.z));
    float lensq = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = lensq > 1e-12f ? v3_scale(v3(-vh.y, vh.x, 0.0f), 1.0f / sqrtf(lensq)) : v3(1.0f, 0.0f, 0.0f);
    vec3 t2 = v3_cross(vh, t1);
    float r = sqrtf(u1), phi = K_2PI * u2;
    float p1 = r * cosf(phi), p2 = r * sinf(phi);
    float s = 0.5f * (1.0f + vh.z);
    p2 = (1.0f - s) * ksafe_sqrt(1.0f - p1 * p1) + s * p2;
    vec3 nh = v3_add(v3_add(v3_scale(t1, p1), v3_scale(t2, p2)), v3_scale(vh, ksafe_sqrt(1.0f - p1 * p1 - p2 * p2)));
    return v3_norm(v3(ax * nh.x, ay * nh.y, fmaxf(nh.z, 1e-6f)));
}

// Refracted direction through microfacet m (both unit, wo.m > 0); eta = n_t / n_i.
// Returns zero on total internal reflection.
KFN vec3 refract_dir(vec3 wo, vec3 m, float eta) {
    float c = v3_dot(wo, m);
    float s2 = (1.0f - c * c) / (eta * eta);
    if (s2 >= 1.0f) return v3_zero();
    float ct = sqrtf(1.0f - s2);
    return v3_norm(v3_add(v3_scale(wo, -1.0f / eta), v3_scale(m, c / eta - ct)));
}

// Single-scattering GGX reflection with F = 1, in the local frame (used by the table builder too).
KFN float ggx_reflect_f(vec3 wo, vec3 wi, float ax, float ay) {
    if (wo.z <= 0.0f || wi.z <= 0.0f) return 0.0f;
    vec3 m = v3_norm(v3_add(wo, wi));
    return ggx_D(m, ax, ay) * ggx_G2(wo, wi, ax, ay) / (4.0f * wo.z);
}

// --- Sampling helpers --------------------------------------------------------------

KFN float2 sample_concentric_disk(float2 u) {
    float a = 2.0f * u.x - 1.0f, b = 2.0f * u.y - 1.0f;
    if (a == 0.0f && b == 0.0f) return make_float2(0.0f, 0.0f);
    float r, phi;
    if (a * a > b * b) {
        r = a;
        phi = (K_PI * 0.25f) * (b / a);
    } else {
        r = b;
        phi = K_PI * 0.5f - (K_PI * 0.25f) * (a / b);
    }
    return make_float2(r * cosf(phi), r * sinf(phi));
}

KFN vec3 sample_cos_hemisphere(float2 u) {
    float2 d = sample_concentric_disk(u);
    return v3(d.x, d.y, ksafe_sqrt(1.0f - d.x * d.x - d.y * d.y));
}

KFN vec3 sample_uniform_hemisphere(float2 u) {
    float z = u.x, r = ksafe_sqrt(1.0f - z * z), phi = K_2PI * u.y;
    return v3(r * cosf(phi), r * sinf(phi), z);
}

KFN vec3 sample_uniform_sphere(float2 u) {
    float z = 1.0f - 2.0f * u.x, r = ksafe_sqrt(1.0f - z * z), phi = K_2PI * u.y;
    return v3(r * cosf(phi), r * sinf(phi), z);
}

// Direction in the cone around +z with 1 - cos(half angle) = one_minus_cos (uniform in solid angle).
KFN vec3 sample_uniform_cone(float one_minus_cos, float2 u) {
    float a = one_minus_cos * u.x, z = 1.0f - a;
    float r = ksafe_sqrt(a * (2.0f - a)), phi = K_2PI * u.y; // 1 - z^2 without cancellation (small suns)
    return v3(r * cosf(phi), r * sinf(phi), z);
}

// --- Diffuse: Lambert, and energy-preserving Oren-Nayar (Fujii + EON multiple scattering) ---

#define ON_C1 0.287793409f // 1/2 - 2/(3 pi)

// Single-scattering FON with albedo 1, BSDF * cos.
KFN float diffuse_fon(vec3 wo, vec3 wi, float sigma) {
    if (wo.z <= 0.0f || wi.z <= 0.0f) return 0.0f;
    float a = 1.0f / (1.0f + ON_C1 * sigma), b = sigma * a;
    float s = v3_dot(wo, wi) - wo.z * wi.z;
    float t = s > 0.0f ? fmaxf(wo.z, wi.z) : 1.0f;
    return K_1_PI * (a + b * s / t) * wi.z;
}

KFN vec3 diffuse_eval(KG_ARG, vec3 rho, float sigma, vec3 wo, vec3 wi) {
    if (wo.z <= 0.0f || wi.z <= 0.0f) return v3_zero();
    if (sigma <= 0.0f) return v3_scale(rho, wi.z * K_1_PI);
    vec3 f = v3_scale(rho, diffuse_fon(wo, wi, sigma));
    float eavg = lut_1d(kg, LUT_ON_EAVG, 32, sigma);
    if (eavg < 0.99999f) { // multiple-scattering term
        float eo = lut_2d(kg, LUT_ON_E, 32, 32, sigma, wo.z), ei = lut_2d(kg, LUT_ON_E, 32, 32, sigma, wi.z);
        vec3 rho_ms = v3_div(v3_scale(v3_mul(rho, rho), eavg), v3_sub(v3_one(), v3_scale(rho, 1.0f - eavg)));
        f = v3_add(f, v3_scale(rho_ms, K_1_PI * (1.0f - eo) * (1.0f - ei) / (1.0f - eavg) * wi.z));
    }
    return f;
}

// --- Sheen: Charlie microfiber distribution (Estevez & Kulla 2017), Neubelt visibility ---

KFN float sheen_f(vec3 wo, vec3 wi, float roughness) {
    if (wo.z <= 0.0f || wi.z <= 0.0f) return 0.0f;
    float r = fmaxf(roughness * roughness, 1e-3f);
    vec3 m = v3_norm(v3_add(wo, wi));
    float sin2 = fmaxf(1.0f - m.z * m.z, 1e-7f);
    float d = (2.0f + 1.0f / r) * powf(sin2, 0.5f / r) / K_2PI;
    float vis = 1.0f / (4.0f * (wi.z + wo.z - wi.z * wo.z));
    return d * vis * wi.z;
}

// --- Toon (Cycles' bsdf_toon.h): constant inside a cone (size x 90 degrees), fading over smooth x 90 degrees -----------
// The diffuse one is centered on the normal, the glossy one on the mirror direction; both sample their cone uniformly
// (f = pdf x intensity: what reaches the cone is reflected whole). Size in alpha_x, smooth in alpha_y.
KFN float toon_intensity(float max_angle, float smth, float angle) {
    if (angle < max_angle) return 1.0f;
    if (smth != 0.0f && angle < max_angle + smth) return 1.0f - (angle - max_angle) / smth;
    return 0.0f;
}
KFN float toon_sample_angle(Lobe l) { return fminf((l.alpha_x + l.alpha_y) * (K_PI * 0.5f), K_PI * 0.5f); }
KFN float toon_cone_pdf(float sample_angle) { return 0.5f * K_1_PI / fmaxf(1.0f - cosf(sample_angle), 1e-7f); }

// The toon lobe for wi (local frame, wo.z > 0): f and pdf.
KFN BsdfEval toon_eval_local(Lobe l, vec3 wo, vec3 wi) {
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 0.0f;
    if (wi.z <= 0.0f) return e;
    float c = l.type == LOBE_TOON_DIFFUSE ? wi.z : v3_dot(v3(-wo.x, -wo.y, wo.z), wi); // the cone's axis: N or the mirror
    float ia = toon_intensity(l.alpha_x * (K_PI * 0.5f), l.alpha_y * (K_PI * 0.5f), acosf(clampf(c, 0.0f, 1.0f)));
    if (!(ia > 0.0f)) return e;
    e.pdf = toon_cone_pdf(toon_sample_angle(l));
    e.f = v3_splat(e.pdf * ia);
    return e;
}

// --- Lobe evaluation and sampling ----------------------------------------------------------

KFN bool lobe_is_singular(Lobe l) {
    return (l.type == LOBE_GGX || l.type == LOBE_GLASS) && l.alpha_x * l.alpha_y <= ALPHA_SINGULAR;
}

// Probability of choosing reflection over refraction on a glass lobe.
KFN float glass_reflect_prob(Lobe l, float F) {
    float r = F * v3_avg(l.f0), t = (1.0f - F) * v3_avg(l.tint_t);
    if (l.fresnel == FRESNEL_THIN_FILM && F < 1.0f) {
        r = v3_avg(v3_mul(l.f90, l.f0));
        t = v3_avg(v3_mul(v3_sub(v3_one(), l.f90), l.tint_t));
    }
    return r + t > 0.0f ? r / (r + t) : 1.0f;
}
// What a glass lobe reflects and lets through at a microfacet whose dielectric Fresnel is F: with a thin film, the
// film's color (at the lobe's normal, closure_add_glass_film) instead; total internal reflection stays.
KFN vec3 glass_reflect_color(Lobe l, float F) {
    return l.fresnel == FRESNEL_THIN_FILM && F < 1.0f ? v3_mul(l.f0, l.f90) : v3_scale(l.f0, F);
}
KFN vec3 glass_transmit_color(Lobe l, float F) {
    if (KERNEL_FEATURE_HAIR != 0 && l.fresnel == FRESNEL_REFRACTION) return F < 1.0f ? l.tint_t : v3_zero();
    return l.fresnel == FRESNEL_THIN_FILM && F < 1.0f ? v3_mul(l.tint_t, v3_sub(v3_one(), l.f90)) : v3_scale(l.tint_t, 1.0f - F);
}

// f (BSDF * |cos|, without lobe.weight) and the lobe's own sampling pdf for wi.
// Local frame: wo.z > 0. `geom_reflect` tells whether wi is on wo's side of the surface (of the shading normal sd.N).
KFN BsdfEval lobe_eval_local(KG_ARG, Lobe l, vec3 wo, vec3 wi, bool geom_reflect) {
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 0.0f;
    if (wo.z <= 0.0f) return e;
    if (l.type == LOBE_DIFFUSE || l.type == LOBE_SUBSURFACE) { // subsurface: as diffuse where it is not walked (alpha_x 0)
        if (!geom_reflect || wi.z <= 0.0f) return e;
        e.f = diffuse_eval(kg, l.f0, l.alpha_x, wo, wi);
        e.pdf = wi.z * K_1_PI;
    } else if (l.type == LOBE_TRANSLUCENT) {
        if (geom_reflect || wi.z >= 0.0f) return e;
        e.f = v3_splat(-wi.z * K_1_PI);
        e.pdf = -wi.z * K_1_PI;
    } else if (l.type == LOBE_SHEEN) {
        if (!geom_reflect || wi.z <= 0.0f) return e;
        e.f = v3_splat(sheen_f(wo, wi, l.alpha_x));
        e.pdf = 0.5f * K_1_PI;
    } else if (KERNEL_FEATURE_HAIR != 0 && (l.type == LOBE_TOON_DIFFUSE || l.type == LOBE_TOON_GLOSSY)) {
        if (!geom_reflect) return e;
        e = toon_eval_local(l, wo, wi);
    } else if (l.type == LOBE_GGX) {
        if (!geom_reflect || wi.z <= 0.0f || lobe_is_singular(l)) return e;
        vec3 m = v3_norm(v3_add(wo, wi));
        float d = ggx_D(m, l.alpha_x, l.alpha_y);
        float g1 = ggx_G1(wo, l.alpha_x, l.alpha_y);
        vec3 F = lobe_fresnel(l, v3_dot(wo, m));
        e.f = v3_scale(F, d * ggx_G2(wo, wi, l.alpha_x, l.alpha_y) / (4.0f * wo.z) * l.energy_scale);
        e.pdf = g1 * d / (4.0f * wo.z);
    } else if (l.type == LOBE_GLASS) {
        if (lobe_is_singular(l)) return e;
        float ax = l.alpha_x, ay = l.alpha_y;
        if (wi.z > 0.0f) {
            if (!geom_reflect) return e;
            vec3 m = v3_norm(v3_add(wo, wi));
            float F = fresnel_dielectric(v3_dot(wo, m), l.eta);
            float d = ggx_D(m, ax, ay);
            e.f = v3_scale(glass_reflect_color(l, F), d * ggx_G2(wo, wi, ax, ay) / (4.0f * wo.z) * l.energy_scale);
            e.pdf = glass_reflect_prob(l, F) * ggx_G1(wo, ax, ay) * d / (4.0f * wo.z);
        } else if (wi.z < 0.0f) {
            if (geom_reflect) return e;
            vec3 m = v3_norm(v3_add(wo, v3_scale(wi, l.eta)));
            if (m.z < 0.0f) m = v3_neg(m);
            float cwo = v3_dot(wo, m), cwi = v3_dot(wi, m);
            if (cwo <= 0.0f || cwi >= 0.0f) return e;
            float F = fresnel_dielectric(cwo, l.eta);
            float denom = cwo + l.eta * cwi;
            if (fabsf(denom) < 1e-9f) return e;
            float d = ggx_D(m, ax, ay);
            float jac = l.eta * l.eta * fabsf(cwi) / (denom * denom); // d(omega_m) / d(omega_i)
            e.f = v3_scale(glass_transmit_color(l, F), d * ggx_G2(wo, wi, ax, ay) * cwo * jac / wo.z * l.energy_scale);
            e.pdf = (1.0f - glass_reflect_prob(l, F)) * ggx_G1(wo, ax, ay) * cwo * d / wo.z * jac;
        }
    }
    return e;
}

KSTRUCT(LobeSample)
struct LobeSample {
    bool ok;
    vec3 wi;     // local frame
    vec3 weight; // f / pdf, without lobe.weight
    float pdf;   // 0 for singular
    int label;
};

KFN LobeSample lobe_sample_local(KG_ARG, Lobe l, vec3 wo, float2 u, float u_extra) {
    LobeSample s;
    s.ok = false;
    s.wi = v3(0.0f, 0.0f, 1.0f);
    s.weight = v3_zero();
    s.pdf = 0.0f;
    s.label = LABEL_NONE;
    if (wo.z <= 0.0f) return s;
    if (l.type == LOBE_DIFFUSE || l.type == LOBE_SUBSURFACE) {
        s.wi = sample_cos_hemisphere(u);
        s.pdf = s.wi.z * K_1_PI;
        if (s.pdf <= 0.0f) return s;
        s.weight = v3_scale(diffuse_eval(kg, l.f0, l.alpha_x, wo, s.wi), 1.0f / s.pdf);
        s.label = LABEL_REFLECT | LABEL_DIFFUSE;
        s.ok = true;
    } else if (l.type == LOBE_TRANSLUCENT) {
        s.wi = sample_cos_hemisphere(u);
        s.wi.z = -s.wi.z;
        s.pdf = -s.wi.z * K_1_PI;
        s.weight = v3_one();
        s.label = LABEL_TRANSMIT | LABEL_DIFFUSE;
        s.ok = s.pdf > 0.0f;
    } else if (l.type == LOBE_SHEEN) {
        s.wi = sample_uniform_hemisphere(u);
        s.pdf = 0.5f * K_1_PI;
        s.weight = v3_splat(sheen_f(wo, s.wi, l.alpha_x) / s.pdf);
        s.label = LABEL_REFLECT | LABEL_DIFFUSE;
        s.ok = true;
    } else if (KERNEL_FEATURE_HAIR != 0 && (l.type == LOBE_TOON_DIFFUSE || l.type == LOBE_TOON_GLOSSY)) {
        float sa = toon_sample_angle(l);
        if (!(sa > 0.0f)) return s;
        vec3 d = sample_uniform_cone(1.0f - cosf(sa), u);
        bool diffuse = l.type == LOBE_TOON_DIFFUSE;
        if (diffuse) {
            s.wi = d;
        } else { // the cone around the mirror direction
            Frame fr = frame_from_normal(v3(-wo.x, -wo.y, wo.z));
            s.wi = frame_to_world(fr, d);
        }
        if (s.wi.z <= 0.0f) return s;
        float ia = toon_intensity(l.alpha_x * (K_PI * 0.5f), l.alpha_y * (K_PI * 0.5f), acosf(clampf(d.z, 0.0f, 1.0f)));
        s.pdf = toon_cone_pdf(sa);
        s.weight = v3_splat(ia);
        s.label = LABEL_REFLECT | (diffuse ? LABEL_DIFFUSE : LABEL_GLOSSY);
        s.ok = ia > 0.0f;
    } else if (l.type == LOBE_GGX) {
        if (lobe_is_singular(l)) {
            s.wi = v3(-wo.x, -wo.y, wo.z);
            s.weight = v3_scale(lobe_fresnel(l, wo.z), l.energy_scale);
            s.label = LABEL_REFLECT | LABEL_SINGULAR;
            s.ok = true;
            return s;
        }
        vec3 m = ggx_sample_vndf(wo, l.alpha_x, l.alpha_y, u.x, u.y);
        s.wi = v3_reflect(wo, m);
        if (s.wi.z <= 0.0f) return s;
        float g1 = ggx_G1(wo, l.alpha_x, l.alpha_y);
        vec3 F = lobe_fresnel(l, v3_dot(wo, m));
        s.weight = v3_scale(F, ggx_G2(wo, s.wi, l.alpha_x, l.alpha_y) / g1 * l.energy_scale);
        s.pdf = g1 * ggx_D(m, l.alpha_x, l.alpha_y) / (4.0f * wo.z);
        s.label = LABEL_REFLECT | LABEL_GLOSSY;
        s.ok = true;
    } else if (l.type == LOBE_GLASS) {
        bool singular = lobe_is_singular(l);
        vec3 m = singular ? v3(0.0f, 0.0f, 1.0f) : ggx_sample_vndf(wo, l.alpha_x, l.alpha_y, u.x, u.y);
        float cwo = v3_dot(wo, m);
        float F = fresnel_dielectric(cwo, l.eta);
        float pr = glass_reflect_prob(l, F);
        bool do_reflect = u_extra < pr;
        if (do_reflect) {
            s.wi = v3_reflect(wo, m);
            if (s.wi.z <= 0.0f) return s;
            s.weight = v3_scale(glass_reflect_color(l, F), l.energy_scale / pr);
            s.label = LABEL_REFLECT;
        } else {
            s.wi = refract_dir(wo, m, l.eta);
            if (s.wi.z >= 0.0f) return s; // also total internal reflection (zero vector)
            s.weight = v3_scale(glass_transmit_color(l, F), l.energy_scale / (1.0f - pr));
            s.label = LABEL_TRANSMIT;
        }
        if (singular) {
            s.label |= LABEL_SINGULAR;
        } else {
            float ax = l.alpha_x, ay = l.alpha_y;
            float g1 = ggx_G1(wo, ax, ay);
            s.weight = v3_scale(s.weight, ggx_G2(wo, s.wi, ax, ay) / g1);
            float d = ggx_D(m, ax, ay);
            if (do_reflect) {
                s.pdf = pr * g1 * d / (4.0f * wo.z);
            } else {
                float cwi = v3_dot(s.wi, m), denom = cwo + l.eta * cwi;
                s.pdf = (1.0f - pr) * g1 * cwo * d / wo.z * l.eta * l.eta * fabsf(cwi) / (denom * denom);
            }
            s.label |= LABEL_GLOSSY;
        }
        s.ok = true;
    }
    return s;
}

#endif
