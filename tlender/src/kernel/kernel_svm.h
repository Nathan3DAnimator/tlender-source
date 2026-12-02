// Shader node interpreter (SVM) and the material entry points used by the integrator:
//   Closure shader_eval_surface(KG_ARG, ShadingData sd, bool lobes)
//   VolumeCoeffs shader_eval_volume(KG_ARG, ShadingData sd)
// Materials whose node tree is a plain Principled BSDF / Principled Volume skip the interpreter
// and use the constants stored in the material (KMAT_*). Program layout: kernel_svm_types.h.
#ifndef KERNEL_SVM_H
#define KERNEL_SVM_H

#include "kernel_closure.h"
#include "kernel_svm_tex.h"
#include "kernel_svm_sim.h"
#include "kernel_image.h"
#include "kernel_grid.h"
#include "kernel_world.h"
#include "kernel_sky.h"
#include "kernel_rain.h"

// The value stack: a private global in GLSL, a local array passed by pointer in C.
#ifdef KERNEL_GLSL
float svm_stack[SVM_STACK_SIZE];
#define SVM_ARGS KG_ARG
#define SVM_PASS kg
#define SVM_STACK_LOCAL
#else
#define SVM_ARGS KG_ARG, float* svm_stack
#define SVM_PASS kg, svm_stack
#define SVM_STACK_LOCAL                  \
    float svm_stack_mem[SVM_STACK_SIZE]; \
    float* svm_stack = svm_stack_mem;
#endif

KFN float svm_f(SVM_ARGS, int op) { return op >= 0 ? svm_stack[op] : kfetch(kg, -op); }
KFN vec3 svm_v(SVM_ARGS, int op) {
    return op >= 0 ? v3(svm_stack[op], svm_stack[op + 1], svm_stack[op + 2]) : kfetch3(kg, -op);
}
KFN void svm_store_f(SVM_ARGS, int op, float x) {
    if (op >= 0) svm_stack[op] = x;
}
KFN void svm_store_v(SVM_ARGS, int op, vec3 x) {
    if (op >= 0) {
        svm_stack[op] = x.x;
        svm_stack[op + 1] = x.y;
        svm_stack[op + 2] = x.z;
    }
}

// --- Object transforms (KOBJ_* rows) ---------------------------------------------------------

KFN vec3 object_point(KG_ARG, int object, int field, vec3 P) {
    if (object < 0) return P;
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + field;
    return v3(kfetch(kg, b) * P.x + kfetch(kg, b + 1) * P.y + kfetch(kg, b + 2) * P.z + kfetch(kg, b + 3),
              kfetch(kg, b + 4) * P.x + kfetch(kg, b + 5) * P.y + kfetch(kg, b + 6) * P.z + kfetch(kg, b + 7),
              kfetch(kg, b + 8) * P.x + kfetch(kg, b + 9) * P.y + kfetch(kg, b + 10) * P.z + kfetch(kg, b + 11));
}

// World normal to object space: transpose of the object -> world matrix.
KFN vec3 object_normal_to_local(KG_ARG, int object, vec3 n) {
    if (object < 0) return n;
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_TFM;
    vec3 r0 = v3(kfetch(kg, b), kfetch(kg, b + 1), kfetch(kg, b + 2));
    vec3 r1 = v3(kfetch(kg, b + 4), kfetch(kg, b + 5), kfetch(kg, b + 6));
    vec3 r2 = v3(kfetch(kg, b + 8), kfetch(kg, b + 9), kfetch(kg, b + 10));
    return v3_safe_normalize(v3_add(v3_add(v3_scale(r0, n.x), v3_scale(r1, n.y)), v3_scale(r2, n.z)));
}

KFN vec3 object_location(KG_ARG, int object) {
    if (object < 0) return v3_zero();
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_TFM;
    return v3(kfetch(kg, b + 3), kfetch(kg, b + 7), kfetch(kg, b + 11));
}

// --- Shading point queries, with the bump mapping position offset ------------------------------

// Offset of the position for bump evaluation: axis 1 / 2 move a pixel footprint times the filter width (Blender 4.1+:
// the Bump node's Filter Width, 0.1 by default) along the tangent / bitangent of the shading normal.
KFN vec3 svm_bump_offset(ShadingData sd, int axis, float filter_width) {
    if (axis == 0) return v3_zero();
    Frame f = frame_from_normal(sd.N);
    return v3_scale(axis == 1 ? f.t : f.b, sd.footprint * filter_width);
}

KFN vec3 svm_generated(KG_ARG, ShadingData sd, vec3 off) {
    vec3 P = v3_add(sd.Po, off); // where the object is at the frame's time (moving objects)
    return sd.object >= 0 ? object_generated(kg, sd.object, P) : P;
}

// The UV: on a hair strand the surface's UV at its root (Cycles' curves take the emitter's UV map; the ribbon's own
// coordinates are the Hair Info's), elsewhere the shading point's
KFN vec3 svm_uv(KG_ARG, ShadingData sd, vec3 off) {
    if (KERNEL_FEATURE_HAIR != 0 && sd.kind == KPRIM_HAIR && sd.info >= 0) {
        int rb = kd_int(kg, KD_INFO_OFFSET) + sd.info;
        return v3(kfetch(kg, rb + KINFO_HAIR_ROOT_UV), kfetch(kg, rb + KINFO_HAIR_ROOT_UV + 1), 0.0f);
    }
    return v3(sd.uv.x + v3_dot(off, sd.dudP), sd.uv.y + v3_dot(off, sd.dvdP), 0.0f);
}

KFN vec3 svm_tangent(ShadingData sd) {
    vec3 t = v3_sub(sd.dPdu, v3_scale(sd.N, v3_dot(sd.dPdu, sd.N)));
    return v3_dot(t, t) > 1e-12f ? v3_norm(t) : frame_from_normal(sd.N).t;
}

// Normal input: normalized, and kept on the viewer's side like the geometric shading normal.
KFN vec3 svm_normal(ShadingData sd, vec3 n) {
    float l = v3_len(n);
    if (!(l > 1e-6f)) return sd.N;
    n = v3_scale(n, 1.0f / l);
    float cn = v3_dot(n, sd.wo);
    if (cn < 0.01f) n = v3_norm(v3_add(n, v3_scale(sd.wo, 0.01f - cn)));
    return n;
}

KFN float svm_fresnel_cos(float cosi, float eta) { return fresnel_dielectric(cosi, eta); }

// Object normal to world: inverse transpose of the object -> world matrix.
KFN vec3 object_normal_to_world(KG_ARG, int object, vec3 n) {
    if (object < 0) return v3_safe_normalize(n);
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_ITFM;
    vec3 r0 = v3(kfetch(kg, b), kfetch(kg, b + 1), kfetch(kg, b + 2));
    vec3 r1 = v3(kfetch(kg, b + 4), kfetch(kg, b + 5), kfetch(kg, b + 6));
    vec3 r2 = v3(kfetch(kg, b + 8), kfetch(kg, b + 9), kfetch(kg, b + 10));
    return v3_safe_normalize(v3_add(v3_add(v3_scale(r0, n.x), v3_scale(r1, n.y)), v3_scale(r2, n.z)));
}

// Normal Map (Cycles' svm_node_normal_map). Tangent space uses the UV tangent of the triangle made orthogonal to
// the shading normal, with the UV map's handedness (Cycles: the per-vertex MikkTSpace tangent and sign); DirectX maps
// (Blender 5.1+) have the green channel flipped.
KFN vec3 svm_normal_map(KG_ARG, ShadingData sd, int space, bool directx, float strength, vec3 color) {
    vec3 c = v3(2.0f * (color.x - 0.5f), 2.0f * (color.y - 0.5f), 2.0f * (color.z - 0.5f));
    vec3 N;
    if (space == NMAP_TANGENT) {
        vec3 n = sd.backfacing ? v3_neg(sd.N) : sd.N; // the normal before facing the viewer
        vec3 T = svm_tangent(sd);
        float sign = (v3_dot(v3_cross(n, T), sd.dvdP) < 0.0f ? -1.0f : 1.0f) * (directx ? -1.0f : 1.0f);
        N = v3_add(v3_add(v3_scale(T, c.x), v3_scale(v3_cross(n, T), sign * c.y)), v3_scale(n, c.z));
        N = v3_safe_normalize(N);
    } else {
        if (space == NMAP_BLENDER_OBJECT || space == NMAP_BLENDER_WORLD) c = v3(c.x, -c.y, -c.z);
        N = space == NMAP_OBJECT || space == NMAP_BLENDER_OBJECT ? object_normal_to_world(kg, sd.object, c)
                                                                 : v3_safe_normalize(c);
    }
    if (sd.backfacing) N = v3_neg(N);
    if (strength != 1.0f) N = v3_safe_normalize(v3_add(sd.N, v3_scale(v3_sub(N, sd.N), fmaxf(strength, 0.0f))));
    if (!(v3_dot(N, N) > 0.5f)) N = sd.N; // zero or not finite
    return N;
}

KSTRUCT(RampColor)
struct RampColor {
    vec3 c;
    float a;
};

// B-Spline / Cardinal Color Ramp (Blender's BKE_colorband_evaluate with key_curve_position_weights): the stops
// around f (a = the first stop past it, n when none), weighted by the spline; past the ends the end stop at 0 / 1.
KFN RampColor svm_ramp_spline(KG_ARG, int st, int n, int a, float f, bool cardinal) {
    int i1 = kmini(a, n - 1), i2 = kmaxi(a - 1, 0);
    int i0 = a >= n - 1 ? i1 : a + 1, i3 = a < 2 ? i2 : a - 2;
    float p1 = a == n ? 1.0f : kfetch(kg, st + i1 * 5), p2 = a == 0 ? 0.0f : kfetch(kg, st + i2 * 5);
    float t = ksaturate(p2 != p1 ? (f - p1) / (p2 - p1) : (a != n ? 0.0f : 1.0f));
    float t2 = t * t, t3 = t2 * t, w0, w1, w2, w3;
    if (cardinal) {
        float fc = 0.71f;
        w0 = -fc * t3 + 2.0f * fc * t2 - fc * t;
        w1 = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
        w2 = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * t;
        w3 = fc * t3 - fc * t2;
    } else {
        w0 = -0.16666666f * t3 + 0.5f * t2 - 0.5f * t + 0.16666666f;
        w1 = 0.5f * t3 - t2 + 0.66666666f;
        w2 = -0.5f * t3 + 0.5f * t2 + 0.5f * t + 0.16666666f;
        w3 = 0.16666666f * t3;
    }
    RampColor r;
    r.c = v3_add(v3_add(v3_scale(kfetch3(kg, st + i3 * 5 + 1), w3), v3_scale(kfetch3(kg, st + i2 * 5 + 1), w2)),
                 v3_add(v3_scale(kfetch3(kg, st + i1 * 5 + 1), w1), v3_scale(kfetch3(kg, st + i0 * 5 + 1), w0)));
    r.c = v3_saturate(r.c);
    r.a = ksaturate(w3 * kfetch(kg, st + i3 * 5 + 4) + w2 * kfetch(kg, st + i2 * 5 + 4) + w1 * kfetch(kg, st + i1 * 5 + 4) +
                    w0 * kfetch(kg, st + i0 * 5 + 4));
    return r;
}

