// Lightning in the sky (wave 0.11, storm.h): the block after the sky instruction's data (kernel_sky_types.h, LTB_* /
// STK_* / SEG_*). Each strike is timed here by KD_SCENE_TIME, so playing the timeline only changes the time (no new
// program): a stepped leader growing down, then return strokes whose light is the frame's mean of their exponential
// glow (the shutter is a frame long: a 100 us peak still lights the frame it falls in), and a continuing current. The
// branches only light with the first stroke (the later ones follow the main channel, as real ones do). A strike lights
// the clouds around the part it is in (a glow inside and below them, by the clouds' transmittance) and, for one from
// cloud to ground, draws its channel. The scene's objects are lit by real lamps the storm moves and dims (storm.c):
// the World's light map leaves lightning out (path_flag 0), so it never freezes a flash into it.
#ifndef KERNEL_STORM_H
#define KERNEL_STORM_H

#include "kernel_sky_types.h"

// The integral over [a, b] (times relative to the pulse's start) of a pulse e^(-t / tau) starting at 0.
KFN float storm_pulse_int(float a, float b, float tau) {
    a = fmaxf(a, 0.0f);
    b = fmaxf(b, 0.0f);
    if (b <= a || tau <= 0.0f) return 0.0f;
    return tau * (expf(-a / tau) - expf(-b / tau));
}

// A strike's light over the window [t - dt/2, t + dt/2] (rel: t minus its start): x the mean of every stroke (and the
// leader's faint glow, the continuing current), y the first stroke's alone (the branches), z how far down the leader
// got (0..1). The same function lights the lamps on the CPU (storm.c).
KFN vec3 storm_flash_terms(float rel, float dt, float leader, float tau, int n, float off0, float off1, float off2, float off3,
                           float off4, float off5, float amp0, float amp1, float amp2, float amp3, float amp4, float amp5,
                           float cc_amp, float cc_tau) {
    float w = fmaxf(dt, 1e-4f);
    float lo = rel - 0.5f * w, hi = rel + 0.5f * w;
    float lead_on = fmaxf(fminf(hi, leader) - fmaxf(lo, 0.0f), 0.0f); // the leader's glow while it comes down
    float sum = 0.04f * lead_on, first = 0.0f, last = leader;
    for (int k = 0; k < STORM_STROKES; k++) {
        if (k >= n) break;
        float off = k == 0 ? off0 : k == 1 ? off1 : k == 2 ? off2 : k == 3 ? off3 : k == 4 ? off4 : off5;
        float amp = k == 0 ? amp0 : k == 1 ? amp1 : k == 2 ? amp2 : k == 3 ? amp3 : k == 4 ? amp4 : amp5;
        float s = leader + off;
        float e = amp * storm_pulse_int(lo - s, hi - s, tau);
        if (k == 0) first = e;
        sum += e;
        last = s;
    }
    sum += cc_amp * storm_pulse_int(lo - last, hi - last, cc_tau);
    float progress = leader > 0.0f ? ksaturate(hi / leader) : 1.0f;
    if (hi < 0.0f) progress = 0.0f;
    return v3(sum / w, first / w, progress);
}

#ifndef STORM_PURE_ONLY // storm.c takes only the formulas above (no kernel globals there)
KFN vec3 storm_strike_flash(KG_ARG, int s, float t, float dt) {
    int o = s + STK_OFF, a = s + STK_AMP;
    return storm_flash_terms(t - kfetch(kg, s + STK_T0), dt, kfetch(kg, s + STK_LEADER), kfetch(kg, s + STK_TAU), KINT(kfetch(kg, s + STK_N)),
                             kfetch(kg, o), kfetch(kg, o + 1), kfetch(kg, o + 2), kfetch(kg, o + 3), kfetch(kg, o + 4), kfetch(kg, o + 5),
                             kfetch(kg, a), kfetch(kg, a + 1), kfetch(kg, a + 2), kfetch(kg, a + 3), kfetch(kg, a + 4), kfetch(kg, a + 5),
                             kfetch(kg, s + STK_CC_AMP), kfetch(kg, s + STK_CC_TAU));
}

// The frame of a gnomonic plane (the same as storm.c's).
KFN vec3 storm_plane_u(vec3 n) {
    vec3 t = fabsf(n.z) < 0.999f ? v3(-n.y, n.x, 0.0f) : v3(1.0f, 0.0f, 0.0f);
    float l = v3_len(t);
    return l > 0.0f ? v3_scale(t, 1.0f / l) : v3(1.0f, 0.0f, 0.0f);
}

