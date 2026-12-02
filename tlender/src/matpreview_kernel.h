// Material Preview (the 3D view's EEVEE-like shading, renderer_matpreview.c + shaders/matpreview.frag): the closure the
// material's output makes at a rasterized point (the same node program as the render: kernel_svm.h), lit by the preview
// environment. C (matpreview.c, tests) and GLSL. The includer defines, before including this file, the environment:
//   vec3 preview_env_diffuse(KG_ARG, vec3 n);               // what a white Lambertian surface facing n reflects
//   vec3 preview_env_specular(KG_ARG, vec3 r, float rough); // the environment along r, blurred for a GGX lobe
// and includes kernel_svm.h first. (Not in src/kernel/: every path tracer module depends on the headers there.)
#ifndef MATPREVIEW_KERNEL_H
#define MATPREVIEW_KERNEL_H

// The shading point of a rasterized fragment: its world position, smooth normal (any length, facing anywhere), the
// screen derivatives of the position and the UV, the side the fragment shows (front), the eye direction (toward the
// eye), its material and object, and the size of a pixel there (bump mapping).
KFN ShadingData preview_shading_data(KG_ARG, vec3 P, vec3 Ns, vec3 dpx, vec3 dpy, float2 uv, float2 duvx, float2 duvy,
                                     bool front, vec3 wo, int mat, int object, float footprint, float dist) {
    ShadingData sd;
    sd.P = P;
    sd.Po = P;
    sd.wo = wo;
    vec3 nc = v3_cross(dpx, dpy);
    float nn = v3_dot(nc, nc);
    vec3 ng = nn > 1e-30f ? v3_scale(nc, 1.0f / sqrtf(nn)) : v3_safe_normalize(Ns);
    if (v3_dot(ng, wo) < 0.0f) ng = v3_neg(ng); // the geometric normal toward the eye
    sd.backfacing = !front;
    sd.Ng = ng;
    vec3 n = v3_safe_normalize(Ns);
    if (v3_dot(n, n) < 0.5f) n = ng;
    if (!front) n = v3_neg(n);
    float cn = v3_dot(n, wo); // facing the eye, as shading_setup keeps it
    if (cn < 0.01f) n = v3_safe_normalize(v3_add(n, v3_scale(wo, 0.01f - cn)));
    sd.N = n;
    sd.uv = uv;
    // The UV map's gradients along the surface, from the screen derivatives (shading_setup's from the triangle's edges)
    if (nn > 1e-30f) {
        vec3 ga = v3_scale(v3_cross(dpy, nc), 1.0f / nn), gb = v3_scale(v3_cross(nc, dpx), 1.0f / nn);
        sd.dudP = v3_add(v3_scale(ga, duvx.x), v3_scale(gb, duvy.x));
        sd.dvdP = v3_add(v3_scale(ga, duvx.y), v3_scale(gb, duvy.y));
    } else {
        sd.dudP = v3_zero();
        sd.dvdP = v3_zero();
    }
    float det = duvx.x * duvy.y - duvx.y * duvy.x;
    sd.dPdu = fabsf(det) > 1e-20f ? v3_safe_normalize(v3_scale(v3_sub(v3_scale(dpx, duvy.y), v3_scale(dpy, duvx.y)), 1.0f / det))
                                  : v3_safe_normalize(v3_cross(v3(0.0f, 0.0f, 1.0f), n));
    if (v3_dot(sd.dPdu, sd.dPdu) < 0.5f) sd.dPdu = v3(1.0f, 0.0f, 0.0f);
    sd.generated = object_generated(kg, object, P);
    sd.mat = mat;
    sd.object = object;
    sd.prim = -1;
    sd.light = -1;
    sd.info = -1;
    sd.kind = KPRIM_MESH;
    sd.ray_t = dist;
    sd.footprint = footprint;
    sd.path_flag = PATH_CAMERA;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    return sd;
}

// Refraction of wo (toward the eye) through n with the relative IOR eta (inside / outside); the mirror direction on total
// internal reflection.
KFN vec3 preview_refract(vec3 wo, vec3 n, float eta) {
    float c = v3_dot(wo, n), k = 1.0f / fmaxf(eta, 1e-5f);
    float s2 = k * k * (1.0f - c * c);
    if (s2 >= 1.0f) return v3_reflect(wo, n);
    return v3_safe_normalize(v3_sub(v3_scale(v3_neg(wo), k), v3_scale(n, sqrtf(1.0f - s2) - k * c)));
}