// Curves table lookup (Cycles' rgb_ramp_lookup): f in [0, 1] over `size` rows of 3 floats at t, linear between
// rows; outside, clamped or extrapolated from the two end rows.
KFN vec3 svm_curves_lookup(KG_ARG, int t, int size, float f, bool extrapolate) {
    if (extrapolate && f < 0.0f) {
        vec3 a = kfetch3(kg, t), b = kfetch3(kg, t + 3);
        return v3_add(a, v3_scale(v3_sub(a, b), -f * KFLOAT(size - 1)));
    }
    if (extrapolate && f > 1.0f) {
        vec3 a = kfetch3(kg, t + (size - 1) * 3), b = kfetch3(kg, t + (size - 2) * 3);
        return v3_add(a, v3_scale(v3_sub(a, b), (f - 1.0f) * KFLOAT(size - 1)));
    }
    f = ksaturate(f) * KFLOAT(size - 1);
    int i = kmini(kmaxi(KINT(f), 0), size - 1);
    float u = f - KFLOAT(i);
    vec3 a = kfetch3(kg, t + i * 3);
    if (u > 0.0f && i + 1 < size) a = v3_mix(a, kfetch3(kg, t + (i + 1) * 3), u);
    return a;
}

// Camera space of the render camera (+Z in front of it), for Camera / Window coordinates.
KFN vec3 svm_camera_coords(KG_ARG, vec3 P) {
    vec3 rel = v3_sub(P, kd_vec3(kg, KD_CAM_POS));
    return v3(v3_dot(rel, kd_vec3(kg, KD_CAM_RIGHT)), v3_dot(rel, kd_vec3(kg, KD_CAM_UP)), v3_dot(rel, kd_vec3(kg, KD_CAM_FWD)));
}

KFN vec3 svm_window_coords(KG_ARG, vec3 P) {
    vec3 c = svm_camera_coords(kg, P);
    float hw = kd_float(kg, KD_CAM_HALF_W), hh = kd_float(kg, KD_CAM_HALF_H);
    float ox = kd_float(kg, KD_CAM_OFF_X), oy = kd_float(kg, KD_CAM_OFF_Y);
    if (kd_int(kg, KD_CAM_ORTHO) == 1) return v3(0.5f + 0.5f * (c.x - ox) / hw, 0.5f + 0.5f * (c.y - oy) / hh, 0.0f);
    float z = fmaxf(c.z, 1e-6f);
    return v3(0.5f + 0.5f * (c.x / z - ox) / hw, 0.5f + 0.5f * (c.y / z - oy) / hh, 0.0f);
}

KFN float svm_flag(int flags, int bit) { return (flags & bit) != 0 ? 1.0f : 0.0f; }

// --- Volume closures ------------------------------------------------------------------------

KFN VolumeCoeffs volume_coeffs_empty() {
    VolumeCoeffs v;
    v.sigma_s = v3_zero();
    v.sigma_t = v3_zero();
    v.emission = v3_zero();
    v.g = 0.0f;
    v.g_weight = 0.0f;
    return v;
}

KFN VolumeCoeffs volume_add_scatter(VolumeCoeffs v, vec3 sigma_s, float g) {
    float s = v3_avg(sigma_s);
    v.sigma_s = v3_add(v.sigma_s, sigma_s);
    v.g += clampf(g, -0.999f, 0.999f) * s;
    v.g_weight += s;
    return v;
}

// Principled Volume (Cycles' svm_node_principled_volume), scaled by the closure weight w.
KFN VolumeCoeffs volume_add_principled(KG_ARG, VolumeCoeffs v, KVolumeParams p, float w) {
    float density = fmaxf(p.density, 0.0f) * w;
    if (density > CLOSURE_WEIGHT_CUTOFF) {
        vec3 color = v3_clamp_min(p.color, 0.0f);
        v = volume_add_scatter(v, v3_scale(color, density), p.anisotropy);
        vec3 absorption = v3_mul(v3_clamp_min(v3_sub(v3_one(), color), 0.0f),
                                 v3_clamp_min(v3_sub(v3_one(), v3_clamp_min(p.absorption_color, 0.0f)), 0.0f));
        v.sigma_t = v3_add(v.sigma_t, v3_scale(v3_add(color, absorption), density));
    }
    if (p.emission_strength > CLOSURE_WEIGHT_CUTOFF)
        v.emission = v3_add(v.emission, v3_scale(v3_clamp_min(p.emission_color, 0.0f), p.emission_strength * w));
    if (p.blackbody_intensity > CLOSURE_WEIGHT_CUTOFF) {
        float T = fmaxf(p.temperature, 0.0f);
        float T4 = ksqr(ksqr(T));
        float intensity = (5.670373e-8f * 1e-6f / K_PI) * kmix(1.0f, T4, p.blackbody_intensity);
        if (intensity > CLOSURE_WEIGHT_CUTOFF)
            v.emission = v3_add(v.emission, v3_scale(v3_mul(v3_clamp_min(p.blackbody_tint, 0.0f),
                                                            v3_clamp_min(svm_blackbody(kg, T), 0.0f)),
                                                     intensity * w));
    }
    return v;
}

KFN VolumeCoeffs volume_finalize(VolumeCoeffs v) {
    v.g = v.g_weight > 0.0f ? v.g / v.g_weight : 0.0f;
    v.g_weight = 0.0f;
    return v;
}

// Tlender's Fire, Smoke and Explosion volumes (one instruction): the smoke scatters and absorbs like a Principled
// Volume of density x the density grid; the flame grid emits along the preset's ramp (blackbody of a temperature between
// the minimum and the maximum, or a stylized gradient), hot smoke glows by the temperature grid. Without grids (a mesh):
// density 1, no flame, no heat.
KSTRUCT(KFireParams)
struct KFireParams {
    float density;
    vec3 smoke_color;
    float anisotropy;
    vec3 absorption_color;
    float flame_strength;
    vec3 flame_tint;
    float t_min, t_max;
    float glow;
    float shadow;    // gray absorption of the smoke (how dark it is and the shadow it casts), x its density
    float ambient;   // the smoke's own light (keeps it readable in a dark scene), x its color and density
    float from_heat; // density added by the temperature grid: the hot air above the flames shows as smoke
};

KFN vec3 fire_ramp(KG_ARG, int preset, float x, float tmin, float tmax) {
    x = ksaturate(x);
    // natural, hot, explosion: a blackbody that heats up fast (sqrt): the bulk of a flame is orange-yellow, the edge red
    if (preset <= 2) return v3_clamp_min(svm_blackbody(kg, kmix(tmin, tmax, sqrtf(x))), 0.0f);
    vec3 c0 = v3(0.02f, 0.05f, 0.45f), c1 = v3(0.1f, 0.45f, 1.0f), c2 = v3(0.85f, 0.95f, 1.0f); // blue
    if (preset == 4) c0 = v3(0.02f, 0.3f, 0.03f), c1 = v3(0.25f, 1.0f, 0.2f), c2 = v3(0.85f, 1.0f, 0.7f); // green
    if (preset >= 5) c0 = v3(0.25f, 0.02f, 0.4f), c1 = v3(0.75f, 0.2f, 1.0f), c2 = v3(1.0f, 0.85f, 1.0f); // purple
    vec3 c = x < 0.5f ? v3_mix(c0, c1, x * 2.0f) : v3_mix(c1, c2, (x - 0.5f) * 2.0f);
    return v3_scale(c, 1.0f / fmaxf(0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z, 1e-3f)); // luminance 1, as the blackbody
}

KFN VolumeCoeffs volume_add_fire(KG_ARG, VolumeCoeffs v, ShadingData sd, KFireParams p, int preset, float w) {
    float heat = fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_TEMPERATURE, sd.P, 0.0f), 0.0f);
    float grid = fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_DENSITY, sd.P, 1.0f), 0.0f);
    float flame = ksaturate(kgrid_attr_float(kg, sd.object, KGRID_ID_FLAME, sd.P, 0.0f)); // saturated, as Mantaflow's
    // the hot air and the dark of the smoke are around and above the flames, not inside them (they would hide it)
    float outside = ksqr(1.0f - flame);
    float d = fmaxf(p.density, 0.0f) * (grid + fmaxf(p.from_heat, 0.0f) * fmaxf(heat - 0.1f, 0.0f) * outside) * w;
    if (d > CLOSURE_WEIGHT_CUTOFF) {
        vec3 color = v3_clamp_min(p.smoke_color, 0.0f);
        v = volume_add_scatter(v, v3_scale(color, d), p.anisotropy);
        vec3 absorption = v3_mul(v3_clamp_min(v3_sub(v3_one(), color), 0.0f),
                                 v3_clamp_min(v3_sub(v3_one(), v3_clamp_min(p.absorption_color, 0.0f)), 0.0f));
        absorption = v3_add(absorption, v3_splat(fmaxf(p.shadow, 0.0f) * outside));
        v.sigma_t = v3_add(v.sigma_t, v3_scale(v3_add(color, absorption), d));
        if (p.ambient > 0.0f) v.emission = v3_add(v.emission, v3_scale(color, p.ambient * d));
    }
    if (flame > 0.0f && p.flame_strength > 0.0f) {
        vec3 e = v3_mul(fire_ramp(kg, preset, flame, p.t_min, p.t_max), v3_clamp_min(p.flame_tint, 0.0f));
        v.emission = v3_add(v.emission, v3_scale(e, p.flame_strength * flame * flame * w));
    }
    if (p.glow > 0.0f && heat > 0.3f && d > CLOSURE_WEIGHT_CUTOFF) {
        // hot smoke: a blackbody of heat x 1000 K, stronger with the density it has
        float hot = ksqr(fminf(heat, 1.5f) - 0.3f);
        vec3 e = fire_ramp(kg, preset, ksaturate((heat * 1000.0f - p.t_min) / fmaxf(p.t_max - p.t_min, 1.0f)), p.t_min, p.t_max);
        v.emission = v3_add(v.emission, v3_scale(e, p.glow * hot * fminf(d, 4.0f)));
    }
    return v;
}

// --- The interpreter --------------------------------------------------------------------------

KSTRUCT(SvmResult)
struct SvmResult {
    Closure c;
    VolumeCoeffs v;
};

#define SVM_IN_F(i) svm_f(SVM_PASS, kfetch_int(kg, a + (i)))
#define SVM_IN_V(i) svm_v(SVM_PASS, kfetch_int(kg, a + (i)))
#define SVM_OUT_F(i, x) svm_store_f(SVM_PASS, kfetch_int(kg, a + (i)), x)
#define SVM_OUT_V(i, x) svm_store_v(SVM_PASS, kfetch_int(kg, a + (i)), x)

// The node groups this pipeline carries (kernel_svm_types.h): a specialization constant on the GPU, the scene's mask on
// the CPU (render.c), everything elsewhere. A case of a group that is off stops the program.
#ifndef KERNEL_NODE_GROUPS
#define KERNEL_NODE_GROUPS SVMG_ALL
#endif
#define SVM_GROUP(g)                                                                                                   \
    if ((KERNEL_NODE_GROUPS & (g)) == 0u) {                                                                            \
        pc = -1;                                                                                                       \
        break;                                                                                                         \
    }

