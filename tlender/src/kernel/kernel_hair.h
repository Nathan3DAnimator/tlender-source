// Hair closures (KERNEL_FEATURE_HAIR): the Principled Hair BSDF with Cycles' two models, the Hair BSDF and a stylized
// Hair Toon BSDF. They live in the closure's lobe list like the others but are evaluated and sampled in world space
// around the fiber (both sides of the ribbon, no hemisphere), by hair_lobe_eval / hair_lobe_sample.
//
//  - Chiang: "A practical and controllable hair and fur model for production path tracing" (Chiang et al. 2016), as
//    Cycles' bsdf_principled_hair_chiang.h (SPDX Apache-2.0, Blender Foundation): far field, circular fiber, R / TT /
//    TRT lobes with logistic azimuthal and d'Eon longitudinal scattering, TRRT+ residual.
//  - Huang: "A Microfacet-based Hair Scattering Model" (Huang, Hullin, Hanika 2022), as Cycles' bsdf_principled_hair_
//    huang.h (SPDX Apache-2.0): elliptical fiber, GGX microfacets on the cuticle, the R lobe integrated over the visible
//    width (Simpson) and TT / TRT by Monte Carlo + Simpson, near field when the fiber covers more than a pixel. Its
//    evaluation is stochastic and its pdf 1 (only used for MIS), like Cycles'.
//  - Hair BSDF: Cycles' bsdf_hair.h (from Open Shading Language, BSD-3): Kajiya-Kay style reflection / transmission.
//  - Hair Toon BSDF (Tlender): anime / cel hair. Banded diffuse (midpoint quantization of the cosine, which keeps the
//    Lambert albedo), two highlight bands from tangents shifted along the normal (Scheuermann's shifted Kajiya-Kay, the
//    "angel ring"), the root-to-tip color ramp and the rim glow are made by the node (kernel_svm.h).
//
// Lobe fields by model (kernel_types.h's Lobe):
//   CHIANG:  T fiber tangent X, N = Y (cross(X, wo)), f0 sigma, alpha_x v, alpha_y s, energy_scale m0 roughness,
//            eta, g h, f90.x cuticle tilt
//   HUANG:   N local X axis, T tangent (local Y), f0 sigma, alpha_x roughness, alpha_y tilt, energy_scale aspect ratio,
//            eta, g h, f90 (R, TT, TRT), tint_t (projected radius, eccentricity^2, pixel coverage)
//   REFLECT / TRANSMIT: T tangent, N normal, alpha_x roughness 1, alpha_y roughness 2, g offset
//   TOON:    N normal, T tangent, f0 base color, f90 highlight color, tint_t secondary highlight color, alpha_x /
//            alpha_y highlight shifts, eta / energy_scale highlight widths, g band softness, fresnel bands
#ifndef KERNEL_HAIR_H
#define KERNEL_HAIR_H

#include "kernel_bsdf.h"
#include "kernel_random.h"

#define HAIR_LN_2PI 1.8378770664093453f
#define HAIR_SQRT_PI_8 0.626657068657750f // sqrt(pi / 8)
#define HAIR_1_2PI 0.159154943091895f
#define HAIR_2_PI 0.636619772367581f // 2 / pi
#define HAIR_PI_2 1.5707963267949f
#define HAIR_HUANG_MAX_INTERVALS 256

KFN vec3 hair_normalize(vec3 a) {
    float l = v3_len(a);
    return l > 1e-20f ? v3_scale(a, 1.0f / l) : v3_zero();
}
KFN float hair_cos_from_sin(float s) { return ksafe_sqrt(1.0f - s * s); }
KFN float hair_safe_asin(float x) { return asinf(clampf(x, -1.0f, 1.0f)); }
KFN float hair_safe_divide(float a, float b) { return b != 0.0f ? a / b : 0.0f; }
KFN vec3 hair_to_local(vec3 p, vec3 X, vec3 Y, vec3 Z) { return v3(v3_dot(p, X), v3_dot(p, Y), v3_dot(p, Z)); }
KFN vec3 hair_to_global(vec3 p, vec3 X, vec3 Y, vec3 Z) {
    return v3_add(v3_add(v3_scale(X, p.x), v3_scale(Y, p.y)), v3_scale(Z, p.z));
}
KFN float hair_pow20(float x) {
    float x2 = x * x, x4 = x2 * x2, x8 = x4 * x4, x16 = x8 * x8;
    return x16 * x4;
}
KFN float hair_pow22(float x) { return hair_pow20(x) * x * x; }

// --- Chiang ---------------------------------------------------------------------------------------------------------

KFN float hair_delta_phi(int p, float gamma_o, float gamma_t) {
    return 2.0f * KFLOAT(p) * gamma_t - 2.0f * gamma_o + KFLOAT(p) * K_PI;
}
KFN float hair_wrap_angle(float a) { return (a + K_PI) - K_2PI * floorf((a + K_PI) / K_2PI) - K_PI; }
KFN float hair_logistic(float x, float s) {
    float v = expf(-fabsf(x) / s);
    return v / (s * ksqr(1.0f + v));
}
KFN float hair_logistic_cdf(float x, float s) {
    float arg = -x / s;
    if (arg > 88.0f) return 0.0f;
    return 1.0f / (1.0f + expf(arg));
}
// Bessel function of the first kind (Cycles' series; the factorial squares in float: exact enough up to 9!).
KFN float hair_bessel_I0(float x) {
    x = x * x;
    float val = 1.0f + 0.25f * x;
    float pow_x_2i = x * x;
    float i_fac_2 = 1.0f;
    float pow_4_i = 16.0f;
    for (int i = 2; i < 10; i++) {
        i_fac_2 *= KFLOAT(i * i);
        float newval = val + pow_x_2i / (pow_4_i * i_fac_2);
        if (val == newval) return val;
        val = newval;
        pow_x_2i *= x;
        pow_4_i *= 4.0f;
    }
    return val;
}
KFN float hair_log_bessel_I0(float x) {
    if (x > 12.0f) return x + 0.5f * (1.0f / (8.0f * x) - HAIR_LN_2PI - logf(x));
    return logf(hair_bessel_I0(x));
}
KFN float hair_trimmed_logistic(float x, float s) {
    float scaling = 1.0f - 2.0f * hair_logistic_cdf(-K_PI, s);
    return hair_safe_divide(hair_logistic(x, s), scaling);
}
KFN float hair_sample_trimmed_logistic(float u, float s) {
    float cdf_minuspi = hair_logistic_cdf(-K_PI, s);
    float x = -s * logf(1.0f / (u * (1.0f - 2.0f * cdf_minuspi) + cdf_minuspi) - 1.0f);
    return clampf(x, -K_PI, K_PI);
}
KFN float hair_azimuthal_scattering(float phi, int p, float s, float gamma_o, float gamma_t) {
    return hair_trimmed_logistic(hair_wrap_angle(phi - hair_delta_phi(p, gamma_o, gamma_t)), s);
}
KFN float hair_longitudinal_scattering(float sin_theta_i, float cos_theta_i, float sin_theta_o, float cos_theta_o, float v) {
    float inv_v = 1.0f / v;
    float cos_arg = cos_theta_i * cos_theta_o * inv_v;
    float sin_arg = sin_theta_i * sin_theta_o * inv_v;
    if (v <= 0.1f) {
        float i0 = hair_log_bessel_I0(cos_arg);
        return expf(i0 - sin_arg - inv_v + 0.6931f + logf(0.5f * inv_v));
    }
    return (expf(-sin_arg) * hair_bessel_I0(cos_arg)) / (sinhf(inv_v) * 2.0f * v);
}

