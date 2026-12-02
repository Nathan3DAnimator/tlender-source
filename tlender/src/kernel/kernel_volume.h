// Volumes: the stack of media a ray is in, their coefficients, distance sampling and transmittance.
//
// Media are entered and left through the faces of meshes whose material has a Volume output
// (front face: enter, back face: leave), plus the optional World volume that fills everything.
// Homogeneous media are integrated analytically in one step; media whose coefficients vary in
// space are ray marched with a jittered step (KD_VOL_STEP), coefficients constant inside a step.
// Distances are sampled in one color channel and weighted with the one-sample MIS over the three
// channels (Cycles' "spectral MIS"), so colored media do not produce fireflies.
#ifndef KERNEL_VOLUME_H
#define KERNEL_VOLUME_H

#include "kernel_svm.h"

KFN VolumeStack volume_stack_empty() {
    VolumeStack vs;
    for (int i = 0; i < VSTACK_SIZE; i++) {
        vs.mat[i] = -1;
        vs.obj[i] = -1;
    }
    vs.n = 0;
    return vs;
}

KFN int volume_stack_find(VolumeStack vs, int mat, int obj) {
    for (int i = 0; i < VSTACK_SIZE; i++) {
        if (i >= vs.n) break;
        if (vs.mat[i] == mat && vs.obj[i] == obj) return i;
    }
    return -1;
}

// The stack on the other side of the surface at sd (entering or leaving its volume).
KFN VolumeStack volume_stack_cross(KG_ARG, VolumeStack vs, ShadingData sd) {
    if ((material_flags(kg, sd.mat) & KMAT_FLAG_VOLUME) == 0) return vs;
    int at = volume_stack_find(vs, sd.mat, sd.object);
    if (!sd.backfacing) {
        if (at < 0 && vs.n < VSTACK_SIZE) {
            for (int i = 0; i < VSTACK_SIZE; i++)
                if (i == vs.n) {
                    vs.mat[i] = sd.mat;
                    vs.obj[i] = sd.object;
                }
            vs.n += 1;
        }
    } else if (at >= 0) {
        for (int i = 0; i < VSTACK_SIZE - 1; i++)
            if (i >= at) {
                vs.mat[i] = vs.mat[i + 1];
                vs.obj[i] = vs.obj[i + 1];
            }
        vs.n -= 1;
        for (int i = 0; i < VSTACK_SIZE; i++)
            if (i >= vs.n) {
                vs.mat[i] = -1;
                vs.obj[i] = -1;
            }
    }
    return vs;
}

// Medium for a direction leaving the surface at sd: the ray's own one on the viewer's side.
KFN VolumeStack volume_stack_for_dir(KG_ARG, VolumeStack vs, ShadingData sd, vec3 wi) {
    return v3_dot(wi, sd.Ng) > 0.0f ? vs : volume_stack_cross(kg, vs, sd);
}

KFN bool volume_present(KG_ARG, VolumeStack vs) { return vs.n > 0 || kd_int(kg, KD_WORLD_VOLUME) >= 0; }

KFN bool volume_heterogeneous(KG_ARG, VolumeStack vs) {
    int wv = kd_int(kg, KD_WORLD_VOLUME);
    bool het = wv >= 0 && (material_flags(kg, wv) & KMAT_FLAG_VOLUME_HETERO) != 0;
    for (int i = 0; i < VSTACK_SIZE; i++) {
        if (i >= vs.n) break;
        if ((material_flags(kg, vs.mat[i]) & KMAT_FLAG_VOLUME_HETERO) != 0) het = true;
    }
    return het;
}