// Runs the program at pc. volume = false builds the surface closure, true the volume coefficients.
KFN SvmResult svm_eval(KG_ARG, ShadingData sd, int pc, bool volume, bool lobes) {
    SVM_STACK_LOCAL
    SvmResult r;
    r.c = closure_empty_mode(lobes);
    r.v = volume_coeffs_empty();
    vec3 off = v3_zero(); // bump evaluation offset of the position
    for (int guard = 0; guard < 100000; guard++) {
        int op = kfetch_int(kg, pc);
        if (op == SVM_OP_END) break;
        int p0 = kfetch_int(kg, pc + 1), p1 = kfetch_int(kg, pc + 2), p2 = kfetch_int(kg, pc + 3), p3 = kfetch_int(kg, pc + 4);
        int a = pc + SVM_HEADER; // first operand
        switch (op) {
        // --- Closures (operand 0: weight) ---
        case NODE_BSDF_PRINCIPLED: {
            SVM_GROUP(SVMG_PRINCIPLED);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF) {
                KPrincipled p;
                p.base_color = SVM_IN_V(1);
                p.metallic = SVM_IN_F(2);
                p.roughness = SVM_IN_F(3);
                p.ior = SVM_IN_F(4);
                p.alpha = SVM_IN_F(5);
                vec3 N = svm_normal(sd, SVM_IN_V(6));
                p.diffuse_roughness = SVM_IN_F(7);
                p.subsurface_weight = SVM_IN_F(8);
                p.subsurface_radius = SVM_IN_V(9);
                p.subsurface_scale = SVM_IN_F(10);
                p.subsurface_ior = SVM_IN_F(11);
                p.subsurface_anisotropy = SVM_IN_F(12);
                p.subsurface_method = p1;
                p.specular_ior_level = SVM_IN_F(13);
                p.specular_tint = SVM_IN_V(14);
                p.anisotropic = SVM_IN_F(15);
                p.anisotropic_rotation = SVM_IN_F(16);
                vec3 T = SVM_IN_V(17);
                p.transmission_weight = SVM_IN_F(18);
                p.coat_weight = SVM_IN_F(19);
                p.coat_roughness = SVM_IN_F(20);
                p.coat_ior = SVM_IN_F(21);
                p.coat_tint = SVM_IN_V(22);
                vec3 coat_N = svm_normal(sd, SVM_IN_V(23));
                p.sheen_weight = SVM_IN_F(24);
                p.sheen_roughness = SVM_IN_F(25);
                p.sheen_tint = SVM_IN_V(26);
                p.emission_color = SVM_IN_V(27);
                p.emission_strength = SVM_IN_F(28);
                p.thin_film_thickness = SVM_IN_F(29);
                p.thin_film_ior = SVM_IN_F(30);
                p.dispersion_scale = SVM_IN_F(31);
                p.dispersion_abbe = SVM_IN_F(32);
                r.c = closure_add_principled(kg, r.c, p, v3_splat(w), p0 == DIST_MULTI_GGX, sd, N, T, coat_N);
            }
            pc = a + 1 + NIN_BSDF_PRINCIPLED;
            break;
        }
        case NODE_SUBSURFACE_SCATTERING: { // Cycles' svm_node_closure_bsdf BSSRDF: radius x scale, Roughness the entry's
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_subsurface(kg, r.c, v3_splat(w), SVM_IN_V(1), v3_scale(SVM_IN_V(3), SVM_IN_F(2)), SVM_IN_F(4),
                                             SVM_IN_F(5), SVM_IN_F(6), p0, svm_normal(sd, SVM_IN_V(7)));
            pc = a + 1 + NIN_SUBSURFACE_SCATTERING;
            break;
        }
        case NODE_BSDF_DIFFUSE: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_diffuse(kg, r.c, v3_splat(w), SVM_IN_V(1), SVM_IN_F(2), svm_normal(sd, SVM_IN_V(3)));
            pc = a + 1 + NIN_BSDF_DIFFUSE;
            break;
        }
        case NODE_BSDF_GLOSSY: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_glossy(kg, r.c, v3_splat(w), SVM_IN_V(1), SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4),
                                         svm_normal(sd, SVM_IN_V(5)), SVM_IN_V(6), sd.wo, p0 == DIST_MULTI_GGX);
            pc = a + 1 + NIN_BSDF_GLOSSY;
            break;
        }
        case NODE_BSDF_GLASS: { // Blender 5.x: anisotropic, with a thin film (as the Principled's transmission)
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF) {
                vec3 col = v3_clamp_min(SVM_IN_V(1), 0.0f);
                vec3 N = svm_normal(sd, SVM_IN_V(4));
                float ior = fmaxf(SVM_IN_F(3), 1e-5f), film = SVM_IN_F(8);
                if (film > 0.1f) {
                    float cos_no = fmaxf(v3_dot(N, sd.wo), 1e-4f);
                    float film_eta = fmaxf(SVM_IN_F(9), 1e-5f) / (sd.backfacing ? ior : 1.0f);
                    r.c = closure_add_glass_film(kg, r.c, v3_splat(w), col, col, SVM_IN_F(2), ior, N, sd,
                                                 fresnel_thin_film(cos_no, film_eta, sd.backfacing ? 1.0f / ior : ior, film));
                } else {
                    r.c = closure_add_glass_aniso(kg, r.c, v3_splat(w), col, col, SVM_IN_F(2), SVM_IN_F(5), SVM_IN_F(6),
                                                  SVM_IN_V(7), ior, N, sd);
                }
            }
            pc = a + 1 + NIN_BSDF_GLASS;
            break;
        }
        case NODE_BSDF_REFRACTION: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_refraction(kg, r.c, v3_splat(w), v3_clamp_min(SVM_IN_V(1), 0.0f), SVM_IN_F(2), SVM_IN_F(3),
                                             svm_normal(sd, SVM_IN_V(4)), sd);
            pc = a + 1 + NIN_BSDF_REFRACTION;
            break;
        }
        case NODE_BSDF_TOON: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_toon(kg, r.c, v3_scale(v3_clamp_min(SVM_IN_V(1), 0.0f), w), SVM_IN_F(2), SVM_IN_F(3),
                                       svm_normal(sd, SVM_IN_V(4)), p0 == TOON_GLOSSY);
            pc = a + 1 + NIN_BSDF_TOON;
            break;
        }
        case NODE_BSDF_METALLIC: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_metallic(kg, r.c, v3_splat(w), SVM_IN_V(1), SVM_IN_V(2), SVM_IN_V(3), SVM_IN_V(4), SVM_IN_F(5),
                                           SVM_IN_F(6), SVM_IN_F(7), svm_normal(sd, SVM_IN_V(8)), SVM_IN_V(9), sd.wo,
                                           p0 == DIST_MULTI_GGX, p1 == METAL_PHYSICAL);
            pc = a + 1 + NIN_BSDF_METALLIC;
            break;
        }
        case SVM_OP_LAYER: {
            SVM_GROUP(SVMG_BSDF);
            if (p0 == 0) { // the mark: where the closure is now
                int s = kfetch_int(kg, a);
                svm_store_f(SVM_PASS, s, KFLOAT(r.c.n));
                svm_store_v(SVM_PASS, s + 1, r.c.emission);
                svm_store_v(SVM_PASS, s + 4, r.c.transparent);
                svm_store_v(SVM_PASS, s + 7, r.c.albedo);
                pc = a + 1;
            } else {
                if (!volume) {
                    int ma = kfetch_int(kg, a + 2), mb = kfetch_int(kg, a + 3);
                    r.c = closure_layer_apply(kg, r.c, sd, KINT(svm_f(SVM_PASS, ma)), KINT(svm_f(SVM_PASS, mb)), SVM_IN_F(0),
                                              SVM_IN_F(1), svm_v(SVM_PASS, ma + 4), svm_v(SVM_PASS, mb + 1),
                                              svm_v(SVM_PASS, mb + 4), svm_v(SVM_PASS, mb + 7));
                }
                pc = a + 4;
            }
            break;
        }
        case NODE_BSDF_TRANSLUCENT: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_translucent(r.c, v3_scale(v3_saturate(SVM_IN_V(1)), w), svm_normal(sd, SVM_IN_V(2)));
            pc = a + 1 + NIN_BSDF_TRANSLUCENT;
            break;
        }
        case NODE_BSDF_TRANSPARENT: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF) r.c = closure_add_transparent(r.c, v3_scale(v3_saturate(SVM_IN_V(1)), w));
            pc = a + 1 + NIN_BSDF_TRANSPARENT;
            break;
        }
        case NODE_BSDF_SHEEN: {
            SVM_GROUP(SVMG_BSDF);
            float w = SVM_IN_F(0);
            if (!volume && w > CLOSURE_WEIGHT_CUTOFF)
                r.c = closure_add_sheen(kg, r.c, v3_scale(v3_clamp_min(SVM_IN_V(1), 0.0f), w), SVM_IN_F(2),
                                        svm_normal(sd, SVM_IN_V(3)), sd.wo);
            pc = a + 1 + NIN_BSDF_SHEEN;
            break;
        }
        case NODE_BSDF_HAIR_PRINCIPLED: {
            SVM_GROUP(SVMG_HAIR);
            float w = SVM_IN_F(0);
            if (KERNEL_FEATURE_HAIR != 0 && !volume && w > CLOSURE_WEIGHT_CUTOFF) {
                // Cycles' svm: the randomized roughnesses, sigma from the parametrization, the model's lobe
                bool hair = sd.kind == KPRIM_HAIR && sd.info >= 0;
                int rb = kd_int(kg, KD_INFO_OFFSET) + sd.info;
                float random = p2 != 0 ? SVM_IN_F(14) : (hair ? kfetch(kg, rb + KINFO_HAIR_RANDOM) : 0.0f);
                float frr = 1.0f + 2.0f * (random - 0.5f) * SVM_IN_F(13);
                float roughness = SVM_IN_F(7) * frr;
                bool huang = p0 == HAIR_MODEL_HUANG;
                float radial = huang ? roughness : SVM_IN_F(8) * frr;
                vec3 sigma;
                if (p1 == HAIR_PARAM_ABSORPTION) {
                    sigma = SVM_IN_V(5);
                } else if (p1 == HAIR_PARAM_MELANIN) {
                    float melanin = SVM_IN_F(2) * (1.0f + 2.0f * (random - 0.5f) * ksaturate(SVM_IN_F(12)));
                    melanin = -logf(fmaxf(1.0f - melanin, 0.0001f));
                    float redness = SVM_IN_F(3);
                    sigma = v3_add(v3_add(v3_scale(v3(0.506f, 0.841f, 1.653f), melanin * (1.0f - redness)),
                                          v3_scale(v3(0.343f, 0.733f, 1.924f), melanin * redness)),
                                   hair_sigma_from_reflectance(SVM_IN_V(4), radial));
                } else {
                    sigma = hair_sigma_from_reflectance(SVM_IN_V(1), radial);
                }
                if (!huang) {
                    Lobe l = hair_lobe_chiang(v3_splat(w), sigma, roughness, radial, SVM_IN_F(9), SVM_IN_F(11), SVM_IN_F(10), sd);
                    r.c = closure_push(r.c, l, chiang_albedo(l, sd.wo));
                } else {
                    // near field for camera rays when the fiber is wider than half a pixel (Cycles' pixel coverage)
                    float coverage = 1.0f;
                    vec3 curve_N = sd.N;
                    if (hair) {
                        float rad = kmix(kfetch(kg, rb + KINFO_HAIR_RADIUS_ROOT), kfetch(kg, rb + KINFO_HAIR_RADIUS_TIP), sd.uv.y);
                        if ((sd.path_flag & PATH_CAMERA) != 0 && rad > 0.0f) coverage = 0.5f * sd.footprint / rad;
                        curve_N = kfetch3(kg, rb + KINFO_HAIR_CURVE_NORMAL);
                    }
                    Lobe l = hair_lobe_huang(v3_splat(w), sigma, roughness, SVM_IN_F(11), SVM_IN_F(10), SVM_IN_F(6),
                                             v3(SVM_IN_F(15), SVM_IN_F(16), SVM_IN_F(17)), coverage, curve_N, sd);
                    if (l.type == LOBE_HAIR_HUANG) r.c = closure_push(r.c, l, huang_albedo(l, sd.wo));
                    else r.c = closure_add_transparent(r.c, v3_splat(w)); // past the projected radius
                }
            }
            pc = a + 1 + NIN_BSDF_HAIR_PRINCIPLED;
            break;
        }
        case NODE_BSDF_HAIR: {
            SVM_GROUP(SVMG_HAIR);
            float w = SVM_IN_F(0);
            if (KERNEL_FEATURE_HAIR != 0 && !volume && w > CLOSURE_WEIGHT_CUTOFF) {
                Lobe l = hair_lobe_kk(p0 == 1, v3_scale(v3_clamp_min(SVM_IN_V(1), 0.0f), w), SVM_IN_F(2), SVM_IN_F(3),
                                      SVM_IN_F(4), SVM_IN_V(5), sd.N, sd);
                r.c = closure_push(r.c, l, v3_one());
            }
            pc = a + 1 + NIN_BSDF_HAIR;
            break;
        }
        case NODE_BSDF_HAIR_TOON: {
            SVM_GROUP(SVMG_HAIR);
            float w = SVM_IN_F(0);
            if (KERNEL_FEATURE_HAIR != 0 && !volume && w > CLOSURE_WEIGHT_CUTOFF) {
                bool hair = sd.kind == KPRIM_HAIR;
                float t = hair ? ksaturate(sd.uv.y) : 0.0f;
                vec3 base = v3_mix(SVM_IN_V(1), SVM_IN_V(2), powf(t, fmaxf(SVM_IN_F(3), 1e-3f)));
                vec3 N = svm_normal(sd, SVM_IN_V(6));
                vec3 T = SVM_IN_V(7);
                if (!(v3_dot(T, T) > 1e-12f)) T = hair ? sd.dPdu : v3_cross(N, sd.dPdu);
                T = hair_normalize(v3_sub(T, v3_scale(N, v3_dot(T, N))));
                if (v3_dot(T, T) < 0.5f) T = frame_from_normal(N).t;
                Lobe l = lobe_new(LOBE_HAIR_TOON, v3_splat(w), N);
                l.T = T;
                l.f0 = v3_saturate(base);
                l.f90 = v3_clamp_min(SVM_IN_V(8), 0.0f);
                l.tint_t = v3_clamp_min(SVM_IN_V(11), 0.0f);
                l.alpha_x = SVM_IN_F(9);
                l.alpha_y = SVM_IN_F(12);
                l.eta = SVM_IN_F(10);
                l.energy_scale = SVM_IN_F(13);
                l.g = SVM_IN_F(5);
                l.fresnel = kmaxi(kmini(KINT(SVM_IN_F(4) + 0.5f), 15), 1);
                r.c = closure_push(r.c, l, hair_lobe_albedo(l, sd.wo));
                // the rim glow: the fiber's silhouette on hair (|h| -> 1), grazing angles elsewhere
                float rim = hair ? fabsf(1.0f - 2.0f * sd.uv.x) : 1.0f - fabsf(v3_dot(N, sd.wo));
                float rw = ksaturate(SVM_IN_F(16));
                float rf = rw > 0.0f ? ksmoothstep(1.0f - rw, 1.0f, rim) : 0.0f;
                r.c = closure_add_emission(r.c, v3_scale(v3_clamp_min(SVM_IN_V(14), 0.0f), fmaxf(SVM_IN_F(15), 0.0f) * rf * w));
            }
            pc = a + 1 + NIN_BSDF_HAIR_TOON;
            break;
        }
        case NODE_EMISSION: {
            float w = SVM_IN_F(0);
            if (w > CLOSURE_WEIGHT_CUTOFF) {
                vec3 e = v3_scale(v3_clamp_min(SVM_IN_V(1), 0.0f), SVM_IN_F(2) * w);
                if (volume) r.v.emission = v3_add(r.v.emission, e);
                else r.c = closure_add_emission(r.c, e);
            }
            pc = a + 1 + NIN_EMISSION;
            break;
        }
        case NODE_PRINCIPLED_VOLUME: {
            SVM_GROUP(SVMG_VOLUME);
            float w = SVM_IN_F(0);
            if (volume && w > CLOSURE_WEIGHT_CUTOFF) {
                KVolumeParams p;
                p.color = SVM_IN_V(1);
                p.density = SVM_IN_F(2);
                p.anisotropy = SVM_IN_F(3);
                p.absorption_color = SVM_IN_V(4);
                p.emission_strength = SVM_IN_F(5);
                p.emission_color = SVM_IN_V(6);
                p.blackbody_intensity = SVM_IN_F(7);
                p.blackbody_tint = SVM_IN_V(8);
                p.temperature = SVM_IN_F(9);
                p.density *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_DENSITY, sd.P, 1.0f), 0.0f);
                p.temperature *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_TEMPERATURE, sd.P, 1.0f), 0.0f);
                r.v = volume_add_principled(kg, r.v, p, w);
            }
            pc = a + 1 + NIN_PRINCIPLED_VOLUME;
            break;
        }
        case NODE_VOLUME_ABSORPTION: {
            SVM_GROUP(SVMG_VOLUME);
            float w = SVM_IN_F(0);
            if (volume && w > CLOSURE_WEIGHT_CUTOFF) {
                float density = fmaxf(SVM_IN_F(2), 0.0f) * w;
                r.v.sigma_t = v3_add(r.v.sigma_t, v3_scale(v3_sub(v3_one(), v3_saturate(SVM_IN_V(1))), density));
            }
            pc = a + 1 + NIN_VOLUME_ABSORPTION;
            break;
        }
        case NODE_VOLUME_SCATTER: {
            SVM_GROUP(SVMG_VOLUME);
            float w = SVM_IN_F(0);
            if (volume && w > CLOSURE_WEIGHT_CUTOFF) {
                vec3 s = v3_scale(v3_clamp_min(SVM_IN_V(1), 0.0f), fmaxf(SVM_IN_F(2), 0.0f) * w);
                r.v = volume_add_scatter(r.v, s, SVM_IN_F(3));
                r.v.sigma_t = v3_add(r.v.sigma_t, s);
            }
            pc = a + 1 + NIN_VOLUME_SCATTER;
            break;
        }
        case NODE_VOLUME_FIRE:
        case NODE_VOLUME_SMOKE:
        case NODE_VOLUME_EXPLOSION: {
            SVM_GROUP(SVMG_VOLUME);
            float w = SVM_IN_F(0);
            if (volume && w > CLOSURE_WEIGHT_CUTOFF) {
                KFireParams fp;
                fp.density = SVM_IN_F(1);
                fp.smoke_color = SVM_IN_V(2);
                fp.anisotropy = SVM_IN_F(3);
                fp.absorption_color = SVM_IN_V(4);
                fp.flame_strength = SVM_IN_F(5);
                fp.flame_tint = SVM_IN_V(6);
                fp.t_min = SVM_IN_F(7);
                fp.t_max = SVM_IN_F(8);
                fp.glow = SVM_IN_F(9);
                fp.shadow = SVM_IN_F(10);
                fp.ambient = SVM_IN_F(11);
                fp.from_heat = SVM_IN_F(12);
                r.v = volume_add_fire(kg, r.v, sd, fp, p0, w);
            }
            pc = a + 1 + NIN_VOLUME_FIRE;
            break;
        }
        case SVM_OP_VOLUME_ATTR: {
            SVM_GROUP(SVMG_VOLUME);
            int g = kgrid_find(kg, sd.object, p0);
            vec3 v = g >= 0 ? kgrid_sample(kg, g, v3_add(sd.P, off)) : v3_zero();
            float fac = g >= 0 && kfetch_int(kg, g + KGRID_COMPS) == 3 ? (v.x + v.y + v.z) * (1.0f / 3.0f) : v.x;
            SVM_OUT_V(0, v);
            SVM_OUT_F(1, fac);
            pc = a + 2;
            break;
        }
        case SVM_OP_MIX_WEIGHT: {
            float w = SVM_IN_F(0), fac = ksaturate(SVM_IN_F(1));
            SVM_OUT_F(2, w * (1.0f - fac));
            SVM_OUT_F(3, w * fac);
            pc = a + 4;
            break;
        }
        // --- Implicit inputs and conversions ---
        case SVM_OP_NORMAL: {
            SVM_OUT_V(0, sd.N);
            pc = a + 1;
            break;
        }
        case SVM_OP_TANGENT: {
            SVM_OUT_V(0, svm_tangent(sd));
            pc = a + 1;
            break;
        }
        case SVM_OP_UV: {
            SVM_OUT_V(0, svm_uv(kg, sd, off));
            pc = a + 1;
            break;
        }
        case SVM_OP_GENERATED: {
            SVM_OUT_V(0, svm_generated(kg, sd, off));
            pc = a + 1;
            break;
        }
        case SVM_OP_BUMP_OFFSET: {
            off = svm_bump_offset(sd, p0, kint_as_float(p1));
            pc = a;
            break;
        }
        case SVM_OP_SET_NORMAL: {
            sd.N = SVM_IN_V(0);
            pc = a + 1;
            break;
        }
        case SVM_OP_CONVERT: {
            if (p0 == SVM_CONVERT_COLOR_TO_FLOAT) SVM_OUT_F(1, v3_lum(SVM_IN_V(0)));
            else if (p0 == SVM_CONVERT_VECTOR_TO_FLOAT) SVM_OUT_F(1, v3_avg(SVM_IN_V(0)));
            else SVM_OUT_V(1, v3_splat(SVM_IN_F(0)));
            pc = a + 2;
            break;
        }
        // --- Input ---
        case NODE_TEX_COORD: {
            vec3 P = v3_add(sd.P, off);
            SVM_OUT_V(0, svm_generated(kg, sd, off));
            SVM_OUT_V(1, object_normal_to_local(kg, sd.object, sd.N));
            SVM_OUT_V(2, svm_uv(kg, sd, off));
            SVM_OUT_V(3, object_point(kg, sd.object, KOBJ_ITFM, v3_add(sd.Po, off)));
            // the World: Camera and Window of the direction from the camera, Reflection the incoming direction (Cycles)
            bool bg = sd.kind == KPRIM_BACKGROUND;
            vec3 Pc = bg ? v3_add(P, kd_vec3(kg, KD_CAM_POS)) : P;
            SVM_OUT_V(4, svm_camera_coords(kg, Pc));
            SVM_OUT_V(5, svm_window_coords(kg, Pc));
            SVM_OUT_V(6, bg ? sd.wo : v3_sub(v3_scale(sd.N, 2.0f * v3_dot(sd.N, sd.wo)), sd.wo));
            pc = a + NOUT_TEX_COORD;
            break;
        }
        case NODE_GEOMETRY: {
            SVM_GROUP(SVMG_INPUT);
            SVM_OUT_V(0, v3_add(sd.P, off));
            SVM_OUT_V(1, sd.N);
            SVM_OUT_V(2, svm_tangent(sd));
            SVM_OUT_V(3, sd.Ng);
            SVM_OUT_V(4, sd.wo);
            SVM_OUT_F(5, sd.backfacing ? 1.0f : 0.0f);
            pc = a + NOUT_GEOMETRY;
            break;
        }
        case NODE_OBJECT_INFO: {
            SVM_GROUP(SVMG_INPUT);
            int ob = kd_int(kg, KD_OBJ_OFFSET) + sd.object * KOBJ_SIZE;
            bool has = sd.object >= 0;
            // a particle (its sphere, or a mesh instanced at it) has the color of its record: Color over Life
            bool part = KERNEL_FEATURE_HAIR != 0 && (sd.kind == KPRIM_PARTICLE || sd.kind == KPRIM_PART_MESH) && sd.info >= 0;
            int rb = kd_int(kg, KD_INFO_OFFSET) + sd.info;
            SVM_OUT_V(0, object_location(kg, sd.object));
            SVM_OUT_V(1, part ? kfetch3(kg, rb + KINFO_PART_COLOR) : (has ? kfetch3(kg, ob + KOBJ_COLOR) : v3_one()));
            SVM_OUT_F(2, KFLOAT(kmaxi(sd.object, 0)));
            SVM_OUT_F(3, has ? kfetch(kg, ob + KOBJ_RANDOM) : 0.0f);
            pc = a + NOUT_OBJECT_INFO;
            break;
        }
        case NODE_HAIR_INFO: {
            SVM_GROUP(SVMG_INPUT);
            bool hair = KERNEL_FEATURE_HAIR != 0 && sd.kind == KPRIM_HAIR && sd.info >= 0; // no info without the feature
            int rb = kd_int(kg, KD_INFO_OFFSET) + sd.info;
            float t = ksaturate(sd.uv.y);
            SVM_OUT_F(0, hair ? 1.0f : 0.0f);
            SVM_OUT_F(1, hair ? t : 0.0f);
            SVM_OUT_F(2, hair ? kfetch(kg, rb + KINFO_HAIR_LENGTH) : 0.0f);
            SVM_OUT_F(3, hair ? 2.0f * kmix(kfetch(kg, rb + KINFO_HAIR_RADIUS_ROOT), kfetch(kg, rb + KINFO_HAIR_RADIUS_TIP), t) : 0.0f);
            vec3 tn = v3_zero();
            if (hair) tn = hair_normalize(v3_sub(sd.wo, v3_scale(sd.dPdu, v3_dot(sd.dPdu, sd.wo) / fmaxf(v3_dot(sd.dPdu, sd.dPdu), 1e-20f))));
            SVM_OUT_V(4, tn);
            SVM_OUT_F(5, hair ? kfetch(kg, rb + KINFO_HAIR_RANDOM) : 0.0f);
            SVM_OUT_V(6, hair ? v3(kfetch(kg, rb + KINFO_HAIR_ROOT_UV), kfetch(kg, rb + KINFO_HAIR_ROOT_UV + 1), 0.0f) : v3_zero());
            SVM_OUT_V(7, hair ? kfetch3(kg, rb + KINFO_HAIR_SURFACE_COLOR) : v3_zero());
            pc = a + NOUT_HAIR_INFO;
            break;
        }
        case NODE_PARTICLE_INFO: {
            SVM_GROUP(SVMG_INPUT);
            bool part = KERNEL_FEATURE_HAIR != 0 && (sd.kind == KPRIM_PARTICLE || sd.kind == KPRIM_PART_MESH) && sd.info >= 0;
            int rb = kd_int(kg, KD_INFO_OFFSET) + sd.info;
            SVM_OUT_F(0, part ? kfetch(kg, rb + KINFO_PART_INDEX) : 0.0f);
            SVM_OUT_F(1, part ? kfetch(kg, rb + KINFO_PART_RANDOM) : 0.0f);
            SVM_OUT_F(2, part ? kfetch(kg, rb + KINFO_PART_AGE) : 0.0f);
            SVM_OUT_F(3, part ? kfetch(kg, rb + KINFO_PART_LIFETIME) : 0.0f);
            SVM_OUT_V(4, part ? kfetch3(kg, rb + KINFO_PART_LOCATION) : v3_zero());
            SVM_OUT_F(5, part ? kfetch(kg, rb + KINFO_PART_SIZE) : 0.0f);
            SVM_OUT_V(6, part ? kfetch3(kg, rb + KINFO_PART_VELOCITY) : v3_zero());
            SVM_OUT_V(7, part ? kfetch3(kg, rb + KINFO_PART_ANGULAR) : v3_zero());
            SVM_OUT_V(8, part ? kfetch3(kg, rb + KINFO_PART_COLOR) : v3_one());
            pc = a + NOUT_PARTICLE_INFO;
            break;
        }
        case NODE_FRESNEL: {
            SVM_GROUP(SVMG_INPUT);
            vec3 N = svm_normal(sd, SVM_IN_V(1));
            float eta = fmaxf(SVM_IN_F(0), 1e-5f);
            eta = sd.backfacing ? 1.0f / eta : eta;
            SVM_OUT_F(2, svm_fresnel_cos(v3_dot(sd.wo, N), eta));
            pc = a + NIN_FRESNEL + 1;
            break;
        }
        case NODE_LAYER_WEIGHT: {
            SVM_GROUP(SVMG_INPUT);
            vec3 N = svm_normal(sd, SVM_IN_V(1));
            float blend = SVM_IN_F(0);
            float eta = fmaxf(1.0f - blend, 1e-5f);
            eta = sd.backfacing ? eta : 1.0f / eta;
            SVM_OUT_F(2, svm_fresnel_cos(v3_dot(sd.wo, N), eta));
            float f = fabsf(v3_dot(sd.wo, N));
            if (blend != 0.5f) {
                blend = clampf(blend, 0.0f, 1.0f - 1e-5f);
                blend = blend < 0.5f ? 2.0f * blend : 0.5f / (1.0f - blend);
                f = powf(f, blend);
            }
            SVM_OUT_F(3, 1.0f - f);
            pc = a + NIN_LAYER_WEIGHT + NOUT_LAYER_WEIGHT;
            break;
        }
        case NODE_LIGHT_PATH: {
            SVM_GROUP(SVMG_INPUT);
            int pf = sd.path_flag;
            SVM_OUT_F(0, svm_flag(pf, PATH_CAMERA));
            SVM_OUT_F(1, svm_flag(pf, PATH_SHADOW));
            SVM_OUT_F(2, svm_flag(pf, PATH_DIFFUSE));
            SVM_OUT_F(3, svm_flag(pf, PATH_GLOSSY));
            SVM_OUT_F(4, svm_flag(pf, PATH_SINGULAR));
            SVM_OUT_F(5, svm_flag(pf, PATH_REFLECT));
            SVM_OUT_F(6, svm_flag(pf, PATH_TRANSMIT));
            SVM_OUT_F(7, sd.ray_t);
            SVM_OUT_F(8, KFLOAT(sd.ray_depth));
            SVM_OUT_F(9, KFLOAT(sd.diffuse_depth));
            SVM_OUT_F(10, KFLOAT(sd.glossy_depth));
            SVM_OUT_F(11, KFLOAT(sd.transparent_depth));
            SVM_OUT_F(12, KFLOAT(sd.transmission_depth));
            pc = a + NOUT_LIGHT_PATH;
            break;
        }
        // --- Textures ---
        case NODE_TEX_NOISE: {
            SVM_GROUP(SVMG_NOISE);
            TexResult t = tex_noise(p0 + 1, p1, p2 != 0, SVM_IN_V(0), SVM_IN_F(1), SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4),
                                    SVM_IN_F(5), SVM_IN_F(6), SVM_IN_F(7), SVM_IN_F(8), kfetch_int(kg, a + NIN_TEX_NOISE + 1) >= 0);
            SVM_OUT_F(NIN_TEX_NOISE, t.fac);
            SVM_OUT_V(NIN_TEX_NOISE + 1, t.color);
            pc = a + NIN_TEX_NOISE + NOUT_TEX_NOISE;
            break;
        }
        case NODE_TEX_VORONOI: {
            SVM_GROUP(SVMG_VORONOI);
            TexResult t = tex_voronoi(SVM_IN_V(0), SVM_IN_F(1), SVM_IN_F(2), p0, p1);
            SVM_OUT_F(NIN_TEX_VORONOI, t.fac);
            SVM_OUT_V(NIN_TEX_VORONOI + 1, t.color);
            SVM_OUT_V(NIN_TEX_VORONOI + 2, t.position);
            pc = a + NIN_TEX_VORONOI + NOUT_TEX_VORONOI;
            break;
        }
        case NODE_TEX_CHECKER: {
            SVM_GROUP(SVMG_TEX);
            float f = tex_checker(v3_scale(SVM_IN_V(0), SVM_IN_F(3)));
            SVM_OUT_V(NIN_TEX_CHECKER, f == 1.0f ? SVM_IN_V(1) : SVM_IN_V(2));
            SVM_OUT_F(NIN_TEX_CHECKER + 1, f);
            pc = a + NIN_TEX_CHECKER + NOUT_TEX_CHECKER;
            break;
        }
        case NODE_TEX_GRADIENT: {
            SVM_GROUP(SVMG_TEX);
            float f = ksaturate(tex_gradient(SVM_IN_V(0), p0));
            SVM_OUT_V(NIN_TEX_GRADIENT, v3_splat(f));
            SVM_OUT_F(NIN_TEX_GRADIENT + 1, f);
            pc = a + NIN_TEX_GRADIENT + NOUT_TEX_GRADIENT;
            break;
        }
        case NODE_TEX_WAVE: {
            SVM_GROUP(SVMG_NOISE);
            float f = tex_wave(v3_scale(SVM_IN_V(0), SVM_IN_F(1)), p0, p1, p2, SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4),
                               SVM_IN_F(5), SVM_IN_F(6));
            SVM_OUT_V(NIN_TEX_WAVE, v3_splat(f));
            SVM_OUT_F(NIN_TEX_WAVE + 1, f);
            pc = a + NIN_TEX_WAVE + NOUT_TEX_WAVE;
            break;
        }
        case NODE_TEX_WHITE_NOISE: {
            SVM_GROUP(SVMG_TEX);
            vec3 p = SVM_IN_V(0);
            SVM_OUT_F(NIN_TEX_WHITE_NOISE, hash_float3_to_float(p));
            SVM_OUT_V(NIN_TEX_WHITE_NOISE + 1, hash_float3_to_float3(p));
            pc = a + NIN_TEX_WHITE_NOISE + NOUT_TEX_WHITE_NOISE;
            break;
        }
        case NODE_TEX_IMAGE: {
            SVM_GROUP(SVMG_IMAGE);
            vec3 uv = SVM_IN_V(0);
            KTexel t = image_lookup(kg, p3, uv.x, uv.y, p0, p1, p2);
            SVM_OUT_V(NIN_TEX_IMAGE, t.rgb);
            SVM_OUT_F(NIN_TEX_IMAGE + 1, t.a);
            pc = a + NIN_TEX_IMAGE + NOUT_TEX_IMAGE;
            break;
        }
        case NODE_TEX_ENVIRONMENT: { // Cycles' svm_node_tex_environment
            SVM_GROUP(SVMG_IMAGE);
            vec3 co = v3_safe_normalize(SVM_IN_V(0));
            float2 uv = p1 == ENV_MIRROR_BALL ? direction_to_mirrorball(co) : direction_to_equirectangular(co);
            KTexel t = image_lookup(kg, p3, uv.x, uv.y, p0, p1 == ENV_MIRROR_BALL ? IMAGE_EXT_EXTEND : IMAGE_EXT_REPEAT, p2);
            SVM_OUT_V(NIN_TEX_ENVIRONMENT, t.rgb);
            SVM_OUT_F(NIN_TEX_ENVIRONMENT + 1, t.a);
            pc = a + NIN_TEX_ENVIRONMENT + NOUT_TEX_ENVIRONMENT;
            break;
        }
        // --- The rain (kernel_rain.h) ---
        // Every rain instruction in one case: the GPU inlines each call, so one call of the rain's surface, drops and
        // closure functions here keeps one copy of their code in the program (one per instruction made the kernels
        // much bigger and slower to compile, wave 0.11).
        case NODE_RAIN_INFO:
        case NODE_WET_SURFACE:
        case NODE_TEX_RAIN_DROPS:
        case SVM_OP_RAIN_WET:
        case NODE_WET_SHADER:
        case NODE_SNOW_SHADER:
        case SVM_OP_RAIN_MASK: {
            SVM_GROUP(SVMG_ATTR);
            bool closure_op = op == SVM_OP_RAIN_WET || op == NODE_WET_SHADER || op == NODE_SNOW_SHADER;
            int nops = op == SVM_OP_RAIN_WET ? 0 : op == NODE_WET_SHADER ? 8 : op == NODE_SNOW_SHADER ? 5 : op == SVM_OP_RAIN_MASK ? (p1 == 0 ? 7 : 4)
                     : op == NODE_RAIN_INFO ? NIN_RAIN_INFO + NOUT_RAIN_INFO : op == NODE_WET_SURFACE ? NIN_WET_SURFACE + NOUT_WET_SURFACE
                                                                             : NIN_TEX_RAIN_DROPS + NOUT_TEX_RAIN_DROPS;
            if (closure_op && (volume || !r.c.lobes_enabled)) { // nothing to make wet in a volume or a shadow's closure
                pc = a + nops;
                break;
            }
            int b = kd_int(kg, KD_RAIN_DATA);
            bool rain_on = b > 0 && (kfetch_int(kg, b + RAIN_FLAGS) & RAINF_ON) != 0;
            int flags = rain_on ? kfetch_int(kg, b + RAIN_FLAGS) : 0;
            int attr = op == NODE_RAIN_INFO || op == NODE_WET_SURFACE || op == NODE_TEX_RAIN_DROPS ? p3 : p0;
            bool wet_node = op == NODE_WET_SHADER || (op == SVM_OP_RAIN_MASK && p1 == 0);
            bool snow_node = op == NODE_SNOW_SHADER || (op == SVM_OP_RAIN_MASK && p1 != 0);
            int vb = op == NODE_WET_SHADER || op == NODE_SNOW_SHADER ? 2 : 0; // the Wet / Snow node's first value (after weight, mark)
            bool by_rain = (op == SVM_OP_RAIN_MASK ? p2 : p1) != 0 && rain_on;
            vec3 P = sd.P, N = sd.N;
            float extra = 0.0f;
            if (op == NODE_RAIN_INFO || op == NODE_TEX_RAIN_DROPS) P = v3_add(sd.P, off), N = svm_normal(sd, SVM_IN_V(0));
            if (op == NODE_WET_SURFACE) P = v3_add(sd.P, off), N = svm_normal(sd, SVM_IN_V(2)), extra = SVM_IN_F(4);
            bool need_w = op == NODE_TEX_RAIN_DROPS ? attr >= 0 : (wet_node || snow_node) ? by_rain : true;
            RainSurface w = rain_surface_none(N);
            if (need_w) w = rain_surface_sd(kg, sd, P, N, extra, attr);
            // the drops on the walls and windows, one pattern: the Rain Drops node's, the rain's (wet every material), the Wet node's
            float L = rain_on ? fmaxf(rain_f(kg, b, RAIN_WET), 1e-3f) : 1.0f;
            float dsize = 0.0f, ddens = 0.0f, drun = 0.0f, dspeed = 1.0f, dtrail = 1.0f, dstr = 1.0f, dt = kd_float(kg, KD_SCENE_TIME);
            float wetfac = 0.0f, fac = 1.0f;
            if (op == NODE_TEX_RAIN_DROPS) {
                fac = ksaturate(SVM_IN_F(8));
                dsize = SVM_IN_F(1), ddens = SVM_IN_F(2) * fac, drun = SVM_IN_F(3) * fac, dspeed = SVM_IN_F(4), dtrail = SVM_IN_F(5);
                dstr = SVM_IN_F(6), dt += SVM_IN_F(7);
            } else if (op == SVM_OP_RAIN_WET) {
                float drops = rain_on ? rain_f(kg, b, RAIN_DROPS) : 0.0f;
                if ((flags & RAINF_WET_ALL) != 0 && drops > 0.0f && !w.moving && fabsf(sd.N.z) < 0.92f && w.exposed > 0.0f) {
                    float dk = ksaturate(w.wet / L) * w.exposed;
                    dsize = rain_f(kg, b, RAIN_DROP_SIZE);
                    ddens = (0.35f + 0.4f * drops) * dk;
                    drun = drops * rain_f(kg, b, RAIN_DROP_RUN) * dk;
                    dt = rain_f(kg, b, RAIN_TIME);
                }
            } else if (wet_node) {
                fac = SVM_IN_F(vb);
                float drops = SVM_IN_F(vb + 4);
                wetfac = by_rain ? ksaturate(w.wet / L) * fac : ksaturate(fac);
                float ex = by_rain ? w.exposed : 1.0f;
                if (drops > 0.0f && !w.moving && fabsf(sd.N.z) < 0.92f && ex > 0.0f) {
                    dsize = SVM_IN_F(vb + 5);
                    ddens = (0.35f + 0.4f * drops) * wetfac * ex;
                    drun = drops * (by_rain ? rain_f(kg, b, RAIN_DROP_RUN) : 0.6f) * wetfac * ex;
                    if (by_rain) dt = rain_f(kg, b, RAIN_TIME);
                }
            }
            RainDrops dr;
            dr.height = dr.drops = dr.trail = dr.wet = 0.0f;
            dr.N = w.N;
            if (dsize > 0.0f && (ddens > 0.0f || drun > 0.0f)) dr = rain_drops(P, N, dt, dsize, ddens, drun, dspeed, dtrail, dstr);
            if (op == NODE_RAIN_INFO) {
                SVM_OUT_F(NIN_RAIN_INFO, w.wet);
                SVM_OUT_F(NIN_RAIN_INFO + 1, w.puddle);
                SVM_OUT_F(NIN_RAIN_INFO + 2, w.flow);
                SVM_OUT_F(NIN_RAIN_INFO + 3, w.streak);
                SVM_OUT_F(NIN_RAIN_INFO + 4, w.exposed);
                SVM_OUT_V(NIN_RAIN_INFO + 5, w.N);
            } else if (op == NODE_WET_SURFACE) {
                WetResult o = rain_wet(SVM_IN_V(0), SVM_IN_F(1), SVM_IN_F(3), w, N);
                SVM_OUT_V(NIN_WET_SURFACE, o.color);
                SVM_OUT_F(NIN_WET_SURFACE + 1, o.roughness);
                SVM_OUT_V(NIN_WET_SURFACE + 2, o.N);
                SVM_OUT_F(NIN_WET_SURFACE + 3, o.coat);
                SVM_OUT_F(NIN_WET_SURFACE + 4, o.coat_roughness);
                SVM_OUT_V(NIN_WET_SURFACE + 5, o.coat_N);
                SVM_OUT_F(NIN_WET_SURFACE + 6, w.wet);
                SVM_OUT_F(NIN_WET_SURFACE + 7, w.puddle);
            } else if (op == NODE_TEX_RAIN_DROPS) {
                if (w.moving) { // on a moving object: its own drops and trails (simulated on its surface), not the world's pattern
                    dr.height = dr.drops = w.drops * fac;
                    dr.trail = w.streak * fac;
                    dr.wet = fmaxf(dr.drops, 0.8f * dr.trail);
                    float st = ksaturate(SVM_IN_F(6));
                    dr.N = v3_safe_normalize(v3_add(v3_scale(N, 1.0f - st), v3_scale(w.Nd, st)));
                }
                SVM_OUT_F(NIN_TEX_RAIN_DROPS, dr.height);
                SVM_OUT_F(NIN_TEX_RAIN_DROPS + 1, dr.drops);
                SVM_OUT_F(NIN_TEX_RAIN_DROPS + 2, dr.trail);
                SVM_OUT_F(NIN_TEX_RAIN_DROPS + 3, dr.wet);
                SVM_OUT_V(NIN_TEX_RAIN_DROPS + 4, dr.N);
            } else {
                // the closures and the masks: the wet look and the snow cover
                WetLook lk;
                lk.wet = w.wet / L, lk.puddle = w.puddle, lk.drops = w.moving ? w.drops : dr.wet;
                lk.porosity = 0.5f, lk.rough = 0.05f, lk.film = 1.0f;
                lk.Nw = w.N, lk.Nd = w.moving ? w.Nd : dr.N;
                float cover = w.snow;
                vec3 scol = v3(0.9f, 0.92f, 0.95f);
                bool do_wet = op == SVM_OP_RAIN_WET && (flags & RAINF_WET_ALL) != 0;
                bool do_snow = op == SVM_OP_RAIN_WET && (flags & RAINF_SNOW_ALL) != 0;
                if (op == SVM_OP_RAIN_WET) lk.wet = w.wet; // the rain's own look (its levels as they are)
                if (wet_node) {
                    lk.wet = ksaturate(wetfac);
                    lk.puddle = by_rain ? w.puddle * fac : 0.0f;
                    lk.drops = w.moving && by_rain ? ksaturate(w.drops * SVM_IN_F(vb + 4) * 2.0f) : dr.wet;
                    lk.porosity = SVM_IN_F(vb + 1), lk.rough = SVM_IN_F(vb + 2), lk.film = SVM_IN_F(vb + 3);
                    do_wet = op == NODE_WET_SHADER;
                }
                if (snow_node) {
                    float sf = SVM_IN_F(vb);
                    cover = by_rain && kfetch_int(kg, b + RAIN_KIND) == 1 ? ksaturate(w.snow * sf)
                                                                          : rain_snow_fallback(sd.P, sd.N, sf, SVM_IN_F(vb + 2));
                    if (op == NODE_SNOW_SHADER) scol = v3_saturate(SVM_IN_V(vb + 1));
                    do_snow = op == NODE_SNOW_SHADER;
                }
                int i0 = op == SVM_OP_RAIN_WET || op == SVM_OP_RAIN_MASK ? 0 : KINT(SVM_IN_F(1));
                float weight = op == SVM_OP_RAIN_WET || op == SVM_OP_RAIN_MASK ? 1.0f : SVM_IN_F(0);
                if (do_wet) r.c = rain_wet_lobes(kg, r.c, sd, i0, lk, weight);
                if (do_snow) r.c = rain_snow_lobes(kg, r.c, sd, i0, cover, scol, weight);
                if (op == SVM_OP_RAIN_MASK) SVM_OUT_F(p1 == 0 ? 6 : 3, p1 == 0 ? rain_wet_mask(lk) : cover);
            }
            pc = a + nops;
            break;
        }
        case NODE_TEX_RAIN_RIPPLES: {
            SVM_GROUP(SVMG_ATTR);
            vec3 p = v3_scale(SVM_IN_V(0), SVM_IN_F(2));
            vec3 N = svm_normal(sd, SVM_IN_V(1));
            vec3 g = rain_ripples(p.x, p.y, kd_float(kg, KD_SCENE_TIME), SVM_IN_F(3));
            float k = 0.012f * SVM_IN_F(4) * SVM_IN_F(2);
            SVM_OUT_F(NIN_TEX_RAIN_RIPPLES, 0.5f + 0.5f * g.z);
            SVM_OUT_V(NIN_TEX_RAIN_RIPPLES + 1, v3_safe_normalize(v3_sub(N, v3(g.x * k, g.y * k, 0.0f))));
            pc = a + NIN_TEX_RAIN_RIPPLES + NOUT_TEX_RAIN_RIPPLES;
            break;
        }
        case SVM_OP_CLOSURE_MARK: {
            SVM_GROUP(SVMG_ATTR);
            SVM_OUT_F(0, volume ? 0.0f : KFLOAT(r.c.n));
            pc = a + 1;
            break;
        }
        case NODE_TEX_SKY: { // kernel_sky.h: the baked sky, the discs and the stars
            SVM_GROUP(SVMG_SKY);
            SVM_OUT_V(NIN_TEX_SKY, sky_eval(kg, a + NIN_TEX_SKY + NOUT_TEX_SKY, p0, p1, p2, p3, SVM_IN_V(0), sd.path_flag));
            pc = a + NIN_TEX_SKY + NOUT_TEX_SKY + SKYD_SIZE + p3; // p3: the lightning's block (kernel_storm.h)
            break;
        }
        // --- Color ---
        case NODE_MIX: {
            SVM_GROUP(SVMG_COLOR);
            float fac = SVM_IN_F(0);
            if (p2 != 0) fac = ksaturate(fac);
            if (p0 == MIX_DATA_FLOAT) {
                SVM_OUT_F(NIN_MIX, kmix(SVM_IN_F(1), SVM_IN_F(2), fac));
            } else if (p0 == MIX_DATA_VECTOR) {
                SVM_OUT_V(NIN_MIX + 1, v3_mix(SVM_IN_V(3), SVM_IN_V(4), fac));
            } else {
                vec3 c = svm_mix_color(p1, fac, SVM_IN_V(5), SVM_IN_V(6));
                SVM_OUT_V(NIN_MIX + 2, p3 != 0 ? v3_saturate(c) : c);
            }
            pc = a + NIN_MIX + NOUT_MIX;
            break;
        }
        case NODE_INVERT: {
            SVM_GROUP(SVMG_COLOR);
            vec3 c = SVM_IN_V(1);
            SVM_OUT_V(NIN_INVERT, v3_mix(c, v3_sub(v3_one(), c), SVM_IN_F(0)));
            pc = a + NIN_INVERT + 1;
            break;
        }
        case NODE_HUE_SAT: {
            SVM_GROUP(SVMG_COLOR);
            vec3 in_c = SVM_IN_V(4);
            vec3 hsv = rgb_to_hsv(in_c);
            hsv.x = kfract(hsv.x + SVM_IN_F(0) + 0.5f);
            hsv.y = ksaturate(hsv.y * SVM_IN_F(1));
            hsv.z *= SVM_IN_F(2);
            vec3 c = v3_mix(in_c, hsv_to_rgb(hsv), SVM_IN_F(3));
            SVM_OUT_V(NIN_HUE_SAT, v3_clamp_min(c, 0.0f));
            pc = a + NIN_HUE_SAT + 1;
            break;
        }
        case NODE_BRIGHT_CONTRAST: {
            SVM_GROUP(SVMG_COLOR);
            float bright = SVM_IN_F(1), contrast = SVM_IN_F(2);
            float ka = 1.0f + contrast, kb = bright - contrast * 0.5f;
            SVM_OUT_V(NIN_BRIGHT_CONTRAST, v3_clamp_min(v3_add(v3_scale(SVM_IN_V(0), ka), v3_splat(kb)), 0.0f));
            pc = a + NIN_BRIGHT_CONTRAST + 1;
            break;
        }
        case NODE_GAMMA: {
            SVM_GROUP(SVMG_COLOR);
            vec3 c = SVM_IN_V(0);
            float g = SVM_IN_F(1);
            if (g == 0.0f) c = v3_one();
            else c = v3(c.x > 0.0f ? powf(c.x, g) : c.x, c.y > 0.0f ? powf(c.y, g) : c.y, c.z > 0.0f ? powf(c.z, g) : c.z);
            SVM_OUT_V(NIN_GAMMA, c);
            pc = a + NIN_GAMMA + 1;
            break;
        }
        // --- Converter ---
        case NODE_COLOR_RAMP: {
            SVM_GROUP(SVMG_RAMP);
            // p0: interpolation, p1: stop count; stops (pos, r, g, b, alpha) follow the operands.
            float f = SVM_IN_F(0);
            int n = kmaxi(p1, 1), st = a + 1 + NOUT_COLOR_RAMP;
            int hi = n;
            for (int i = 0; i < RAMP_MAX_STOPS; i++) {
                if (i >= n) break;
                if (hi == n && f < kfetch(kg, st + i * 5)) hi = i;
            }
            if (p0 >= RAMP_BSPLINE && n > 1) {
                RampColor rc = svm_ramp_spline(kg, st, n, hi, f, p0 == RAMP_CARDINAL);
                SVM_OUT_V(1, rc.c);
                SVM_OUT_F(2, rc.a);
            } else {
                int lo = kmaxi(hi - 1, 0);
                hi = kmini(hi, n - 1);
                float t = 0.0f;
                float plo = kfetch(kg, st + lo * 5), phi = kfetch(kg, st + hi * 5);
                if (hi != lo && phi > plo) t = ksaturate((f - plo) / (phi - plo));
                if (p0 == RAMP_CONSTANT) t = 0.0f;
                else if (p0 == RAMP_EASE) t = t * t * (3.0f - 2.0f * t);
                vec3 c = v3_mix(kfetch3(kg, st + lo * 5 + 1), kfetch3(kg, st + hi * 5 + 1), t);
                SVM_OUT_V(1, c);
                SVM_OUT_F(2, kmix(kfetch(kg, st + lo * 5 + 4), kfetch(kg, st + hi * 5 + 4), t));
            }
            pc = st + n * 5;
            break;
        }
        case NODE_MATH: {
            SVM_GROUP(SVMG_MATH);
            float x = svm_math(p0, SVM_IN_F(0), SVM_IN_F(1), SVM_IN_F(2));
            SVM_OUT_F(NIN_MATH, p1 != 0 ? ksaturate(x) : x);
            pc = a + NIN_MATH + 1;
            break;
        }
        case NODE_VECTOR_MATH: {
            SVM_GROUP(SVMG_MATH);
            VMathResult m = svm_vector_math(p0, SVM_IN_V(0), SVM_IN_V(1), SVM_IN_V(2), SVM_IN_F(3));
            SVM_OUT_V(NIN_VECTOR_MATH, m.v);
            SVM_OUT_F(NIN_VECTOR_MATH + 1, m.f);
            pc = a + NIN_VECTOR_MATH + NOUT_VECTOR_MATH;
            break;
        }
        case NODE_MAP_RANGE: {
            SVM_GROUP(SVMG_MATH);
            SVM_OUT_F(NIN_MAP_RANGE, svm_map_range(p0, p1 != 0, SVM_IN_F(0), SVM_IN_F(1), SVM_IN_F(2), SVM_IN_F(3),
                                                   SVM_IN_F(4), SVM_IN_F(5)));
            pc = a + NIN_MAP_RANGE + 1;
            break;
        }
        case NODE_CLAMP: {
            SVM_GROUP(SVMG_MATH);
            float x = SVM_IN_F(0), lo = SVM_IN_F(1), hi = SVM_IN_F(2);
            if (p0 == CLAMP_RANGE && lo > hi) {
                float t = lo;
                lo = hi;
                hi = t;
            }
            SVM_OUT_F(NIN_CLAMP, fminf(fmaxf(x, lo), hi));
            pc = a + NIN_CLAMP + 1;
            break;
        }
        case NODE_SEPARATE_XYZ: {
            SVM_GROUP(SVMG_MATH);
            vec3 v = SVM_IN_V(0);
            SVM_OUT_F(1, v.x);
            SVM_OUT_F(2, v.y);
            SVM_OUT_F(3, v.z);
            pc = a + 1 + NOUT_SEPARATE;
            break;
        }
        case NODE_COMBINE_XYZ: {
            SVM_GROUP(SVMG_MATH);
            SVM_OUT_V(NIN_COMBINE, v3(SVM_IN_F(0), SVM_IN_F(1), SVM_IN_F(2)));
            pc = a + NIN_COMBINE + 1;
            break;
        }
        case NODE_SEPARATE_COLOR: {
            SVM_GROUP(SVMG_COLOR);
            vec3 c = SVM_IN_V(0);
            if (p0 == COLOR_MODE_HSV) c = rgb_to_hsv(c);
            else if (p0 == COLOR_MODE_HSL) c = rgb_to_hsl(c);
            SVM_OUT_F(1, c.x);
            SVM_OUT_F(2, c.y);
            SVM_OUT_F(3, c.z);
            pc = a + 1 + NOUT_SEPARATE;
            break;
        }
        case NODE_COMBINE_COLOR: {
            SVM_GROUP(SVMG_COLOR);
            vec3 c = v3(SVM_IN_F(0), SVM_IN_F(1), SVM_IN_F(2));
            if (p0 == COLOR_MODE_HSV) c = hsv_to_rgb(c);
            else if (p0 == COLOR_MODE_HSL) c = hsl_to_rgb(c);
            SVM_OUT_V(NIN_COMBINE, c);
            pc = a + NIN_COMBINE + 1;
            break;
        }
        case NODE_RGB_TO_BW: {
            SVM_GROUP(SVMG_COLOR);
            SVM_OUT_F(1, v3_lum(SVM_IN_V(0)));
            pc = a + 2;
            break;
        }
        case NODE_BLACKBODY: {
            SVM_GROUP(SVMG_COLOR);
            SVM_OUT_V(1, v3_clamp_min(svm_blackbody(kg, SVM_IN_F(0)), 0.0f));
            pc = a + 2;
            break;
        }
        // --- Vector ---
        case NODE_MAPPING: {
            SVM_GROUP(SVMG_VECTOR);
            SVM_OUT_V(NIN_MAPPING, svm_mapping(p0, SVM_IN_V(0), SVM_IN_V(1), SVM_IN_V(2), SVM_IN_V(3)));
            pc = a + NIN_MAPPING + 1;
            break;
        }
        case NODE_BUMP: {
            SVM_GROUP(SVMG_VECTOR);
            // Operands: strength, distance, height, normal, out normal, height at +T, height at +B.
            vec3 Nin = svm_normal(sd, SVM_IN_V(3));
            float h = SVM_IN_F(2), hx = SVM_IN_F(5), hy = SVM_IN_F(6);
            vec3 dPdx = svm_bump_offset(sd, 1, kint_as_float(p1)), dPdy = svm_bump_offset(sd, 2, kint_as_float(p1));
            vec3 Rx = v3_cross(dPdy, Nin), Ry = v3_cross(Nin, dPdx);
            float det = v3_dot(dPdx, Rx);
            vec3 surfgrad = v3_add(v3_scale(Rx, hx - h), v3_scale(Ry, hy - h));
            float strength = fmaxf(SVM_IN_F(0), 0.0f), dist = SVM_IN_F(1);
            if (p0 != 0) dist = -dist;
            vec3 n = v3_norm(v3_sub(v3_scale(Nin, fabsf(det)), v3_scale(surfgrad, dist * signf(det))));
            n = v3_norm(v3_add(v3_scale(n, strength), v3_scale(Nin, 1.0f - strength)));
            SVM_OUT_V(4, svm_normal(sd, n));
            pc = a + NIN_BUMP + 3;
            break;
        }
        case NODE_NORMAL_MAP: {
            SVM_GROUP(SVMG_VECTOR);
            SVM_OUT_V(NIN_NORMAL_MAP, svm_normal_map(kg, sd, p0, p1 != 0, SVM_IN_F(0), SVM_IN_V(1)));
            pc = a + NIN_NORMAL_MAP + 1;
            break;
        }
        case NODE_VECTOR_ROTATE: {
            SVM_GROUP(SVMG_VECTOR);
            SVM_OUT_V(NIN_VECTOR_ROTATE, svm_vector_rotate(p0, p1 != 0, SVM_IN_V(0), SVM_IN_V(1), SVM_IN_V(2), SVM_IN_F(3),
                                                           SVM_IN_V(4)));
            pc = a + NIN_VECTOR_ROTATE + 1;
            break;
        }
        case NODE_CURVES: {
            SVM_GROUP(SVMG_CURVES);
            // Operands: fac, input (float or vector), output; then min, max and the table.
            int t = a + NIN_CURVES + 1;
            float lo = kfetch(kg, t), range = kfetch(kg, t + 1) - lo;
            float fac = SVM_IN_F(0);
            bool ext = p2 != 0;
            if (p0 == CURVES_FLOAT) {
                float x = SVM_IN_F(1);
                float y = svm_curves_lookup(kg, t + 2, p1, safe_divide(x - lo, range), ext).x;
                SVM_OUT_F(NIN_CURVES, kmix(x, y, fac));
            } else {
                vec3 x = SVM_IN_V(1);
                vec3 rel = v3_scale(v3_sub(x, v3_splat(lo)), safe_divide(1.0f, range));
                vec3 y = v3(svm_curves_lookup(kg, t + 2, p1, rel.x, ext).x, svm_curves_lookup(kg, t + 2, p1, rel.y, ext).y,
                            svm_curves_lookup(kg, t + 2, p1, rel.z, ext).z);
                SVM_OUT_V(NIN_CURVES, v3_mix(x, y, fac));
            }
            pc = t + 2 + p1 * 3;
            break;
        }
        // --- Simulation materials' textures (kernel_svm_sim.h): in the extended modules only (KERNEL_FEATURE_HAIR, the
        // material is flagged KMAT_FLAG_HAIR), so the plain node pipelines do not compile them ---