// The R, TT, TRT and TRRT+ attenuations and their sampling weights (luminance, normalized).
KSTRUCT(HairAp)
struct HairAp {
    vec3 a0, a1, a2, a3;
    float e0, e1, e2, e3;
};
KFN HairAp hair_attenuation(float f, vec3 T) {
    HairAp r;
    r.a0 = v3_splat(f);
    r.e0 = f;
    vec3 col = v3_scale(T, ksqr(1.0f - f));
    r.a1 = col;
    r.e1 = v3_lum(col);
    col = v3_mul(col, v3_scale(T, f));
    r.a2 = col;
    r.e2 = v3_lum(col);
    vec3 tf = v3_scale(T, f);
    col = v3_mul(col, v3_safe_div(tf, v3_sub(v3_one(), tf)));
    r.a3 = col;
    r.e3 = v3_lum(col);
    float fac = hair_safe_divide(1.0f, r.e0 + r.e1 + r.e2 + r.e3);
    r.e0 *= fac;
    r.e1 *= fac;
    r.e2 *= fac;
    r.e3 *= fac;
    return r;
}

// sin/cos of theta_o tilted by the cuticle for each bounce (R: 2 alpha, TT: alpha, TRT: 4 alpha)
KSTRUCT(HairAngles)
struct HairAngles {
    float s0, c0, s1, c1, s2, c2;
};
KFN HairAngles hair_alpha_angles(float sin_theta_o, float cos_theta_o, float alpha) {
    float sin_1a = sinf(alpha), cos_1a = hair_cos_from_sin(sin_1a);
    float sin_2a = 2.0f * sin_1a * cos_1a, cos_2a = ksqr(cos_1a) - ksqr(sin_1a);
    float sin_4a = 2.0f * sin_2a * cos_2a, cos_4a = ksqr(cos_2a) - ksqr(sin_2a);
    HairAngles a;
    a.s0 = sin_theta_o * cos_2a - cos_theta_o * sin_2a;
    a.c0 = fabsf(cos_theta_o * cos_2a + sin_theta_o * sin_2a);
    a.s1 = sin_theta_o * cos_1a + cos_theta_o * sin_1a;
    a.c1 = fabsf(cos_theta_o * cos_1a - sin_theta_o * sin_1a);
    a.s2 = sin_theta_o * cos_4a + cos_theta_o * sin_4a;
    a.c2 = fabsf(cos_theta_o * cos_4a - sin_theta_o * sin_4a);
    return a;
}

// The geometry of one evaluation (wo: towards the viewer, Cycles' sd->wi)
KSTRUCT(ChiangGeom)
struct ChiangGeom {
    vec3 X, Y, Z;
    float sin_theta_o, cos_theta_o, phi_o, gamma_o, gamma_t;
    HairAp ap;
};
KFN ChiangGeom chiang_geom(Lobe l, vec3 wo) {
    ChiangGeom g;
    g.Y = l.N;
    g.X = l.T;
    g.Z = hair_normalize(v3_cross(g.X, g.Y));
    vec3 lo = hair_to_local(wo, g.X, g.Y, g.Z);
    g.sin_theta_o = lo.x;
    g.cos_theta_o = hair_cos_from_sin(g.sin_theta_o);
    g.phi_o = atan2f(lo.z, lo.y);
    float sin_theta_t = g.sin_theta_o / l.eta;
    float cos_theta_t = hair_cos_from_sin(sin_theta_t);
    float sin_gamma_o = l.g;
    float cos_gamma_o = hair_cos_from_sin(sin_gamma_o);
    g.gamma_o = hair_safe_asin(sin_gamma_o);
    float sin_gamma_t = sin_gamma_o * g.cos_theta_o / sqrtf(ksqr(l.eta) - ksqr(g.sin_theta_o));
    float cos_gamma_t = hair_cos_from_sin(sin_gamma_t);
    g.gamma_t = hair_safe_asin(sin_gamma_t);
    vec3 T = v3_exp(v3_scale(l.f0, -2.0f * cos_gamma_t / cos_theta_t));
    g.ap = hair_attenuation(fresnel_dielectric(g.cos_theta_o * cos_gamma_o, l.eta), T);
    return g;
}

// F (BSDF * cos) and the pdf (F's luminance with the lobe weights) for the light direction (sin, cos theta_i, phi).
KFN BsdfEval chiang_eval_angles(Lobe l, ChiangGeom g, float sin_theta_i, float cos_theta_i, float phi) {
    HairAngles a = hair_alpha_angles(g.sin_theta_o, g.cos_theta_o, l.f90.x);
    float v = l.alpha_x, s = l.alpha_y;
    float m0 = hair_longitudinal_scattering(sin_theta_i, cos_theta_i, a.s0, a.c0, l.energy_scale);
    float m1 = hair_longitudinal_scattering(sin_theta_i, cos_theta_i, a.s1, a.c1, 0.25f * v);
    float m2 = hair_longitudinal_scattering(sin_theta_i, cos_theta_i, a.s2, a.c2, 4.0f * v);
    float n0 = hair_azimuthal_scattering(phi, 0, s, g.gamma_o, g.gamma_t);
    float n1 = hair_azimuthal_scattering(phi, 1, s, g.gamma_o, g.gamma_t);
    float n2 = hair_azimuthal_scattering(phi, 2, s, g.gamma_o, g.gamma_t);
    float m3 = hair_longitudinal_scattering(sin_theta_i, cos_theta_i, g.sin_theta_o, g.cos_theta_o, 4.0f * v);
    BsdfEval e;
    e.f = v3_add(v3_add(v3_scale(g.ap.a0, m0 * n0), v3_scale(g.ap.a1, m1 * n1)),
                 v3_add(v3_scale(g.ap.a2, m2 * n2), v3_scale(g.ap.a3, m3 * HAIR_1_2PI)));
    e.pdf = g.ap.e0 * m0 * n0 + g.ap.e1 * m1 * n1 + g.ap.e2 * m2 * n2 + g.ap.e3 * m3 * HAIR_1_2PI;
    return e;
}

KFN BsdfEval chiang_eval(Lobe l, vec3 wo, vec3 wi) {
    ChiangGeom g = chiang_geom(l, wo);
    vec3 li = hair_to_local(wi, g.X, g.Y, g.Z);
    float sin_theta_i = li.x, cos_theta_i = hair_cos_from_sin(sin_theta_i);
    float phi = atan2f(li.z, li.y) - g.phi_o;
    return chiang_eval_angles(l, g, sin_theta_i, cos_theta_i, phi);
}

KSTRUCT(HairSample)
struct HairSample {
    bool ok;
    vec3 wi;     // world
    vec3 weight; // f / pdf, without lobe.weight
    float pdf;
    int label;
};

KFN HairSample chiang_sample(Lobe l, vec3 wo, vec3 rand) {
    ChiangGeom g = chiang_geom(l, wo);
    HairSample s;
    s.ok = false;
    s.wi = wo;
    s.weight = v3_zero();
    s.pdf = 0.0f;
    s.label = LABEL_NONE;
    int p = 0;
    float rz = rand.z;
    if (rz < g.ap.e0) {
        p = 0;
    } else {
        rz -= g.ap.e0;
        if (rz < g.ap.e1) {
            p = 1;
        } else {
            rz -= g.ap.e1;
            if (rz < g.ap.e2) {
                p = 2;
            } else {
                rz -= g.ap.e2;
                p = 3;
            }
        }
    }
    float ep = p == 0 ? g.ap.e0 : (p == 1 ? g.ap.e1 : (p == 2 ? g.ap.e2 : g.ap.e3));
    rz = ep > 0.0f ? rz / ep : 0.0f;
    float v = l.alpha_x;
    if (p == 1) v *= 0.25f;
    if (p >= 2) v *= 4.0f;
    HairAngles a = hair_alpha_angles(g.sin_theta_o, g.cos_theta_o, l.f90.x);
    float st = g.sin_theta_o, ct = g.cos_theta_o;
    if (p == 0) {
        st = a.s0;
        ct = a.c0;
    } else if (p == 1) {
        st = a.s1;
        ct = a.c1;
    } else if (p == 2) {
        st = a.s2;
        ct = a.c2;
    }
    rz = fmaxf(rz, 1e-5f);
    float fac = 1.0f + v * logf(rz + (1.0f - rz) * expf(-2.0f / v));
    float sin_theta_i = -fac * st + hair_cos_from_sin(fac) * cosf(K_2PI * rand.y) * ct;
    float cos_theta_i = hair_cos_from_sin(sin_theta_i);
    float phi = p < 3 ? hair_delta_phi(p, g.gamma_o, g.gamma_t) + hair_sample_trimmed_logistic(rand.x, l.alpha_y)
                      : K_2PI * rand.x;
    float phi_i = g.phi_o + phi;
    BsdfEval e = chiang_eval_angles(l, g, sin_theta_i, cos_theta_i, phi);
    if (!(e.pdf > 0.0f)) return s;
    s.wi = hair_to_global(v3(sin_theta_i, cos_theta_i * cosf(phi_i), cos_theta_i * sinf(phi_i)), g.X, g.Y, g.Z);
    s.weight = v3_scale(e.f, 1.0f / e.pdf);
    s.pdf = e.pdf;
    s.label = LABEL_GLOSSY | (p == 0 ? LABEL_REFLECT : LABEL_TRANSMIT);
    s.ok = true;
    return s;
}