// S35, motion blur of volumes: the medium of a volume object with a "velocity" grid (m/s, the object's space) is read
// where its content was mb_vel_seconds ago: one backward step along the velocity at P (the gas moves, the box stays).
// Without the option (KD_MB_VEL_* 0) or without the grid: P.
#ifndef KERNEL_MB_VEL_SECONDS
#define KERNEL_MB_VEL_SECONDS
KFN float mb_vel_seconds(KG_ARG) {
    float span = kd_float(kg, KD_MB_VEL_SPAN);
    return kd_float(kg, KD_MB_VEL_BASE) + (span != 0.0f ? ktime(kg) * span : 0.0f);
}
#endif
KFN vec3 vol_motion_point(KG_ARG, int object, vec3 P) {
    if (object < 0) return P;
    float sec = mb_vel_seconds(kg);
    if (sec == 0.0f) return P;
    int g = kgrid_find(kg, object, KGRID_ID_VELOCITY);
    if (g < 0) return P;
    if (kfetch_int(kg, g + KGRID_COMPS) != 3) return P;
    vec3 v = kgrid_sample(kg, g, P);
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_TFM;
    vec3 w = v3(kfetch(kg, b) * v.x + kfetch(kg, b + 1) * v.y + kfetch(kg, b + 2) * v.z,
                kfetch(kg, b + 4) * v.x + kfetch(kg, b + 5) * v.y + kfetch(kg, b + 6) * v.z,
                kfetch(kg, b + 8) * v.x + kfetch(kg, b + 9) * v.y + kfetch(kg, b + 10) * v.z);
    return v3_madd(P, w, -sec);
}

// Sum of the coefficients of every medium in the stack (and the World's) at P.
KFN VolumeCoeffs volume_coeffs_at(KG_ARG, VolumeStack vs, vec3 P, vec3 d) {
    ShadingData sd;
    sd.P = P;
    sd.Ng = v3_neg(d);
    sd.N = sd.Ng;
    sd.wo = sd.Ng;
    sd.dPdu = frame_from_normal(sd.N).t;
    sd.uv = make_float2(0.0f, 0.0f);
    sd.generated = P;
    sd.Po = P;
    sd.backfacing = false;
    sd.prim = -1;
    sd.light = -1;
    sd.ray_t = 0.0f;
    sd.dudP = v3_zero();
    sd.dvdP = v3_zero();
    sd.footprint = 0.0f;
    sd.path_flag = PATH_VOLUME;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    VolumeCoeffs v = volume_coeffs_empty();
    int wv = kd_int(kg, KD_WORLD_VOLUME);
    int n = vs.n + (wv >= 0 ? 1 : 0);
    for (int i = 0; i <= VSTACK_SIZE; i++) { // one evaluation site: index vs.n is the World
        if (i >= n) break;
        bool world = i == vs.n;
        int mat = wv, obj = -1;
        for (int k = 0; k < VSTACK_SIZE; k++)
            if (k == i) {
                mat = vs.mat[k];
                obj = vs.obj[k];
            }
        if (world) {
            mat = wv;
            obj = -1;
        }
        sd.mat = mat;
        sd.object = obj;
        sd.P = vol_motion_point(kg, obj, P);
        sd.generated = sd.P;
        sd.Po = sd.P;
        VolumeCoeffs e = shader_eval_volume(kg, sd);
        v.sigma_s = v3_add(v.sigma_s, e.sigma_s);
        v.sigma_t = v3_add(v.sigma_t, e.sigma_t);
        v.emission = v3_add(v.emission, e.emission);
        v.g += e.g;
        v.g_weight += e.g_weight;
    }
    v = volume_finalize(v);
    v.sigma_t = v3_max(v.sigma_t, v.sigma_s); // extinction includes scattering
    return v;
}

// --- Henyey-Greenstein phase function ---------------------------------------------------

// cos_theta: cosine between the propagation direction and the scattered direction.
KFN float phase_hg(float cos_theta, float g) {
    float d = 1.0f + g * g - 2.0f * g * cos_theta;
    return (1.0f - g * g) / (4.0f * K_PI * d * sqrtf(fmaxf(d, 1e-12f)));
}

KFN vec3 phase_hg_sample(vec3 d, float g, float2 u) {
    float c;
    if (fabsf(g) < 1e-3f) {
        c = 1.0f - 2.0f * u.x;
    } else {
        float k = (1.0f - g * g) / (1.0f - g + 2.0f * g * u.x);
        c = (1.0f + g * g - k * k) / (2.0f * g);
    }
    c = clampf(c, -1.0f, 1.0f);
    float s = ksafe_sqrt(1.0f - c * c), phi = K_2PI * u.y;
    return frame_to_world(frame_from_normal(d), v3(s * cosf(phi), s * sinf(phi), c));
}

// --- Integration along a ray segment ---------------------------------------------------------