#if KERNEL_FEATURE_HAIR != 0
        case NODE_TEX_BRICK: {
            SVM_GROUP(SVMG_SIMTEX);
            float2 b = tex_brick(v3_scale(SVM_IN_V(0), SVM_IN_F(4)), SVM_IN_F(5), SVM_IN_F(6), SVM_IN_F(7), SVM_IN_F(8),
                                 SVM_IN_F(9), SVM_IN_F(10), p0, SVM_IN_F(11), p1);
            vec3 c1 = SVM_IN_V(1);
            if (b.y != 1.0f) c1 = v3_mix(c1, SVM_IN_V(2), b.x);
            SVM_OUT_V(NIN_TEX_BRICK, v3_mix(c1, SVM_IN_V(3), b.y));
            SVM_OUT_F(NIN_TEX_BRICK + 1, b.y);
            pc = a + NIN_TEX_BRICK + NOUT_TEX_BRICK;
            break;
        }
        case NODE_TEX_MAGIC: {
            SVM_GROUP(SVMG_SIMTEX);
            vec3 c = tex_magic(v3_scale(SVM_IN_V(0), SVM_IN_F(1)), p0, SVM_IN_F(2));
            SVM_OUT_V(NIN_TEX_MAGIC, c);
            SVM_OUT_F(NIN_TEX_MAGIC + 1, v3_avg(c));
            pc = a + NIN_TEX_MAGIC + NOUT_TEX_MAGIC;
            break;
        }
        case NODE_TEX_WEAVE: {
            SVM_GROUP(SVMG_SIMTEX);
            WeaveResult w = tex_weave(SVM_IN_V(0), p0, SVM_IN_F(1), SVM_IN_F(2), SVM_IN_V(3), SVM_IN_V(4), SVM_IN_F(5), SVM_IN_F(6));
            SVM_OUT_V(NIN_TEX_WEAVE, w.color);
            SVM_OUT_F(NIN_TEX_WEAVE + 1, w.height);
            SVM_OUT_F(NIN_TEX_WEAVE + 2, w.warp);
            pc = a + NIN_TEX_WEAVE + NOUT_TEX_WEAVE;
            break;
        }
        case NODE_TEX_CRACKS: {
            SVM_GROUP(SVMG_SIMTEX);
            CellsResult c = tex_cells(SVM_IN_V(0), p0, SVM_IN_F(1), SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4), SVM_IN_F(5), SVM_IN_F(6), 27 + p1);
            SVM_OUT_F(NIN_TEX_CELLS, c.gap);
            SVM_OUT_F(NIN_TEX_CELLS + 1, c.height);
            SVM_OUT_F(NIN_TEX_CELLS + 2, c.random);
            SVM_OUT_F(NIN_TEX_CELLS + 3, c.dist);
            SVM_OUT_V(NIN_TEX_CELLS + 4, c.rvec);
            pc = a + NIN_TEX_CELLS + NOUT_TEX_CELLS;
            break;
        }
        case NODE_TEX_OCEAN: {
            SVM_GROUP(SVMG_SIMTEX);
            float2 o = tex_ocean(SVM_IN_V(0), SVM_IN_F(1), SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4), SVM_IN_F(5), SVM_IN_F(6), p0 != 0);
            SVM_OUT_F(NIN_TEX_OCEAN, o.x);
            SVM_OUT_F(NIN_TEX_OCEAN + 1, o.y);
            pc = a + NIN_TEX_OCEAN + NOUT_TEX_OCEAN;
            break;
        }