// Distance from p to the segment ab (2D).
KFN float storm_seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float ex = bx - ax, ey = by - ay;
    float l2 = ex * ex + ey * ey;
    float h = l2 > 0.0f ? ksaturate(((px - ax) * ex + (py - ay) * ey) / l2) : 0.0f;
    float dx = px - ax - ex * h, dy = py - ay - ey * h;
    return sqrtf(dx * dx + dy * dy);
}

// The lightning seen along d (trans: the clouds' transmittance along it, which the glow lights).
KFN vec3 storm_lightning(KG_ARG, int at, vec3 d, float trans) {
    int n = KINT(kfetch(kg, at + LTB_COUNT));
    float t = kd_float(kg, KD_SCENE_TIME), dt = kfetch(kg, at + LTB_DT), haze = fmaxf(kfetch(kg, at + LTB_HAZE), 1.0f);
    vec3 L = v3_zero();
    int s = at + LTB_HEADER;
    for (int i = 0; i < STORM_KERNEL_STRIKES; i++) {
        if (i >= n) break;
        int nseg = KINT(kfetch(kg, s + STK_NSEG));
        vec3 f = storm_strike_flash(kg, s, t, dt);
        if (f.x > 1e-6f || f.z > 0.0f) {
            vec3 rgb = kfetch3(kg, s + STK_RGB);
            // the clouds lit from inside and below: a bright core and the light spread through the cloud, a little
            // in the clear air (the rain, the haze) around
            vec3 c = kfetch3(kg, s + STK_CENTER);
            float R = fmaxf(kfetch(kg, s + STK_RADIUS), 1.0f);
            float tc = fmaxf(v3_dot(c, d), 0.0f);
            vec3 q = v3_sub(c, v3_scale(d, tc));
            float r2 = v3_dot(q, q) / (R * R);
            float cloud = 1.0f - trans;
            float lit = cloud * (expf(-r2) + 0.3f * expf(-r2 * (1.0f / 9.0f))) + 0.035f * expf(-r2 * (1.0f / 25.0f));
            float lr = fmaxf(fmaxf(rgb.x, rgb.y), fmaxf(rgb.z, 1e-6f));
            L = v3_add(L, v3_scale(rgb, kfetch(kg, s + STK_GLOW) / lr * f.x * lit));
            // the channel (cloud to ground)
            vec3 ax = kfetch3(kg, s + STK_AXIS);
            float cz = v3_dot(d, ax);
            if (KINT(kfetch(kg, s + STK_KIND)) == 0 && nseg > 0 && cz > 0.5f) {
                vec3 tu = storm_plane_u(ax), tv = v3_cross(ax, tu);
                float x = v3_dot(d, tu) / cz, y = v3_dot(d, tv) / cz;
                float w = fmaxf(kfetch(kg, s + STK_WIDTH), 1e-7f), halo = 10.0f * w, m = 6.0f * halo;
                int b = s + STK_BBOX;
                if (x > kfetch(kg, b) - m && x < kfetch(kg, b + 1) + m && y > kfetch(kg, b + 2) - m && y < kfetch(kg, b + 3) + m) {
                    float acc = 0.0f;
                    int g = s + STK_SIZE;
                    for (int k = 0; k < STORM_SEGS; k++) {
                        if (k >= nseg) break;
                        int e = g + k * SEG_SIZE;
                        float info = kfetch(kg, e + 4);
                        float level = floorf(info), arrival = (info - level) / 0.99f;
                        if (arrival > f.z) continue;
                        // the main channel takes every stroke; a branch only the first, fainter by its level, and
                        // everything glows faintly while the leader comes down
                        float bright = level < 0.5f ? f.x : f.y * powf(0.5f, level);
                        if (f.z < 1.0f) bright = fmaxf(bright, 0.04f);
                        if (bright <= 0.0f) continue;
                        float wl = w / (1.0f + 0.5f * level);
                        float dist = storm_seg_dist(x, y, kfetch(kg, e), kfetch(kg, e + 1), kfetch(kg, e + 2), kfetch(kg, e + 3));
                        float core = dist < 4.0f * wl ? expf(-(dist * dist) / (wl * wl)) : 0.0f;
                        float glow = dist < m ? 0.06f * expf(-dist / halo) : 0.0f;
                        acc = fmaxf(acc, bright * (core + glow));
                    }
                    L = v3_add(L, v3_scale(rgb, acc * expf(-kfetch(kg, s + STK_DIST) / haze)));
                }
            }
        }
        s += STK_SIZE + nseg * SEG_SIZE;
    }
    return L;
}

#endif // STORM_PURE_ONLY

#endif