KSTRUCT(VolumeSegment)
struct VolumeSegment {
    bool scattered;
    float t;      // scattering distance
    vec3 weight;  // throughput factor: scattering at t, or passing the whole segment
    vec3 L;       // emission collected along the segment (to be multiplied by the throughput)
    vec3 albedo;  // single scattering albedo at t (denoiser guide)
    float g;      // phase anisotropy at t
};

// Channel selection probabilities, proportional to the path throughput.
KFN vec3 volume_channel_pdf(vec3 T) {
    vec3 a = v3_abs(T);
    float s = a.x + a.y + a.z;
    return s > 0.0f ? v3_scale(a, 1.0f / s) : v3_splat(1.0f / 3.0f);
}

KFN vec3 v3_exp_neg(vec3 tau) { return v3(expf(-tau.x), expf(-tau.y), expf(-tau.z)); }

KFN float volume_emission_factor(float sigma, float len) {
    if (sigma > 1e-7f) return (1.0f - expf(-sigma * len)) / sigma;
    return len < 1e20f ? len : 0.0f;
}

KFN int volume_steps(KG_ARG, bool hetero, float len) {
    if (!hetero) return 1;
    float step = fmaxf(kd_float(kg, KD_VOL_STEP), 1e-5f);
    int maxs = kmaxi(kd_int(kg, KD_VOL_MAX_STEPS), 1);
    return kmaxi(1, kmini(KINT(ceilf(len / step)), maxs));
}

// Samples a scattering distance in [0, tmax) (tmax may be K_INF). u.x: distance, u.y: channel,
// u_jitter: position of the coefficient lookups inside each marching step.
KFN VolumeSegment volume_integrate(KG_ARG, VolumeStack vs, vec3 o, vec3 d, float tmax, vec3 T, float2 u, float u_jitter) {
    VolumeSegment seg;
    seg.scattered = false;
    seg.t = tmax;
    seg.weight = v3_one();
    seg.L = v3_zero();
    seg.albedo = v3_zero();
    seg.g = 0.0f;
    bool hetero = volume_heterogeneous(kg, vs);
    float len = tmax;
    if (hetero && len > 1e4f) len = 1e4f; // marching needs an end
    int steps = volume_steps(kg, hetero, len);
    float h = len / KFLOAT(steps);
    vec3 pc = volume_channel_pdf(T);
    int ch = u.y < pc.x ? 0 : (u.y < pc.x + pc.y ? 1 : 2);
    float target = -logf(fmaxf(1.0f - u.x, 1e-12f)); // optical depth where the sample scatters
    // tau: optical depth so far (transmittance); tau_s: the part over steps that can scatter. Steps
    // without scattering only attenuate (no distance sampling there), so absorption is noise free.
    vec3 tau = v3_zero(), tau_s = v3_zero();
    int maxs = kmaxi(kd_int(kg, KD_VOL_MAX_STEPS), 1);
    for (int i = 0; i < 4096; i++) {
        if (i >= steps || i >= maxs) break;
        float t0 = KFLOAT(i) * h;
        float tl = hetero ? t0 + h * u_jitter : fminf(t0, 1e3f);
        VolumeCoeffs v = volume_coeffs_at(kg, vs, v3_add(o, v3_scale(d, tl)), d);
        vec3 st = v.sigma_t;
        vec3 tr0 = v3_exp_neg(tau);
        if (!v3_is_zero(v.emission))
            seg.L = v3_add(seg.L, v3_mul(v3_mul(tr0, v.emission),
                                         v3(volume_emission_factor(st.x, h), volume_emission_factor(st.y, h),
                                            volume_emission_factor(st.z, h))));
        bool scatters = !v3_is_zero(v.sigma_s);
        float sc = v3_get(st, ch), tc = v3_get(tau_s, ch);
        if (scatters && sc > 0.0f && target - tc < sc * h) {
            float dt = (target - tc) / sc;
            vec3 tr = v3_exp_neg(v3_add(tau, v3_scale(st, dt)));
            float pdf = v3_dot(pc, v3_mul(st, v3_exp_neg(v3_add(tau_s, v3_scale(st, dt)))));
            seg.scattered = true;
            seg.t = t0 + dt;
            seg.weight = pdf > 0.0f ? v3_scale(v3_mul(v.sigma_s, tr), 1.0f / pdf) : v3_zero();
            seg.albedo = v3_safe_div(v.sigma_s, st);
            seg.g = v.g;
            return seg;
        }
        tau = v3_add(tau, v3_scale(st, h));
        if (scatters) tau_s = v3_add(tau_s, v3_scale(st, h));
    }
    vec3 tr = v3_exp_neg(tau);
    float pno = v3_dot(pc, v3_exp_neg(tau_s));
    seg.weight = pno > 0.0f ? v3_scale(tr, 1.0f / pno) : v3_zero();
    return seg;
}