#endif
        case NODE_ATTRIBUTE_READ: {
            SVM_GROUP(SVMG_ATTR);
            // a mesh attribute (render_attr.h): the triangle's three corners, weighted by the point's barycentrics
            vec3 c = v3_zero();
            float alpha = 1.0f; // missing: zeros and alpha 1, as the Attribute node without one
#ifdef KERNEL_ATTR_VARYING // the Material Preview: the drawn corner's values (matpreview.frag)
            {
                vec4 va = KERNEL_ATTR_VARYING(p0);
                c = va.xyz;
                alpha = va.w;
            }
#else
            int tab = kd_int(kg, KD_ATTR_OFFSET);
            int base = tab > 0 && p0 >= 0 && p0 < kfetch_int(kg, tab) ? kfetch_int(kg, tab + 1 + p0) : -1;
            if (base >= 0 && sd.prim >= 0 && sd.prim < kd_int(kg, KD_NUM_TRIS) && (sd.kind == KPRIM_MESH || sd.kind == KPRIM_PART_MESH)) {
                KTriangle tri = fetch_triangle(kg, sd.prim);
                vec3 e1 = v3_sub(tri.p1, tri.p0), e2 = v3_sub(tri.p2, tri.p0), d = v3_sub(v3_add(sd.P, off), tri.p0);
                float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2);
                float d1 = v3_dot(d, e1), d2 = v3_dot(d, e2), den = d11 * d22 - d12 * d12;
                float b1 = den != 0.0f ? (d22 * d1 - d12 * d2) / den : 0.0f, b2 = den != 0.0f ? (d11 * d2 - d12 * d1) / den : 0.0f;
                b1 = ksaturate(b1);
                b2 = ksaturate(fminf(b2, 1.0f - b1));
                int at = base + sd.prim * 12;
                float b0 = 1.0f - b1 - b2;
                c = v3_add(v3_add(v3_scale(kfetch3(kg, at), b0), v3_scale(kfetch3(kg, at + 4), b1)), v3_scale(kfetch3(kg, at + 8), b2));
                alpha = b0 * kfetch(kg, at + 3) + b1 * kfetch(kg, at + 7) + b2 * kfetch(kg, at + 11);
            }