KFN vec3 chiang_albedo(Lobe l, vec3 wo) {
    float cos_theta_o = hair_cos_from_sin(v3_dot(wo, l.T));
    float cos_gamma_o = hair_cos_from_sin(l.g);
    float f = fresnel_dielectric(cos_theta_o * cos_gamma_o, l.eta);
    float x = l.alpha_x;
    float scale = (((((0.245f * x) + 5.574f) * x - 10.73f) * x + 2.532f) * x - 0.215f) * x + 5.969f;
    return v3_add(v3_exp(v3_scale(v3_sqrt(v3_clamp_min(l.f0, 0.0f)), -scale)), v3_splat(f));
}

// Absorption that gives the color as the fiber's albedo at this azimuthal roughness (Cycles' Direct Coloring)
KFN vec3 hair_sigma_from_reflectance(vec3 color, float azimuthal_roughness) {
    float x = azimuthal_roughness;
    float scale = (((((0.245f * x) + 5.574f) * x - 10.73f) * x + 2.532f) * x - 0.215f) * x + 5.969f;
    vec3 s = v3(logf(fmaxf(color.x, 1e-8f)), logf(fmaxf(color.y, 1e-8f)), logf(fmaxf(color.z, 1e-8f)));
    s = v3_scale(s, 1.0f / scale);
    return v3_mul(s, s);
}

// Sets up a Chiang lobe as Cycles' svm (roughness already randomized; coat 0..1; alpha the Offset angle).
KFN Lobe hair_lobe_chiang(vec3 weight, vec3 sigma, float roughness, float radial_roughness, float coat, float offset,
                          float ior, ShadingData sd) {
    Lobe l = lobe_new(LOBE_HAIR_CHIANG, weight, sd.N);
    float v = clampf(roughness, 0.001f, 1.0f), s = clampf(radial_roughness, 0.001f, 1.0f);
    float m0 = clampf((1.0f - ksaturate(coat)) * v, 0.001f, 1.0f);
    l.alpha_x = ksqr(0.726f * v + 0.812f * ksqr(v) + 3.700f * hair_pow20(v));
    l.alpha_y = (0.265f * s + 1.194f * ksqr(s) + 5.372f * hair_pow22(s)) * HAIR_SQRT_PI_8;
    l.energy_scale = ksqr(0.726f * m0 + 0.812f * ksqr(m0) + 3.700f * hair_pow20(m0));
    vec3 X = hair_normalize(sd.dPdu);
    vec3 Y = hair_normalize(v3_cross(X, sd.wo));
    vec3 Z = hair_normalize(v3_cross(X, Y));
    l.T = X;
    l.N = Y;
    l.g = sd.kind == KPRIM_HAIR ? 1.0f - 2.0f * sd.uv.x : v3_dot(v3_cross(sd.Ng, X), Z);
    l.g = clampf(l.g, -1.0f, 1.0f);
    l.f0 = v3_clamp_min(sigma, 0.0f);
    l.eta = ior;
    l.f90 = v3(-offset, 0.0f, 0.0f);
    return l;
}

// --- Huang -----------------------------------------------------------------------------------------------------------

KFN float huang_sin_theta(vec3 w) { return w.y; }
KFN float huang_cos_theta(vec3 w) { return ksafe_sqrt(ksqr(w.x) + ksqr(w.z)); }
KFN float huang_tan_theta(vec3 w) { return huang_sin_theta(w) / huang_cos_theta(w); }
KFN float2 huang_sincos_phi(vec3 w) {
    float c = huang_cos_theta(w);
    return make_float2(w.x / c, w.z / c);
}
KFN float huang_dir_phi(vec3 w) { return atan2f(w.x, w.z); }
KFN float huang_to_phi(float gamma, float b) {
    if (b == 1.0f) return gamma;
    return atan2f(b * sinf(gamma), cosf(gamma));
}
KFN float huang_to_gamma(float phi, float b) {
    if (b == 1.0f) return phi;
    return atan2f(sinf(phi), b * cosf(phi));
}
KFN float huang_phi_to_h(float phi, float b, vec3 wi) {
    if (b == 1.0f) return -sinf(phi);
    float gam = huang_to_gamma(phi, b);
    float2 sc = huang_sincos_phi(wi);
    return -sc.y * sinf(gam) + b * sc.x * cosf(gam);
}
KFN float huang_h_to_gamma(float h_div_r, float b, vec3 wi) {
    return b == 1.0f ? -asinf(clampf(h_div_r, -1.0f, 1.0f)) : atan2f(wi.z, -b * wi.x) - acosf(clampf(-h_div_r, -1.0f, 1.0f));
}
KFN float huang_d_gamma_d_h(float2 sc_i, float gamma, float b) {
    if (b == 1.0f) return hair_safe_divide(1.0f, cosf(gamma));
    return hair_safe_divide(1.0f, sc_i.y * cosf(gamma) + b * sc_i.x * sinf(gamma));
}
KFN float2 huang_to_point(float gamma, float b) { return make_float2(sinf(gamma), b * cosf(gamma)); }
KFN vec3 huang_sphg_dir(float theta, float gamma, float b) {
    float st = sinf(theta), ct = cosf(theta), sg = sinf(gamma), cg = cosf(gamma);
    float sp, cp;
    if (b == 1.0f || fabsf(cg) < 1e-6f) {
        sp = sg;
        cp = cg;
    } else {
        float tan_phi = b * sg / cg;
        cp = (cg < 0.0f ? -1.0f : 1.0f) / sqrtf(ksqr(tan_phi) + 1.0f);
        sp = cp * tan_phi;
    }
    return v3(sp * ct, st, cp * ct);
}
KFN float huang_arc_length(float e2, float gamma) { return e2 == 0.0f ? 1.0f : sqrtf(1.0f - e2 * ksqr(sinf(gamma))); }
KFN float huang_len2(float2 a, float2 b) { return sqrtf(ksqr(a.x - b.x) + ksqr(a.y - b.y)); }