// Transmittance through the media of vs over [0, dist).
KFN vec3 volume_transmittance(KG_ARG, VolumeStack vs, vec3 o, vec3 d, float dist, float u_jitter) {
    bool hetero = volume_heterogeneous(kg, vs);
    float len = dist;
    if (hetero && len > 1e4f) len = 1e4f;
    int steps = volume_steps(kg, hetero, len);
    float h = len / KFLOAT(steps);
    vec3 tau = v3_zero();
    int maxs = kmaxi(kd_int(kg, KD_VOL_MAX_STEPS), 1);
    for (int i = 0; i < 4096; i++) {
        if (i >= steps || i >= maxs) break;
        float t0 = KFLOAT(i) * h;
        float tl = hetero ? t0 + h * u_jitter : fminf(t0, 1e3f);
        VolumeCoeffs v = volume_coeffs_at(kg, vs, v3_add(o, v3_scale(d, tl)), d);
        tau = v3_add(tau, v3_scale(v.sigma_t, h));
    }
    return v3_exp_neg(tau);
}

// --- The same two marches as a state machine (the path loop of the GPU modules with nodes and volumes) ---------
// volume_integrate and volume_transmittance one medium at a time: the integrator asks for the coefficients of medium k
// at the current point (vm_shading, shade_point(SHADE_VOLUME)), hands them back (vm_feed) and the march moves on to the
// next medium, step or end. Same steps, same sums in the same order, so the same result as the functions above.
KSTRUCT(VolMarch)
struct VolMarch {
    VolumeStack vs;
    vec3 o, d;
    bool integrate; // volume_integrate (distance sampling) or volume_transmittance
    bool hetero, done;
    float h, u_jitter;
    int steps, maxs, i; // marching steps, current step
    int k, n;           // medium being evaluated at the current point, media there (the World is the last)
    VolumeCoeffs acc;   // coefficients at the current point so far
    vec3 tau, tau_s, pc;
    int ch;
    float target;
    VolumeSegment seg; // integrate: the result
};

KFN VolMarch vm_point(KG_ARG, VolMarch m) {
    m.k = 0;
    m.acc = volume_coeffs_empty();
    return m;
}

KFN VolMarch vm_begin(KG_ARG, VolumeStack vs, vec3 o, vec3 d, float tmax, bool integrate, vec3 T, float2 u, float u_jitter) {
    VolMarch m;
    m.vs = vs;
    m.o = o;
    m.d = d;
    m.integrate = integrate;
    m.u_jitter = u_jitter;
    m.seg.scattered = false;
    m.seg.t = tmax;
    m.seg.weight = v3_one();
    m.seg.L = v3_zero();
    m.seg.albedo = v3_zero();
    m.seg.g = 0.0f;
    m.hetero = volume_heterogeneous(kg, vs);
    float len = tmax;
    if (m.hetero && len > 1e4f) len = 1e4f; // marching needs an end
    m.steps = volume_steps(kg, m.hetero, len);
    m.h = len / KFLOAT(m.steps);
    m.pc = volume_channel_pdf(T);
    m.ch = u.y < m.pc.x ? 0 : (u.y < m.pc.x + m.pc.y ? 1 : 2);
    m.target = -logf(fmaxf(1.0f - u.x, 1e-12f));
    m.tau = v3_zero();
    m.tau_s = v3_zero();
    m.maxs = kmaxi(kd_int(kg, KD_VOL_MAX_STEPS), 1);
    m.i = 0;
    m.n = vs.n + (kd_int(kg, KD_WORLD_VOLUME) >= 0 ? 1 : 0);
    m.done = false;
    return vm_point(kg, m);
}