// GGX roughness (the linear one) of a lobe's alphas.
KFN float preview_lobe_roughness(Lobe l) { return sqrtf(sqrtf(fmaxf(l.alpha_x * l.alpha_y, 0.0f))); }

// The light the closure's lobes reflect and transmit toward sd.wo from the preview environment (emission and the
// straight pass-through are the caller's). Each lobe: its weight, its directional albedo at sd.wo (the same terms the
// closure builders give closure_push, times the single-scattering GGX energy where the lobe's weight carries the
// multiscatter compensation), and the environment's diffuse light or its specular light around the lobe's mirror
// (glass: also its refraction).
KFN vec3 preview_closure_light(KG_ARG, Closure c, ShadingData sd) {
    vec3 L = v3_zero();
    vec3 wo = sd.wo;
    for (int i = 0; i < c.n; i++) { // not a constant bound: the GLSL compiler would unroll the lobe code KMAX_LOBES times
        Lobe l = CLOSURE_LOBE(c, i);
        vec3 N = l.N;
        float cos_no = fmaxf(v3_dot(N, wo), 1e-4f);
        vec3 w = l.weight;
        if (l.type == LOBE_DIFFUSE || l.type == LOBE_SUBSURFACE) {
            L = v3_add(L, v3_mul(v3_mul(w, l.f0), preview_env_diffuse(kg, N)));
        } else if (l.type == LOBE_TRANSLUCENT) {
            L = v3_add(L, v3_mul(w, preview_env_diffuse(kg, v3_neg(N))));
        } else if (l.type == LOBE_SHEEN) {
            float e = lut_2d(kg, LUT_SHEEN_E, 32, 32, ksaturate(l.alpha_x), cos_no);
            L = v3_add(L, v3_scale(v3_mul(w, preview_env_diffuse(kg, N)), e));
        } else if (l.type == LOBE_GGX) {
            float rough = preview_lobe_roughness(l);
            float E = lut_2d(kg, LUT_GGX_E, 32, 32, rough, cos_no);
            vec3 A = v3_splat(E);
            if (l.fresnel == FRESNEL_F82) A = v3_scale(fresnel_f82(l.f0, l.f90, cos_no), E);
            else if (KERNEL_FEATURE_HAIR != 0 && l.fresnel == FRESNEL_CONDUCTOR) A = v3_scale(fresnel_conductor(cos_no, l.f0, l.f90), E);
            else if (l.fresnel == FRESNEL_SCHLICK_IOR) A = dielectric_layer_albedo(kg, l, cos_no, false);
            L = v3_add(L, v3_mul(v3_mul(w, A), preview_env_specular(kg, v3_reflect(wo, N), rough)));
        } else if (l.type == LOBE_GLASS) {
            float rough = preview_lobe_roughness(l);
            float F = fresnel_dielectric(cos_no, l.eta);
            vec3 refl = v3_scale(v3_mul(l.f0, preview_env_specular(kg, v3_reflect(wo, N), rough)), F);
            vec3 tran = v3_mul(glass_transmit_color(l, F), preview_env_specular(kg, preview_refract(wo, N, l.eta), rough));
            L = v3_add(L, v3_mul(w, v3_add(refl, tran)));
        } else if (l.type == LOBE_TOON_DIFFUSE) { // the toon's cone gives back what reaches it: the diffuse light
            L = v3_add(L, v3_mul(w, preview_env_diffuse(kg, N)));
        } else if (l.type == LOBE_TOON_GLOSSY) { // the light around the mirror, as blurred as the cone is wide
            L = v3_add(L, v3_mul(w, preview_env_specular(kg, v3_reflect(wo, N), l.alpha_x)));
        } else { // hair lobes (meshes rarely use them): a diffuse fiber of the lobe's color
            L = v3_add(L, v3_scale(v3_mul(w, preview_env_diffuse(kg, N)), 0.5f));
        }
    }
    return L;
}

// The opacity of the closure's surface (1 - its straight pass-through), for the dithered transparency.
KFN float preview_closure_alpha(Closure c) { return ksaturate(1.0f - v3_avg(c.transparent)); }

#endif