// GGX with alpha^2 (Cycles' bsdf_D / bsdf_lambda / bsdf_G)
KFN float huang_D(float alpha2, float cos_nh) {
    float c2 = fminf(ksqr(cos_nh), 1.0f);
    return alpha2 / (K_PI * ksqr(1.0f - c2 + alpha2 * c2));
}
KFN float huang_lambda(float alpha2, float cos_n) {
    return 0.5f * (sqrtf(1.0f + alpha2 * fmaxf(1.0f / ksqr(cos_n) - 1.0f, 0.0f)) - 1.0f);
}
KFN float huang_G(float alpha2, float cos_ni, float cos_no) {
    return 1.0f / (1.0f + huang_lambda(alpha2, cos_ni) + huang_lambda(alpha2, cos_no));
}
KFN float huang_Go(float alpha2, float cos_ni, float cos_no) {
    float li = huang_lambda(alpha2, cos_ni), lo = huang_lambda(alpha2, cos_no);
    return (1.0f + li) / (1.0f + li + lo);
}
KFN float huang_energy_scale(KG_ARG, float mu, float rough, float ior) {
    int off = ior < 1.0f ? LUT_GLASS_INV_E : LUT_GLASS_E;
    float z = sqrtf(fabsf((ior - 1.0f) / (ior + 1.0f)));
    return 1.0f / fmaxf(lut_3d(kg, off, 16, rough, mu, z), 1e-4f);
}
// Fresnel (unpolarized) and the cosine of the refracted angle (negative, Cycles' convention)
KFN float2 huang_fresnel(float cos_i, float eta) {
    float e2c = ksqr(eta) - (1.0f - ksqr(cos_i));
    if (e2c <= 0.0f) return make_float2(1.0f, 0.0f);
    cos_i = fabsf(cos_i);
    float cos_t = -ksafe_sqrt(e2c) / eta;
    float rs = (cos_i + eta * cos_t) / (cos_i - eta * cos_t);
    float rp = (cos_t + eta * cos_i) / (eta * cos_i - cos_t);
    return make_float2(0.5f * (rs * rs + rp * rp), cos_t);
}
KFN vec3 huang_refract(vec3 incident, vec3 normal, float cos_t, float inv_eta) {
    return v3_sub(v3_scale(normal, inv_eta * v3_dot(normal, incident) + cos_t), v3_scale(incident, inv_eta));
}
// Cycles' reflect(): the incident direction v (towards the surface) mirrored by n
KFN vec3 huang_reflect(vec3 v, vec3 n) { return v3_sub(v, v3_scale(n, 2.0f * v3_dot(n, v))); }
KFN bool huang_visible(vec3 v, vec3 m, vec3 h) { return v3_dot(v, h) > 0.0f && v3_dot(v, m) > 0.0f; }
KFN bool huang_visible2(vec3 a, vec3 b, vec3 m, vec3 h) { return huang_visible(a, m, h) && huang_visible(b, m, h); }
// LCG of Cycles (lcg_step_float)
KFN kuint huang_lcg(kuint s) { return s * 1103515245u + 12345u; }
KFN float huang_lcg_float(kuint s) { return KFLOAT(s) * (1.0f / 4294967296.0f); }
// A microfacet normal around the mesonormal wm, seen from wi
KFN vec3 huang_sample_wh(float roughness, vec3 wi, vec3 wm, float2 rnd) {
    Frame f = frame_from_normal(wm);
    vec3 l = frame_to_local(f, wi);
    vec3 h = ggx_sample_vndf(v3(l.x, l.y, fmaxf(l.z, 1e-6f)), roughness, roughness, rnd.x, rnd.y);
    return frame_to_world(f, h);
}
KFN vec3 huang_trrt(float T, float R, vec3 A) {
    float T_avg = fmaxf(1.0f - R, 1e-5f);
    vec3 trrt = v3_scale(v3_mul(v3_mul(A, A), A), T * ksqr(R) * T_avg);
    return v3_div(trrt, v3_sub(v3_one(), v3_scale(A, 1.0f - T_avg)));
}

KSTRUCT(HuangFrame)
struct HuangFrame {
    vec3 X, Y, Z, wi; // wi: the view direction in the local frame (Cycles' extra->wi)
};
KFN HuangFrame huang_frame(Lobe l, vec3 wo) {
    HuangFrame f;
    f.X = l.N;
    f.Y = l.T;
    f.Z = hair_normalize(v3_cross(f.X, f.Y));
    f.wi = hair_to_local(wo, f.X, f.Y, f.Z);
    return f;
}

// R lobe over the h interval [h0, h1] (pre-divided by the radius)
KFN vec3 huang_eval_r(KG_ARG, Lobe l, vec3 wi, vec3 wo, float h0, float h1) {
    if (l.f90.x <= 0.0f) return v3_zero();
    float b = l.energy_scale;
    vec3 wh = hair_normalize(v3_add(wi, wo));
    float roughness = l.alpha_x, roughness2 = ksqr(roughness);
    float2 sc_i = huang_sincos_phi(wi);
    float res = roughness * 0.7f;
    float h_range = h1 - h0;
    int intervals = kmini(2 * KINT(ceilf(h_range / res * 0.5f)), HAIR_HUANG_MAX_INTERVALS);
    if (intervals < 2) intervals = 2;
    res = h_range / KFLOAT(intervals);
    float integral = 0.0f;
    for (int i = 0; i <= intervals; i++) {
        float h = h0 + KFLOAT(i) * res;
        float gamma_m = huang_h_to_gamma(h, b, wi);
        vec3 wm = huang_sphg_dir(l.alpha_y, gamma_m, b);
        if (huang_visible2(wi, wo, v3(wm.x, 0.0f, wm.z), wh)) {
            float jac = huang_d_gamma_d_h(sc_i, gamma_m, b);
            float w = (i == 0 || i == intervals ? 0.5f : KFLOAT(i % 2 + 1)) * jac;
            float cos_mi = v3_dot(wm, wi);
            float G = huang_G(roughness2, cos_mi, v3_dot(wm, wo));
            integral += w * huang_D(roughness2, v3_dot(wm, wh)) * G * huang_arc_length(l.tint_t.y, gamma_m) *
                        huang_energy_scale(kg, cos_mi, sqrtf(roughness), l.eta);
        }
    }
    integral *= 2.0f / 3.0f * res;
    float F = fresnel_dielectric(v3_dot(wi, wh), l.eta);
    return v3_splat(l.f90.x * 0.25f * F * integral);
}