#endif
            SVM_OUT_V(0, c);
            SVM_OUT_V(1, c);
            SVM_OUT_F(2, v3_avg(c));
            SVM_OUT_F(3, alpha);
            pc = a + NOUT_ATTRIBUTE_READ;
            break;
        }
#if KERNEL_FEATURE_HAIR != 0
        case NODE_TEX_FIBERS: {
            SVM_GROUP(SVMG_SIMTEX);
            float2 f = tex_fibers(SVM_IN_V(0), p0, SVM_IN_F(1), SVM_IN_F(2), SVM_IN_F(3), SVM_IN_F(4), SVM_IN_F(5), 3 + p1);
            SVM_OUT_F(NIN_TEX_FIBERS, f.x);
            SVM_OUT_F(NIN_TEX_FIBERS + 1, f.y);
            pc = a + NIN_TEX_FIBERS + NOUT_TEX_FIBERS;
            break;
        }
#endif
        default:
            pc = -1; // corrupt program: stop
            break;
        }
        if (pc < 0) break;
    }
    return r;
}

#undef SVM_IN_F
#undef SVM_IN_V
#undef SVM_OUT_F
#undef SVM_OUT_V

// --- Material entry points --------------------------------------------------------------------

KFN int material_base(KG_ARG, int mat) { return kd_int(kg, KD_MAT_OFFSET) + mat * KMAT_SIZE; }

