// The sky instruction (NODE_TEX_SKY: Blender's Sky Texture and Tlender's Sky node; sky.h): the baked atmosphere (and
// clouds) of the upper hemisphere from an image, Blender's black ground fade below the horizon, and what an image can't
// keep sharp drawn analytically: the sun's disc (Cycles' sky_radiance_nishita: interpolated between its bottom and top
// radiance, limb darkening), the moon (a sphere lit by the sun: its phase follows the geometry) and the stars (a jittered
// grid on the sphere). The clouds' transmittance (a second image) hides the discs and the stars behind them.
//
// Instruction: [NODE_TEX_SKY, flags (SKYF_*), sky image, clouds image, n, Vector, Color, SKYD_SIZE floats, n floats of
// lightning (kernel_storm.h)].
#ifndef KERNEL_SKY_H
#define KERNEL_SKY_H

#include "kernel_image.h"
#include "kernel_svm_tex.h"
#include "kernel_world.h"

#include "kernel_sky_types.h"
#include "kernel_storm.h"

// Cycles' precise_angle: accurate for small angles (the discs).
KFN float sky_precise_angle(vec3 a, vec3 b) { return 2.0f * atan2f(v3_len(v3_sub(a, b)), v3_len(v3_add(a, b))); }

KFN float sky_elevation_v(float elevation) { return sqrtf(fmaxf(elevation, 0.0f) * (2.0f * K_1_PI)); }

// A small orthonormal frame around a direction.
KFN vec3 sky_tangent(vec3 n) {
    vec3 t = fabsf(n.z) < 0.999f ? v3(-n.y, n.x, 0.0f) : v3(1.0f, 0.0f, 0.0f);
    return v3_safe_normalize(t);
}

// The moon's surface: maria (the dark basalt plains) and craters by a fixed noise on its sphere (it shows the same face).
KFN float sky_moon_albedo(vec3 n) {
    float m = noise_fbm(v3_scale(n, 2.3f), 3.0f, 0.55f, 2.0f, true);
    float maria = 1.0f - 0.45f * ksmoothstep(0.48f, 0.58f, m);
    float c = noise_fbm(v3_add(v3_scale(n, 9.0f), v3(3.1f, 1.7f, 5.3f)), 2.0f, 0.5f, 2.0f, true);
    return maria * (0.85f + 0.3f * c);
}

// A star at the cell (row, col): its direction, brightness and color; brightness 0 when the cell has none.
KFN vec3 sky_star(KG_ARG, int at, vec3 d) {
    float rows = kfetch(kg, at + SKYD_STAR_ROWS);
    float elev = asinf(clampf(d.z, -1.0f, 1.0f));
    float drow = K_PI / rows;
    float r = floorf((elev + 0.5f * K_PI) / drow);
    float ec = -0.5f * K_PI + (r + 0.5f) * drow;
    float ncol = fmaxf(1.0f, floorf(2.0f * rows * cosf(ec)));
    float phi = atan2f(d.y, d.x) + K_PI;
    float c = floorf(phi * (0.5f * K_1_PI) * ncol);
    kuint h = hash_uint2(KUINT(KINT(r) + 7), KUINT(KINT(c) + 13));
    float u0 = uint_to_float_incl(h);
    if (u0 > kfetch(kg, at + SKYD_STAR_PROB)) return v3_zero();
    kuint h1 = hash_uint1(h), h2 = hash_uint1(h1), h3 = hash_uint1(h2);
    float margin = 0.3f;
    float se = -0.5f * K_PI + (r + margin + (1.0f - 2.0f * margin) * uint_to_float_incl(h1)) * drow;
    float sp = (c + margin + (1.0f - 2.0f * margin) * uint_to_float_incl(h2)) / ncol * (2.0f * K_PI) - K_PI;
    vec3 sd = v3(cosf(se) * cosf(sp), cosf(se) * sinf(sp), sinf(se));
    float ang = sky_precise_angle(d, sd), size = kfetch(kg, at + SKYD_STAR_SIZE);
    if (ang > 3.0f * size) return v3_zero();
    float b = exp2f(-7.0f * uint_to_float_incl(h3)); // magnitudes: a few bright stars, many faint ones
    float t = uint_to_float_incl(hash_uint1(h3));     // color: from orange (cool) to blue-white (hot)
    vec3 col = t < 0.5f ? v3_mix(v3(1.0f, 0.62f, 0.38f), v3(1.0f, 0.95f, 0.88f), 2.0f * t)
                        : v3_mix(v3(1.0f, 0.95f, 0.88f), v3(0.72f, 0.82f, 1.0f), 2.0f * t - 1.0f);
    float x = ang / size;
    return v3_scale(col, kfetch(kg, at + SKYD_STARS) * b * expf(-x * x));
}