// TT, TRT (Monte Carlo + Simpson) and TRRT+ (Simpson) over the h interval
KFN vec3 huang_eval_residual(KG_ARG, Lobe l, vec3 wi, vec3 wo, float h0, float h1, kuint rng) {
    if (l.f90.y <= 0.0f && l.f90.z <= 0.0f) return v3_zero();
    float b = l.energy_scale;
    vec3 mu_a = l.f0;
    float eta = l.eta, inv_eta = 1.0f / eta;
    float roughness = l.alpha_x, roughness2 = ksqr(roughness), sqrt_r = sqrtf(roughness);
    float2 sc_i = huang_sincos_phi(wi);
    float res = roughness * 0.8f;
    float h_range = h1 - h0;
    int intervals = kmini(2 * KINT(ceilf(h_range / res * 0.5f)), HAIR_HUANG_MAX_INTERVALS);
    if (intervals < 2) intervals = 2;
    res = h_range / KFLOAT(intervals);
    vec3 S_tt = v3_zero(), S_trt = v3_zero(), S_trrt = v3_zero();
    for (int i = 0; i <= intervals; i++) {
        float h = h0 + KFLOAT(i) * res;
        float gamma_mi = huang_h_to_gamma(h, b, wi);
        vec3 wmi = huang_sphg_dir(l.alpha_y, gamma_mi, b);
        vec3 wmi_ = huang_sphg_dir(0.0f, gamma_mi, b);
        rng = huang_lcg(rng);
        float r1 = huang_lcg_float(rng);
        rng = huang_lcg(rng);
        float r2 = huang_lcg_float(rng);
        vec3 wh1 = huang_sample_wh(roughness, wi, wmi, make_float2(r1, r2));
        float cos_hi1 = v3_dot(wi, wh1);
        if (!(cos_hi1 > 0.0f)) continue;
        float cos_mi1 = v3_dot(wi, wmi);
        float2 fr1 = huang_fresnel(cos_hi1, eta);
        float T1 = 1.0f - fr1.x;
        float scale1 = huang_energy_scale(kg, cos_mi1, sqrt_r, eta);
        vec3 wt = huang_refract(wi, wh1, fr1.y, inv_eta);
        float phi_t = huang_dir_phi(wt);
        float gamma_mt = 2.0f * huang_to_phi(phi_t, b) - gamma_mi;
        vec3 wmt = huang_sphg_dir(-l.alpha_y, gamma_mt, b);
        vec3 wmt_ = huang_sphg_dir(0.0f, gamma_mt, b);
        float cos_mo1 = v3_dot(v3_neg(wt), wmi);
        float cos_mi2 = v3_dot(v3_neg(wt), wmt);
        float G1o = huang_Go(roughness2, cos_mi1, cos_mo1);
        if (!huang_visible2(wi, v3_neg(wt), wmi, wh1) || !huang_visible2(wi, v3_neg(wt), wmi_, wh1)) continue;
        float jac = huang_d_gamma_d_h(sc_i, gamma_mi, b);
        float w = (i == 0 || i == intervals ? 0.5f : KFLOAT(i % 2 + 1)) * jac;
        float path = b == 1.0f ? 2.0f * cosf(gamma_mi - phi_t)
                               : -huang_len2(huang_to_point(gamma_mi, b), huang_to_point(gamma_mt + K_PI, b));
        vec3 A_t = v3_exp(v3_scale(mu_a, path / huang_cos_theta(wt)));
        float scale2 = huang_energy_scale(kg, cos_mi2, sqrt_r, inv_eta);
        // TT
        if (l.f90.y > 0.0f && v3_dot(wo, wt) >= inv_eta - 1e-5f) {
            vec3 wh2 = v3_add(v3_neg(wt), v3_scale(wo, inv_eta));
            float rcp = 1.0f / v3_len(wh2);
            wh2 = v3_scale(wh2, rcp);
            float cos_mh2 = v3_dot(wmt, wh2);
            if (cos_mh2 >= 0.0f) {
                float cos_hi2 = v3_dot(v3_neg(wt), wh2), cos_ho2 = v3_dot(v3_neg(wo), wh2), cos_mo2 = v3_dot(v3_neg(wo), wmt);
                float T2 = (1.0f - fresnel_dielectric(cos_hi2, inv_eta)) * scale2;
                float D2 = huang_D(roughness2, cos_mh2);
                float G2 = huang_G(roughness2, cos_mi2, cos_mo2);
                vec3 r = v3_scale(A_t, w * T1 * scale1 * T2 * D2 * G1o * G2 / cos_mo1 * cos_mi1 * cos_hi2 * cos_ho2 * ksqr(rcp));
                if (v3_is_finite(r)) S_tt = v3_add(S_tt, v3_scale(r, l.f90.y * huang_arc_length(l.tint_t.y, gamma_mt)));
            }
        }
        // TRT and beyond
        if (l.f90.z > 0.0f) {
            rng = huang_lcg(rng);
            float r3 = huang_lcg_float(rng);
            rng = huang_lcg(rng);
            float r4 = huang_lcg_float(rng);
            vec3 wh2 = huang_sample_wh(roughness, v3_neg(wt), wmt, make_float2(r3, r4));
            float cos_hi2 = v3_dot(v3_neg(wt), wh2);
            if (!(cos_hi2 > 0.0f)) continue;
            float R2 = fresnel_dielectric(cos_hi2, inv_eta);
            vec3 wtr = v3_neg(huang_reflect(wt, wh2));
            if (v3_dot(v3_neg(wtr), wo) < inv_eta - 1e-5f) {
                S_trrt = v3_add(S_trrt, v3_scale(huang_trrt(T1, R2, A_t), w));
                continue;
            }
            if (!huang_visible2(v3_neg(wt), v3_neg(wtr), wmt, wh2) || !huang_visible2(v3_neg(wt), v3_neg(wtr), wmt_, wh2))
                continue;
            float phi_tr = huang_dir_phi(wtr);
            float gamma_mtr = gamma_mi - 2.0f * (huang_to_phi(phi_t, b) - huang_to_phi(phi_tr, b)) + K_PI;
            vec3 wmtr = huang_sphg_dir(-l.alpha_y, gamma_mtr, b);
            vec3 wmtr_ = huang_sphg_dir(0.0f, gamma_mtr, b);
            vec3 wh3 = v3_add(wtr, v3_scale(wo, inv_eta));
            float rcp3 = 1.0f / v3_len(wh3);
            wh3 = v3_scale(wh3, rcp3);
            float cos_mh3 = v3_dot(wmtr, wh3);
            if (cos_mh3 < 0.0f || !huang_visible2(wtr, v3_neg(wo), wmtr, wh3) || !huang_visible2(wtr, v3_neg(wo), wmtr_, wh3)) {
                S_trrt = v3_add(S_trrt, v3_scale(huang_trrt(T1, R2, A_t), w));
                continue;
            }
            float cos_hi3 = v3_dot(wh3, wtr), cos_ho3 = v3_dot(wh3, v3_neg(wo)), cos_mi3 = v3_dot(wmtr, wtr);
            float T3 = (1.0f - fresnel_dielectric(cos_hi3, inv_eta)) * huang_energy_scale(kg, cos_mi3, sqrt_r, inv_eta);
            float D3 = huang_D(roughness2, cos_mh3);
            float path2 = b == 1.0f ? 2.0f * fabsf(cosf(phi_tr - gamma_mt))
                                    : huang_len2(huang_to_point(gamma_mtr, b), huang_to_point(gamma_mt, b));
            vec3 A_tr = v3_exp(v3_scale(mu_a, -path2 / huang_cos_theta(wtr)));
            float cos_mo2 = v3_dot(wmt, v3_neg(wtr));
            float G2o = huang_Go(roughness2, cos_mi2, cos_mo2);
            float G3 = huang_G(roughness2, cos_mi3, v3_dot(wmtr, v3_neg(wo)));
            vec3 r = v3_scale(v3_mul(A_t, A_tr), w * T1 * scale1 * R2 * scale2 * T3 * D3 * G1o * G2o * G3 /
                                                   (cos_mo1 * cos_mo2) * cos_mi1 * cos_mi2 * cos_hi3 * cos_ho3 * ksqr(rcp3));
            if (v3_is_finite(r)) S_trt = v3_add(S_trt, v3_scale(r, l.f90.z * huang_arc_length(l.tint_t.y, gamma_mtr)));
            S_trrt = v3_add(S_trrt, v3_scale(huang_trrt(T1, R2, A_t), w));
        }
    }
    float M = hair_longitudinal_scattering(huang_sin_theta(wi), huang_cos_theta(wi), huang_sin_theta(wo), huang_cos_theta(wo),
                                           4.0f * l.alpha_x);
    float simpson = 2.0f / 3.0f * res;
    return v3_scale(v3_add(v3_scale(v3_add(S_tt, S_trt), ksqr(inv_eta)), v3_scale(S_trrt, M * HAIR_1_2PI * HAIR_2_PI)), simpson);
}

KFN BsdfEval huang_eval(KG_ARG, Lobe l, vec3 wo_view, vec3 wi_light, kuint rng) {
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 1.0f;
    HuangFrame fr = huang_frame(l, wo_view);
    vec3 I = fr.wi;
    vec3 O = hair_to_local(wi_light, fr.X, fr.Y, fr.Z);
    float tan_tilt = tanf(l.alpha_y);
    if (tan_tilt * huang_tan_theta(O) < -1.0f) return e;
    float x = fmaxf(-tan_tilt * huang_tan_theta(I), 0.0f);
    if (x > 1.0f) return e; // dot(wi, wmi) < 0
    float half_span = acosf(x);
    float r = l.tint_t.x, b = l.energy_scale;
    float phi_i = b == 1.0f ? 0.0f : huang_dir_phi(I);
    float h0 = huang_phi_to_h(phi_i + half_span, b, I), h1 = huang_phi_to_h(phi_i - half_span, b, I);
    float dh = 2.0f;
    if (r > l.tint_t.z) { // near field: the part of the width this pixel sees
        float n0 = fmaxf(-r, l.g - l.tint_t.z), n1 = fminf(r, l.g + l.tint_t.z);
        dh = fmaxf(n1 - n0, 0.0f) / r;
        h0 = fmaxf(h0, n0);
        h1 = fminf(h1, n1);
    }
    h0 = fmaxf(h0 / r, -0.999f);
    h1 = fminf(h1 / r, 0.999f);
    if (!(h1 > h0)) return e;
    float projected = huang_cos_theta(I) * dh;
    vec3 f = v3_add(huang_eval_r(kg, l, I, O, h0, h1), huang_eval_residual(kg, l, I, O, h0, h1, rng));
    e.f = v3_scale(f, 1.0f / fmaxf(projected, 1e-6f));
    if (!v3_is_finite(e.f)) e.f = v3_zero();
    return e;
}