// The point medium k is evaluated at (volume_coeffs_at's ShadingData).
KFN ShadingData vm_shading(KG_ARG, VolMarch m) {
    float t0 = KFLOAT(m.i) * m.h;
    float tl = m.hetero ? t0 + m.h * m.u_jitter : fminf(t0, 1e3f);
    vec3 P = v3_add(m.o, v3_scale(m.d, tl));
    ShadingData sd;
    sd.P = P;
    sd.Ng = v3_neg(m.d);
    sd.N = sd.Ng;
    sd.wo = sd.Ng;
    sd.dPdu = frame_from_normal(sd.N).t;
    sd.uv = make_float2(0.0f, 0.0f);
    sd.generated = P;
    sd.Po = P;
    sd.backfacing = false;
    sd.prim = -1;
    sd.light = -1;
    sd.info = -1;
    sd.kind = KPRIM_MESH;
    sd.ray_t = 0.0f;
    sd.dudP = v3_zero();
    sd.dvdP = v3_zero();
    sd.footprint = 0.0f;
    sd.path_flag = PATH_VOLUME;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    int wv = kd_int(kg, KD_WORLD_VOLUME);
    int mat = wv, obj = -1;
    for (int k = 0; k < VSTACK_SIZE; k++)
        if (k == m.k && k < m.vs.n) {
            mat = m.vs.mat[k];
            obj = m.vs.obj[k];
        }
    sd.mat = mat;
    sd.object = obj;
    sd.P = vol_motion_point(kg, obj, P);
    sd.generated = sd.P;
    sd.Po = sd.P;
    return sd;
}

// The coefficients of medium k: on to the next medium, or the step with all of them, then the next step or the end.
KFN VolMarch vm_feed(KG_ARG, VolMarch m, VolumeCoeffs e) {
    m.acc.sigma_s = v3_add(m.acc.sigma_s, e.sigma_s);
    m.acc.sigma_t = v3_add(m.acc.sigma_t, e.sigma_t);
    m.acc.emission = v3_add(m.acc.emission, e.emission);
    m.acc.g += e.g;
    m.acc.g_weight += e.g_weight;
    m.k += 1;
    if (m.k < m.n) return m;
    VolumeCoeffs v = volume_finalize(m.acc);
    v.sigma_t = v3_max(v.sigma_t, v.sigma_s); // extinction includes scattering
    float h = m.h;
    if (!m.integrate) {
        m.tau = v3_add(m.tau, v3_scale(v.sigma_t, h));
    } else {
        float t0 = KFLOAT(m.i) * h;
        vec3 st = v.sigma_t;
        vec3 tr0 = v3_exp_neg(m.tau);
        if (!v3_is_zero(v.emission))
            m.seg.L = v3_add(m.seg.L, v3_mul(v3_mul(tr0, v.emission),
                                             v3(volume_emission_factor(st.x, h), volume_emission_factor(st.y, h),
                                                volume_emission_factor(st.z, h))));
        bool scatters = !v3_is_zero(v.sigma_s);
        float sc = v3_get(st, m.ch), tc = v3_get(m.tau_s, m.ch);
        if (scatters && sc > 0.0f && m.target - tc < sc * h) {
            float dt = (m.target - tc) / sc;
            vec3 tr = v3_exp_neg(v3_add(m.tau, v3_scale(st, dt)));
            float pdf = v3_dot(m.pc, v3_mul(st, v3_exp_neg(v3_add(m.tau_s, v3_scale(st, dt)))));
            m.seg.scattered = true;
            m.seg.t = t0 + dt;
            m.seg.weight = pdf > 0.0f ? v3_scale(v3_mul(v.sigma_s, tr), 1.0f / pdf) : v3_zero();
            m.seg.albedo = v3_safe_div(v.sigma_s, st);
            m.seg.g = v.g;
            m.done = true;
            return m;
        }
        m.tau = v3_add(m.tau, v3_scale(st, h));
        if (scatters) m.tau_s = v3_add(m.tau_s, v3_scale(st, h));
    }
    m.i += 1;
    if (m.i >= m.steps || m.i >= m.maxs || m.i >= 4096) {
        if (m.integrate) {
            vec3 tr = v3_exp_neg(m.tau);
            float pno = v3_dot(m.pc, v3_exp_neg(m.tau_s));
            m.seg.weight = pno > 0.0f ? v3_scale(tr, 1.0f / pno) : v3_zero();
        }
        m.done = true;
        return m;
    }
    return vm_point(kg, m);
}

KFN vec3 vm_transmittance(VolMarch m) { return v3_exp_neg(m.tau); }

#endif