KFN Closure shader_eval_surface(KG_ARG, ShadingData sd, bool lobes) {
    int b = material_base(kg, sd.mat);
    int flags = kfetch_int(kg, b + KMAT_FLAGS);
    Closure c = closure_empty_mode(lobes);
    if ((flags & KMAT_FLAG_BLACK) != 0) return c;
    if ((flags & KMAT_FLAG_SURFACE) == 0) return closure_add_transparent(c, v3_one());
#if KERNEL_FEATURE_SVM
    int prog = kfetch_int(kg, b + KMAT_SVM_SURFACE);
    if (prog >= 0) return svm_eval(kg, sd, prog, false, lobes).c;
#endif
    KMaterial m = material_fetch(kg, sd.mat);
    return closure_add_principled(kg, c, m.bsdf, v3_one(), (flags & KMAT_FLAG_MULTISCATTER) != 0, sd, sd.N, sd.dPdu,
                                  sd.N);
}

// shader_eval_surface at a site of its own (shadow rays: SVMG_SHADOW, light triangles: SVMG_EMIT): with the site's
// bit off no program reaches it (render.c), and the interpreter is not inlined there.
KFN Closure shader_eval_surface_site(KG_ARG, ShadingData sd, bool lobes, kuint site) {
    int b = material_base(kg, sd.mat);
    int flags = kfetch_int(kg, b + KMAT_FLAGS);
    Closure c = closure_empty_mode(lobes);
    if ((flags & KMAT_FLAG_BLACK) != 0) return c;
    if ((flags & KMAT_FLAG_SURFACE) == 0) return closure_add_transparent(c, v3_one());
#if KERNEL_FEATURE_SVM
    int prog = kfetch_int(kg, b + KMAT_SVM_SURFACE);
    if (prog >= 0 && (KERNEL_NODE_GROUPS & site) != 0u) return svm_eval(kg, sd, prog, false, lobes).c;
#endif
    KMaterial m = material_fetch(kg, sd.mat);
    return closure_add_principled(kg, c, m.bsdf, v3_one(), (flags & KMAT_FLAG_MULTISCATTER) != 0, sd, sd.N, sd.dPdu,
                                  sd.N);
}