KFN HairSample huang_sample(KG_ARG, Lobe l, vec3 wo_view, vec3 rand, kuint rng) {
    HairSample s;
    s.ok = false;
    s.wi = wo_view;
    s.weight = v3_zero();
    s.pdf = 0.0f;
    s.label = LABEL_NONE;
    HuangFrame fr = huang_frame(l, wo_view);
    vec3 wi = fr.wi;
    float b = l.energy_scale, roughness = l.alpha_x, roughness2 = ksqr(roughness), sqrt_r = sqrtf(roughness);
    float sample_lobe = rand.x;
    rng = huang_lcg(rng);
    float2 s1 = make_float2(rand.z, huang_lcg_float(rng));
    rng = huang_lcg(rng);
    float s2x = huang_lcg_float(rng);
    rng = huang_lcg(rng);
    float2 s2 = make_float2(s2x, huang_lcg_float(rng));
    rng = huang_lcg(rng);
    float s3x = huang_lcg_float(rng);
    rng = huang_lcg(rng);
    float2 s3 = make_float2(s3x, huang_lcg_float(rng));
    float h_div_r = l.tint_t.x > l.tint_t.z ? l.g / l.tint_t.x : rand.y * 2.0f - 1.0f;
    float gamma_mi = huang_h_to_gamma(h_div_r, b, wi);
    vec3 wmi_ = huang_sphg_dir(0.0f, gamma_mi, b);
    float st = sinf(l.alpha_y), ct = cosf(l.alpha_y);
    vec3 wmi = v3(wmi_.x * ct, st, wmi_.z * ct);
    float cos_mi1 = v3_dot(wmi, wi);
    if (cos_mi1 < 0.0f || v3_dot(wmi_, wi) < 0.0f) return s;
    vec3 wh1 = huang_sample_wh(roughness, wi, wmi, s1);
    vec3 wr = v3_neg(huang_reflect(wi, wh1));
    if (!huang_visible(wi, wmi_, wh1)) return s;
    float2 fr1 = huang_fresnel(v3_dot(wi, wh1), l.eta);
    float R1 = fr1.x;
    float scale1 = huang_energy_scale(kg, cos_mi1, sqrt_r, l.eta);
    float R = l.f90.x * R1 * scale1 * (huang_visible(wr, wmi_, wh1) ? 1.0f : 0.0f) * huang_Go(roughness2, cos_mi1, v3_dot(wmi, wr));
    float inv_eta = 1.0f / l.eta;
    vec3 wt = huang_refract(wi, wh1, fr1.y, inv_eta);
    float phi_t = huang_dir_phi(wt);
    float gamma_mt = 2.0f * huang_to_phi(phi_t, b) - gamma_mi;
    vec3 wmt = huang_sphg_dir(-l.alpha_y, gamma_mt, b);
    vec3 wmt_ = huang_sphg_dir(0.0f, gamma_mt, b);
    vec3 wh2 = huang_sample_wh(roughness, v3_neg(wt), wmt, s2);
    vec3 wtr = v3_neg(huang_reflect(wt, wh2));
    vec3 wtt = v3_zero(), wtrt = v3_zero(), wtrrt = v3_zero();
    vec3 TT = v3_zero(), TRT = v3_zero(), TRRT = v3_zero();
    float cos_mi2 = v3_dot(v3_neg(wt), wmt);
    if (cos_mi2 > 0.0f && huang_visible(v3_neg(wt), wmi_, wh1) && huang_visible(v3_neg(wt), wmt_, wh2)) {
        float path = b == 1.0f ? 2.0f * cosf(phi_t - gamma_mi)
                               : -huang_len2(huang_to_point(gamma_mi, b), huang_to_point(gamma_mt + K_PI, b));
        vec3 A_t = v3_exp(v3_scale(l.f0, path / huang_cos_theta(wt)));
        float2 fr2 = huang_fresnel(v3_dot(v3_neg(wt), wh2), inv_eta);
        float R2 = fr2.x;
        float T1 = (1.0f - R1) * scale1 * huang_Go(roughness2, cos_mi1, v3_dot(wmi, v3_neg(wt)));
        float T2 = 1.0f - R2;
        float scale2 = huang_energy_scale(kg, cos_mi2, sqrt_r, inv_eta);
        wtt = huang_refract(v3_neg(wt), wh2, fr2.y, l.eta);
        if (v3_dot(wmt, v3_neg(wtt)) > 0.0f && T2 > 0.0f && huang_visible(v3_neg(wtt), wmt_, wh2))
            TT = v3_scale(A_t, l.f90.y * T1 * T2 * scale2 * huang_Go(roughness2, cos_mi2, v3_dot(wmt, v3_neg(wtt))));
        float phi_tr = huang_dir_phi(wtr);
        float gamma_mtr = gamma_mi - 2.0f * (huang_to_phi(phi_t, b) - huang_to_phi(phi_tr, b)) + K_PI;
        vec3 wmtr = huang_sphg_dir(-l.alpha_y, gamma_mtr, b);
        vec3 wh3 = huang_sample_wh(roughness, wtr, wmtr, s3);
        float2 fr3 = huang_fresnel(v3_dot(wtr, wh3), inv_eta);
        float R3 = fr3.x;
        wtrt = huang_refract(wtr, wh3, fr3.y, l.eta);
        float cos_mi3 = v3_dot(wmtr, wtr);
        if (cos_mi3 > 0.0f) {
            float path2 = b == 1.0f ? 2.0f * fabsf(cosf(phi_tr - gamma_mt))
                                    : huang_len2(huang_to_point(gamma_mt, b), huang_to_point(gamma_mtr, b));
            vec3 A_tr = v3_exp(v3_scale(l.f0, -path2 / huang_cos_theta(wtr)));
            vec3 TR = v3_scale(v3_mul(A_t, A_tr), T1 * R2 * scale2 * huang_energy_scale(kg, cos_mi3, sqrt_r, inv_eta) *
                                                      huang_Go(roughness2, cos_mi2, v3_dot(wmt, v3_neg(wtr))));
            float T3 = 1.0f - R3;
            if (T3 > 0.0f && huang_visible2(wtr, v3_neg(wtrt), v3(wmtr.x, 0.0f, wmtr.z), wh3))
                TRT = v3_scale(TR, l.f90.z * T3 * huang_Go(roughness2, cos_mi3, v3_dot(wmtr, v3_neg(wtrt))));
            rng = huang_lcg(rng);
            float rt = fmaxf(huang_lcg_float(rng), 1e-5f);
            float fac = 1.0f + 4.0f * roughness * logf(rt + (1.0f - rt) * expf(-0.5f / roughness));
            rng = huang_lcg(rng);
            float sin_theta_o = -fac * huang_sin_theta(wi) +
                                hair_cos_from_sin(fac) * cosf(K_2PI * huang_lcg_float(rng)) * huang_cos_theta(wi);
            float cos_theta_o = hair_cos_from_sin(sin_theta_o);
            rng = huang_lcg(rng);
            float phi_o = K_2PI * huang_lcg_float(rng);
            wtrrt = v3(sinf(phi_o) * cos_theta_o, sin_theta_o, cosf(phi_o) * cos_theta_o);
            vec3 A_avg = v3_sqrt(v3_mul(A_t, A_tr));
            float T_avg = fmaxf(0.5f * (T2 + T3), 1e-5f);
            vec3 A_res = v3_div(v3_scale(A_avg, T_avg), v3_sub(v3_one(), v3_scale(A_avg, 1.0f - T_avg)));
            TRRT = v3_scale(v3_mul(TR, A_res), R3 * huang_Go(roughness2, cos_mi3, v3_dot(wmtr, v3_neg(huang_reflect(wtr, wh3)))));
        }
    }
    float tt = v3_avg(TT), trt = v3_avg(TRT), trrt = v3_avg(TRRT);
    float total = R + tt + trt + trrt;
    if (!(total > 0.0f)) return s;
    vec3 local_O;
    vec3 eval;
    sample_lobe *= total;
    if (sample_lobe < R) {
        local_O = wr;
        eval = v3_splat(total);
    } else if (sample_lobe < R + tt) {
        local_O = wtt;
        eval = v3_scale(TT, total / tt);
    } else if (sample_lobe < R + tt + trt) {
        local_O = wtrt;
        eval = v3_scale(TRT, total / trt);
    } else {
        local_O = wtrrt;
        eval = v3_scale(TRRT, total / trrt);
    }
    s.wi = hair_to_global(local_O, fr.X, fr.Y, fr.Z);
    s.weight = eval;
    s.pdf = 1.0f;
    s.label = LABEL_GLOSSY | LABEL_REFLECT;
    s.ok = v3_is_finite(eval);
    return s;
}