// The baked images' (u, v) along d (upper hemisphere). The viewport's moving clouds (SKYF_WARP): baked at another
// time, moved by the wind to now: what is seen along d at the clouds' height was at P + wind * dt then (a flat layer;
// the sky's gradient follows). The point stays on d's own elevation (up to 0.10 the height was divided by max(d.z,
// 0.02): every direction below 1.15 degrees read the row at 1.15 degrees, a smeared band of clouds on the horizon).
KFN float2 sky_image_uv(KG_ARG, int at, int flags, vec3 d) {
    float2 uv = direction_to_equirectangular(d);
    float u = uv.x, v = sky_elevation_v(asinf(clampf(d.z, -1.0f, 1.0f)));
    if ((flags & SKYF_WARP) != 0 && d.z > 1e-4f) {
        float dt = kd_float(kg, KD_SCENE_TIME) - kfetch(kg, at + SKYD_BAKE_TIME);
        float H = kfetch(kg, at + SKYD_CLOUD_H), s = H / d.z;
        vec3 q = v3_safe_normalize(v3(d.x * s + kfetch(kg, at + SKYD_WIND) * dt, d.y * s + kfetch(kg, at + SKYD_WIND + 1) * dt, H));
        u = direction_to_equirectangular(q).x;
        v = sky_elevation_v(asinf(clampf(q.z, -1.0f, 1.0f)));
    }
    return make_float2(u, v);
}