// Raw (not finalized) coefficients of one material's volume at sd.P.
KFN VolumeCoeffs shader_eval_volume(KG_ARG, ShadingData sd) {
#if KERNEL_FEATURE_SVM
    int prog = kfetch_int(kg, material_base(kg, sd.mat) + KMAT_SVM_VOLUME);
    if (prog >= 0) return svm_eval(kg, sd, prog, true, false).v;
#endif
    KMaterial m = material_fetch(kg, sd.mat);
    KVolumeParams p = m.vol; // a volume object's grids, as the node program's Principled Volume
    p.density *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_DENSITY, sd.P, 1.0f), 0.0f);
    p.temperature *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_TEMPERATURE, sd.P, 1.0f), 0.0f);
    return volume_add_principled(kg, volume_coeffs_empty(), p, 1.0f);
}

// The single shading point of the state machine path loop (kernel_integrator.h: the GPU modules with nodes and
// volumes): one material at one point, the surface with its lobes
// (the path's own hits), the surface for emission and transparency only (shadow rays, light triangles) or the volume
// coefficients. Every kind runs through the one call to svm_eval below: the driver inlines the node interpreter once
// per call site, and its compile time grows faster than the code (3 surface sites + 4 volume sites took 116 s).
#define SHADE_SURFACE 0
#define SHADE_SURFACE_LOBES 1
#define SHADE_VOLUME 2

KFN SvmResult shade_point(KG_ARG, ShadingData sd, int kind) {
    bool volume = kind == SHADE_VOLUME, lobes = kind == SHADE_SURFACE_LOBES;
    int b = material_base(kg, sd.mat);
    int flags = kfetch_int(kg, b + KMAT_FLAGS);
    SvmResult r;
    r.c = closure_empty_mode(lobes);
    r.v = volume_coeffs_empty();
    if (!volume) {
        if ((flags & KMAT_FLAG_BLACK) != 0) return r;
        if ((flags & KMAT_FLAG_SURFACE) == 0) {
            r.c = closure_add_transparent(r.c, v3_one());
            return r;
        }
    }
#if KERNEL_FEATURE_SVM
    int prog = kfetch_int(kg, b + (volume ? KMAT_SVM_VOLUME : KMAT_SVM_SURFACE));
    if (prog >= 0) return svm_eval(kg, sd, prog, volume, lobes);
#endif
    KMaterial m = material_fetch(kg, sd.mat);
    if (volume) {
        KVolumeParams p = m.vol;
        p.density *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_DENSITY, sd.P, 1.0f), 0.0f);
        p.temperature *= fmaxf(kgrid_attr_float(kg, sd.object, KGRID_ID_TEMPERATURE, sd.P, 1.0f), 0.0f);
        r.v = volume_add_principled(kg, r.v, p, 1.0f);
        return r;
    }
    r.c = closure_add_principled(kg, r.c, m.bsdf, v3_one(), (flags & KMAT_FLAG_MULTISCATTER) != 0, sd, sd.N, sd.dPdu, sd.N);
    return r;
}

#endif