KFN vec3 huang_albedo(Lobe l, vec3 wo) {
    HuangFrame fr = huang_frame(l, wo);
    vec3 wmi = v3(l.g, 0.0f, hair_cos_from_sin(l.g));
    float2 f = huang_fresnel(v3_dot(wmi, fr.wi), l.eta);
    vec3 wt = huang_refract(fr.wi, wmi, f.y, 1.0f / l.eta);
    vec3 A = v3_exp(v3_scale(l.f0, 2.0f * f.y / fmaxf(1.0f - ksqr(wt.y), 1e-6f)));
    vec3 num = v3_add(v3_sub(A, v3_scale(A, 2.0f * f.x)), v3_splat(f.x));
    return v3_saturate(v3_safe_div(num, v3_sub(v3_one(), v3_scale(A, f.x))));
}

// Sets up a Huang lobe (Cycles' bsdf_hair_huang_setup). curve_N: the curve normal (elliptical fibers' major axis).
// Returns a lobe of type LOBE_TRANSLUCENT with zero weight when the point is outside the projected radius (the caller
// then adds transparency, as Cycles).
KFN Lobe hair_lobe_huang(vec3 weight, vec3 sigma, float roughness, float tilt, float ior, float aspect, vec3 lobes,
                         float pixel_coverage, vec3 curve_N, ShadingData sd) {
    Lobe l = lobe_new(LOBE_HAIR_HUANG, weight, sd.N);
    l.alpha_x = clampf(roughness, 0.001f, 1.0f);
    l.alpha_y = -tilt;
    vec3 Y = hair_normalize(sd.dPdu);
    vec3 X = hair_normalize(v3_cross(sd.dPdu, sd.wo));
    l.g = sd.kind == KPRIM_HAIR ? 1.0f - 2.0f * sd.uv.x : -v3_dot(X, sd.N);
    vec3 N = X;
    float b = fmaxf(aspect, 1e-3f);
    if (b != 1.0f && sd.kind == KPRIM_HAIR) {
        N = hair_normalize(v3_cross(sd.dPdu, hair_normalize(v3_cross(curve_N, sd.dPdu))));
        if (b > 1.0f) {
            b = 1.0f / b;
            vec3 minor = hair_normalize(v3_cross(sd.dPdu, N));
            N = hair_normalize(v3_cross(minor, sd.dPdu));
        }
    }
    if (v3_dot(N, N) < 0.5f) N = frame_from_normal(Y).b;
    l.N = N;
    l.T = Y;
    vec3 Z = hair_normalize(v3_cross(N, Y));
    vec3 I = hair_to_local(sd.wo, N, Y, Z);
    float e2 = 1.0f - b * b;
    float radius = e2 == 0.0f ? 1.0f : sqrtf(1.0f - e2 * ksqr(I.x) / fmaxf(ksqr(I.x) + ksqr(I.z), 1e-12f));
    l.energy_scale = b;
    l.eta = ior;
    l.f0 = v3_clamp_min(sigma, 0.0f);
    l.f90 = v3_clamp_min(lobes, 0.0f);
    l.tint_t = v3(radius, e2, pixel_coverage);
    if (fabsf(l.g) >= radius) {
        l.type = LOBE_TRANSLUCENT;
        l.weight = v3_zero();
    }
    return l;
}

// --- Hair BSDF (Kajiya-Kay style, from OSL) ---------------------------------------------------------------------------

KFN BsdfEval hair_kk_eval(Lobe l, vec3 wo_view, vec3 wi_light) {
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 0.0f;
    bool transmit = l.type == LOBE_HAIR_TRANSMIT;
    if (transmit ? v3_dot(l.N, wi_light) >= 0.0f : v3_dot(l.N, wi_light) < 0.0f) return e;
    vec3 Tg = l.T;
    float r1 = l.alpha_x, r2 = l.alpha_y, offset = l.g;
    float Iz = v3_dot(Tg, wo_view);
    vec3 locy = hair_normalize(v3_sub(wo_view, v3_scale(Tg, Iz)));
    float theta_r = HAIR_PI_2 - ksafe_acos(Iz);
    float wo_z = v3_dot(Tg, wi_light);
    vec3 wo_y = hair_normalize(v3_sub(wi_light, v3_scale(Tg, wo_z)));
    float theta_i = HAIR_PI_2 - ksafe_acos(wo_z);
    float cosphi_i = v3_dot(wo_y, locy);
    if (HAIR_PI_2 - fabsf(theta_i) < 0.001f) return e;
    float costheta_i = cosf(theta_i);
    float a = atanf(((HAIR_PI_2 + theta_r) * 0.5f - offset) / r1);
    float bb = atanf(((-HAIR_PI_2 + theta_r) * 0.5f - offset) / r1);
    float t = (theta_i + theta_r) * 0.5f - offset;
    float theta_pdf = r1 / (2.0f * (t * t + r1 * r1) * (a - bb) * costheta_i);
    float phi_pdf;
    if (!transmit) {
        if (cosphi_i < 0.0f) return e;
        float phi_i = ksafe_acos(cosphi_i) / r2;
        phi_i = fabsf(phi_i) < K_PI ? phi_i : K_PI;
        phi_pdf = cosf(phi_i * 0.5f) * 0.25f / r2;
    } else {
        float c_TT = 2.0f * atanf(HAIR_PI_2 / r2);
        float p = K_PI - fabsf(ksafe_acos(cosphi_i));
        phi_pdf = r2 / (c_TT * (p * p + r2 * r2));
    }
    e.pdf = fabsf(phi_pdf * theta_pdf);
    e.f = v3_splat(e.pdf);
    return e;
}