KFN vec3 sky_eval_base(KG_ARG, int at, int flags, int img, int img_clouds, vec3 dir, int path_flag) {
    vec3 d = v3_safe_normalize(dir);
    float2 uv = direction_to_equirectangular(d);
    float elevation = asinf(clampf(d.z, -1.0f, 1.0f));
    vec3 L = v3_zero();
    float trans = 1.0f;
    if (d.z >= 0.0f) {
        float2 iuv = sky_image_uv(kg, at, flags, d);
        float u = iuv.x, v = iuv.y;
        L = image_lookup(kg, img, u, v, IMAGE_INTERP_LINEAR, IMAGE_EXT_EXTEND, 0).rgb;
        if ((flags & SKYF_CLOUDS) != 0) trans = ksaturate(image_lookup(kg, img_clouds, u, v, IMAGE_INTERP_LINEAR, IMAGE_EXT_EXTEND, 0).rgb.x);
    } else if (d.z >= -0.4f) { // Blender's black ground fade
        float fade = 1.0f + d.z * 2.5f;
        fade = fade * fade * fade;
        L = image_lookup(kg, img, uv.x, 0.0f, IMAGE_INTERP_LINEAR, IMAGE_EXT_EXTEND, 0).rgb;
        if ((flags & SKYF_CLOUDS) != 0) {
            // the horizon's row stretched down showed each column's clouds as vertical streaks below the horizon
            // (past the edge of a ground plane): it fades into the row's mean around the sky
            vec3 m = v3_zero();
            for (int k = 0; k < 8; k++) {
                float uk = uv.x + 0.125f * KFLOAT(k);
                uk -= floorf(uk);
                m = v3_add(m, image_lookup(kg, img, uk, 0.0f, IMAGE_INTERP_LINEAR, IMAGE_EXT_EXTEND, 0).rgb);
            }
            L = v3_mix(L, v3_scale(m, 0.125f), ksaturate(-d.z / 0.03f));
        }
        L = v3_scale(L, fade);
    }
    if (d.z < 0.0f) return L;

    // The sun's disc (Cycles' sky_radiance_nishita)
    if ((flags & SKYF_DISC) != 0 && ((flags & SKYF_DISC_CAMERA) == 0 || path_flag == PATH_CAMERA)) {
        vec3 sun = kfetch3(kg, at + SKYD_SUN_DIR);
        float hang = kfetch(kg, at + SKYD_SUN_HALF), sun_elev = kfetch(kg, at + SKYD_SUN_ELEV);
        float ang = sky_precise_angle(d, sun);
        if (ang < hang) {
            vec3 bottom = kfetch3(kg, at + SKYD_SUN_BOTTOM), top = kfetch3(kg, at + SKYD_SUN_TOP);
            vec3 disc = v3_zero();
            if (sun_elev - hang > 0.0f) {
                disc = v3_mix(bottom, top, ksaturate((elevation - sun_elev) / (2.0f * hang) + 0.5f));
            } else if (sun_elev + hang > 0.0f) {
                disc = v3_mix(bottom, top, ksaturate(elevation / (sun_elev + hang)));
            }
            float q = ang / hang;
            disc = v3_scale(disc, 1.0f - 0.6f * (1.0f - sqrtf(fmaxf(1.0f - q * q, 0.0f)))); // limb darkening
            if ((flags & SKYF_CLOUDS) != 0) L = v3_add(L, v3_scale(disc, trans));
            else L = disc; // Blender: the disc replaces the sky
            return L;
        }
    }
    // The moon: a sphere lit by the sun (Lommel-Seeliger, the moon's flat full disc), its phase from the directions
    if ((flags & SKYF_MOON) != 0) {
        vec3 m = kfetch3(kg, at + SKYD_MOON_DIR);
        float hang = kfetch(kg, at + SKYD_MOON_HALF);
        float ang = sky_precise_angle(d, m);
        if (ang < hang) {
            vec3 t = sky_tangent(m), b = v3_cross(m, t);
            vec3 off = v3_sub(d, m);
            float x = v3_dot(off, t) / hang, y = v3_dot(off, b) / hang;
            float z = sqrtf(fmaxf(1.0f - x * x - y * y, 0.0f));
            vec3 n = v3_add(v3_add(v3_scale(t, x), v3_scale(b, y)), v3_scale(m, -z)); // faces the viewer
            float cos_i = v3_dot(n, kfetch3(kg, at + SKYD_SUN_DIR)), cos_e = z;
            float lit = cos_i > 0.0f ? 2.0f * cos_i / (cos_i + cos_e + 1e-4f) : 0.0f;
            float shade = lit + 0.004f; // earthshine on the dark side
            vec3 moon = v3_scale(kfetch3(kg, at + SKYD_MOON_RGB), shade * sky_moon_albedo(v3(x, y, z)));
            return v3_add(v3_scale(L, 1.0f - trans * ksmoothstep(1.0f, 0.97f, ang / hang)), v3_scale(moon, trans));
        }
    }
    if ((flags & SKYF_STARS) != 0 && trans > 0.01f) {
        int r = at + SKYD_STAR_ROT;
        vec3 sd = v3(kfetch(kg, r) * d.x + kfetch(kg, r + 1) * d.y + kfetch(kg, r + 2) * d.z,
                     kfetch(kg, r + 3) * d.x + kfetch(kg, r + 4) * d.y + kfetch(kg, r + 5) * d.z,
                     kfetch(kg, r + 6) * d.x + kfetch(kg, r + 7) * d.y + kfetch(kg, r + 8) * d.z);
        float horizon = ksmoothstep(0.0f, 0.08f, d.z); // extinction near the horizon
        L = v3_add(L, v3_scale(sky_star(kg, at, sd), trans * horizon));
    }
    return L;
}

// The sky and, with a lightning block (nlt floats after the data: storm.h), the lightning. Not in the World's light map
// (path_flag 0: a flash would stay in it) nor for diffuse bounces (the storm's lamps light the scene).
KFN vec3 sky_eval(KG_ARG, int at, int flags, int img, int img_clouds, int nlt, vec3 dir, int path_flag) {
    vec3 L = sky_eval_base(kg, at, flags, img, img_clouds, dir, path_flag);
    if (nlt <= 0 || path_flag == 0 || (path_flag & PATH_DIFFUSE) != 0) return L;
    vec3 d = v3_safe_normalize(dir);
    if (d.z < -0.05f) return L;
    float trans = 1.0f;
    if ((flags & SKYF_CLOUDS) != 0 && d.z >= 0.0f) {
        float2 iuv = sky_image_uv(kg, at, flags, d);
        trans = ksaturate(image_lookup(kg, img_clouds, iuv.x, iuv.y, IMAGE_INTERP_LINEAR, IMAGE_EXT_EXTEND, 0).rgb.x);
    }
    return v3_add(L, storm_lightning(kg, at + SKYD_SIZE, d, trans));
}

#endif