KFN HairSample hair_kk_sample(Lobe l, vec3 wo_view, float2 rand) {
    HairSample s;
    s.ok = false;
    s.wi = wo_view;
    s.weight = v3_zero();
    s.pdf = 0.0f;
    s.label = LABEL_NONE;
    bool transmit = l.type == LOBE_HAIR_TRANSMIT;
    vec3 Tg = l.T;
    float r1 = l.alpha_x, r2 = l.alpha_y, offset = l.g;
    float Iz = v3_dot(Tg, wo_view);
    vec3 locy = hair_normalize(v3_sub(wo_view, v3_scale(Tg, Iz)));
    vec3 locx = v3_cross(locy, Tg);
    float theta_r = HAIR_PI_2 - ksafe_acos(Iz);
    float a = atanf(((HAIR_PI_2 + theta_r) * 0.5f - offset) / r1);
    float bb = atanf(((-HAIR_PI_2 + theta_r) * 0.5f - offset) / r1);
    float t = r1 * tanf(rand.x * (a - bb) + bb);
    float theta_i = 2.0f * (t + offset) - theta_r;
    float costheta_i = cosf(theta_i), sintheta_i = sinf(theta_i);
    float phi, phi_pdf;
    if (!transmit) {
        phi = 2.0f * hair_safe_asin(1.0f - 2.0f * rand.y) * r2;
        phi_pdf = cosf(phi * 0.5f) * 0.25f / r2;
    } else {
        float c_TT = 2.0f * atanf(HAIR_PI_2 / r2);
        float p = r2 * tanf(c_TT * (rand.y - 0.5f));
        phi = p + K_PI;
        phi_pdf = r2 / (c_TT * (p * p + r2 * r2));
    }
    float theta_pdf = r1 / (2.0f * (t * t + r1 * r1) * (a - bb) * costheta_i);
    s.wi = v3_add(v3_sub(v3_scale(locy, cosf(phi) * costheta_i), v3_scale(locx, sinf(phi) * costheta_i)), v3_scale(Tg, sintheta_i));
    s.pdf = fabsf(phi_pdf * theta_pdf);
    if (HAIR_PI_2 - fabsf(theta_i) < 0.001f || !(s.pdf > 0.0f)) return s;
    s.weight = v3_one();
    s.label = LABEL_GLOSSY | (transmit ? LABEL_TRANSMIT : LABEL_REFLECT);
    s.ok = true;
    return s;
}

KFN Lobe hair_lobe_kk(bool transmit, vec3 weight, float offset, float roughness_u, float roughness_v, vec3 T, vec3 N,
                      ShadingData sd) {
    Lobe l = lobe_new(transmit ? LOBE_HAIR_TRANSMIT : LOBE_HAIR_REFLECT, weight, N);
    l.alpha_x = clampf(roughness_u, 0.001f, 1.0f);
    l.alpha_y = clampf(roughness_v, 0.001f, 1.0f);
    l.g = -offset;
    if (v3_dot(T, T) > 1e-12f) {
        l.T = hair_normalize(T);
    } else if (sd.kind != KPRIM_HAIR) { // Cycles: dPdv and no offset on surfaces
        l.T = hair_normalize(v3_cross(sd.N, sd.dPdu));
        l.g = 0.0f;
    } else {
        l.T = hair_normalize(sd.dPdu);
    }
    if (v3_dot(l.T, l.T) < 0.5f) l.T = frame_from_normal(N).t;
    return l;
}

// --- Hair Toon BSDF ---------------------------------------------------------------------------------------------------

// Midpoint quantization of x in [0, 1] into `bands` levels, each step smoothed over `soft` of a band: cos is uniform in
// solid angle over the hemisphere, so the quantized value keeps Lambert's mean (albedo).
KFN float toon_bands(float x, int bands, float soft) {
    if (x <= 0.0f) return 0.0f;
    float n = KFLOAT(kmaxi(bands, 1));
    float w = fmaxf(ksaturate(soft) * 0.5f / n, 1e-4f);
    float q = 0.5f / n; // the lowest level (any x > 0)
    for (int i = 1; i < 16; i++) {
        if (i >= bands) break;
        float t = KFLOAT(i) / n;
        q += ksmoothstep(t - w, t + w, x) / n;
    }
    return q;
}
// A highlight band: where the half vector is nearly perpendicular to the shifted tangent (Kajiya-Kay's highlight cone,
// Scheuermann's shift along the normal): |T'.H| under the width, its edge smoothed by the softness.
KFN float toon_highlight(vec3 T, vec3 N, float shift, float width, float soft, vec3 H) {
    vec3 Ts = hair_normalize(v3_add(T, v3_scale(N, shift)));
    float th = fabsf(v3_dot(Ts, H));
    float wd = ksaturate(width), w = fmaxf(ksaturate(soft) * 0.5f * wd, 1e-4f);
    return 1.0f - ksmoothstep(wd - w, wd + w, th);
}
KFN BsdfEval hair_toon_eval(Lobe l, vec3 wo_view, vec3 wi_light) {
    BsdfEval e;
    e.f = v3_zero();
    e.pdf = 0.0f;
    float x = v3_dot(l.N, wi_light);
    if (x <= 0.0f) return e;
    // the highlights recolor the band they fall on (their brightness is the band's: the albedo stays the colors')
    vec3 H = hair_normalize(v3_add(wo_view, wi_light));
    float h1 = toon_highlight(l.T, l.N, l.alpha_x, l.eta, l.g, H);
    float h2 = toon_highlight(l.T, l.N, l.alpha_y, l.energy_scale, l.g, H) * (1.0f - h1);
    vec3 c = v3_mix(v3_mix(l.f0, l.f90, h1), l.tint_t, h2);
    e.f = v3_scale(c, toon_bands(x, l.fresnel, l.g) * K_1_PI);
    e.pdf = 0.5f * K_1_PI; // uniform hemisphere
    return e;
}
KFN HairSample hair_toon_sample(Lobe l, vec3 wo_view, float2 rand) {
    HairSample s;
    Frame f = frame_from_normal(l.N);
    s.wi = frame_to_world(f, sample_uniform_hemisphere(rand));
    BsdfEval e = hair_toon_eval(l, wo_view, s.wi);
    s.ok = e.pdf > 0.0f;
    s.pdf = e.pdf;
    s.weight = s.ok ? v3_scale(e.f, 1.0f / e.pdf) : v3_zero();
    s.label = LABEL_REFLECT | LABEL_DIFFUSE;
    return s;
}

// --- Dispatch ---------------------------------------------------------------------------------------------------------

KFN bool lobe_is_hair(Lobe l) { return l.type >= LOBE_HAIR_CHIANG && l.type <= LOBE_HAIR_TOON; }

// A random seed for Huang's stochastic evaluation (Cycles' sd->lcg_state): from the shading point and the directions, so
// every sample (the camera jitters the point) and every light direction draws a new quadrature.
KFN kuint hair_eval_seed(ShadingData sd, vec3 wi) {
    kuint h = hash_combine(kfloat_as_uint(sd.P.x), kfloat_as_uint(sd.P.y));
    h = hash_combine(h, kfloat_as_uint(sd.P.z) ^ kfloat_as_uint(sd.uv.x));
    h = hash_combine(h, kfloat_as_uint(wi.x) ^ kfloat_as_uint(sd.wo.y));
    return hash_combine(h, kfloat_as_uint(wi.y) ^ kfloat_as_uint(wi.z));
}

KFN BsdfEval hair_lobe_eval(KG_ARG, Lobe l, ShadingData sd, vec3 wi) {
    if (l.type == LOBE_HAIR_CHIANG) return chiang_eval(l, sd.wo, wi);
    if (l.type == LOBE_HAIR_HUANG) return huang_eval(kg, l, sd.wo, wi, hair_eval_seed(sd, wi));
    if (l.type == LOBE_HAIR_TOON) return hair_toon_eval(l, sd.wo, wi);
    return hair_kk_eval(l, sd.wo, wi);
}

KFN HairSample hair_lobe_sample(KG_ARG, Lobe l, ShadingData sd, float2 u, float u_extra) {
    if (l.type == LOBE_HAIR_CHIANG) return chiang_sample(l, sd.wo, v3(u.x, u.y, u_extra));
    if (l.type == LOBE_HAIR_HUANG)
        return huang_sample(kg, l, sd.wo, v3(u.x, u.y, u_extra), hash_combine(kfloat_as_uint(u_extra), kfloat_as_uint(u.y)));
    if (l.type == LOBE_HAIR_TOON) return hair_toon_sample(l, sd.wo, u);
    return hair_kk_sample(l, sd.wo, u);
}

KFN vec3 hair_lobe_albedo(Lobe l, vec3 wo) {
    if (l.type == LOBE_HAIR_CHIANG) return chiang_albedo(l, wo);
    if (l.type == LOBE_HAIR_HUANG) return huang_albedo(l, wo);
    if (l.type == LOBE_HAIR_TOON) return v3_saturate(v3_max(l.f0, v3_max(l.f90, l.tint_t)));
    return v3_one();
}

#endif
