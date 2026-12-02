// Lights (conventions in kernel_types.h, measured against Cycles in Blender 5.3):
//   point / spot: spheres of radius r (delta lights when r = 0), sampled by the cone they subtend;
//                 spots weight the result by their cone attenuation, seen from the light's center;
//   sun: a cone of directions (delta when the angle is 0), only reached by rays that leave the scene;
//   area: one-sided rectangles (sampled by solid angle, Urena et al. 2013) and disks / ellipses
//         (sampled by area).
// Faces with an emissive material are lights too (KLIGHT_TRIANGLE), sampled uniformly by area; their
// radiance comes from evaluating the material at the sampled point, which the integrator does.
#ifndef KERNEL_LIGHT_H
#define KERNEL_LIGHT_H

#include "kernel_bsdf.h"
#include "kernel_image.h"
#include "kernel_world.h"

// Rectangles seen under a smaller solid angle are sampled by area: the spherical rectangle's
// angle sums lose float precision there.
#define AREA_RECT_MIN_SOLID_ANGLE 1e-2f

KFN float power_heuristic(float a, float b) { return a * a / (a * a + b * b); }

// Cone towards a sphere seen from P: 1 - cos(half angle), computed without cancellation.
KFN float sphere_one_minus_cos(float r2, float d2) {
    float s2 = r2 / d2;
    return s2 / (1.0f + ksafe_sqrt(1.0f - s2));
}

KFN LightSample light_sample_empty() {
    LightSample s;
    s.valid = false;
    s.wi = v3(0.0f, 0.0f, 1.0f);
    s.dist = 0.0f;
    s.L = v3_zero();
    s.pdf = 0.0f;
    s.prim = -1;
    s.u = 0.0f;
    s.v = 0.0f;
    s.Pl = v3_zero();
    return s;
}

KFN LightHit light_hit_empty() {
    LightHit h;
    h.hit = false;
    h.t = 0.0f;
    h.L = v3_zero();
    h.pdf = 0.0f;
    h.Pl = v3_zero();
    return h;
}

// Solid angle pdf of picking the point at distance dist on a triangle seen under cos_l.
KFN float triangle_light_pdf(float area, float dist, float cos_l) {
    return cos_l > 1e-7f && area > 0.0f ? dist * dist / (area * cos_l) : 0.0f;
}

// Spot cone falloff for the unit direction from the light towards the shaded point.
KFN float spot_attenuation(KLight l, vec3 from_light) {
    float c = v3_dot(from_light, l.dir);
    if (l.spot_smooth <= 0.0f) return c > l.cos_half ? 1.0f : 0.0f;
    return ksmoothstep(0.0f, 1.0f, (c - l.cos_half) * l.spot_smooth);
}

KFN float spot_attenuation_at(KLight l, vec3 P) {
    return KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_SPOT ? spot_attenuation(l, v3_norm(v3_sub(P, l.P))) : 1.0f;
}

// --- Rectangles: the spherical rectangle seen from P -----------------------------------------
KSTRUCT(SphRect)
struct SphRect {
    vec3 x, y, z; // local frame: unit edges and the normal pointing away from P
    float x0, y0, x1, y1, z0;
    float b0, b1, k, S; // S: solid angle
};

KFN SphRect sph_rect_init(KLight l, vec3 P) {
    SphRect r;
    float lu = v3_len(l.axis_u), lv = v3_len(l.axis_v);
    r.x = v3_scale(l.axis_u, 1.0f / lu);
    r.y = v3_scale(l.axis_v, 1.0f / lv);
    r.z = v3_cross(r.x, r.y);
    vec3 corner = v3_sub(v3_sub(l.P, v3_scale(l.axis_u, 0.5f)), v3_scale(l.axis_v, 0.5f));
    vec3 dir = v3_sub(corner, P);
    r.z0 = v3_dot(dir, r.z);
    if (r.z0 > 0.0f) {
        r.z = v3_neg(r.z);
        r.z0 = -r.z0;
    }
    r.x0 = v3_dot(dir, r.x);
    r.y0 = v3_dot(dir, r.y);
    r.x1 = r.x0 + lu;
    r.y1 = r.y0 + lv;
    // Normals of the four planes through P and an edge, then the internal angles.
    float z2 = r.z0 * r.z0;
    float n0 = -r.y0 / ksafe_sqrt(z2 + r.y0 * r.y0), n1 = r.x1 / ksafe_sqrt(z2 + r.x1 * r.x1);
    float n2 = r.y1 / ksafe_sqrt(z2 + r.y1 * r.y1), n3 = -r.x0 / ksafe_sqrt(z2 + r.x0 * r.x0);
    float g0 = ksafe_acos(-n0 * n1), g1 = ksafe_acos(-n1 * n2), g2 = ksafe_acos(-n2 * n3), g3 = ksafe_acos(-n3 * n0);
    r.b0 = n0;
    r.b1 = n2;
    r.k = K_2PI - g2 - g3;
    r.S = g0 + g1 - r.k;
    return r;
}

KFN vec3 sph_rect_sample(SphRect r, vec3 P, float2 u) {
    float au = u.x * r.S + r.k;
    float fu = (cosf(au) * r.b0 - r.b1) / sinf(au);
    float cu = clampf(copysignf(1.0f, fu) / sqrtf(fu * fu + r.b0 * r.b0), -1.0f, 1.0f);
    float xu = clampf(-(cu * r.z0) / fmaxf(sqrtf(1.0f - cu * cu), 1e-7f), r.x0, r.x1);
    float d = sqrtf(xu * xu + r.z0 * r.z0);
    float h0 = r.y0 / sqrtf(d * d + r.y0 * r.y0), h1 = r.y1 / sqrtf(d * d + r.y1 * r.y1);
    float hv = h0 + u.y * (h1 - h0), hv2 = hv * hv;
    float yv = hv2 < 1.0f - 1e-6f ? hv * d / sqrtf(1.0f - hv2) : r.y1;
    return v3_add(P, v3_add(v3_add(v3_scale(r.x, xu), v3_scale(r.y, yv)), v3_scale(r.z, r.z0)));
}

// Solid angle pdf of an area light at the point Pl seen from P (shared by sampling and hits).
KFN float area_light_pdf(KLight l, vec3 P, vec3 Pl) {
    if (!l.ellipse) {
        SphRect r = sph_rect_init(l, P);
        if (r.S >= AREA_RECT_MIN_SOLID_ANGLE) return 1.0f / r.S;
    }
    vec3 to = v3_sub(Pl, P);
    float d2 = v3_dot(to, to);
    return triangle_light_pdf(l.area, sqrtf(d2), fabsf(v3_dot(l.dir, to)) / sqrtf(d2));
}

// --- Lighting extras (render_light.c writes them; KD_FLAG_LIGHT_EXTRA) ------------------------------------------------
// IES profiles: Cycles' kernel_ies_interp (bicubic over the profile's angles; symmetric at the poles, wrapped around
// the horizontal circle when the profile covers it), at the direction from the light in its own frame.
KFN float kcubic_interp(float a, float b, float c, float d, float x) {
    return 0.5f * (((d + 3.0f * (b - c) - a) * x + (2.0f * a - 5.0f * b + 4.0f * c - d)) * x + (c - a)) * x + b;
}

KFN float ies_vertical(KG_ARG, int ofs, bool wlow, bool whigh, int v, int vn, float vf, int h) {
    int row = ofs + h * vn;
    float a = v > 0 ? kfetch(kg, row + v - 1) : (wlow ? kfetch(kg, row + 1) : 0.0f);
    float b = kfetch(kg, row + v), c = kfetch(kg, row + v + 1);
    float d = v + 2 < vn ? kfetch(kg, row + v + 2) : (whigh ? kfetch(kg, row + v) : 0.0f);
    return kcubic_interp(a, b, c, d, vf);
}

KFN float kernel_ies_interp(KG_ARG, int ofs, float ha, float va) {
    int hn = kfetch_int(kg, ofs), vn = kfetch_int(kg, ofs + 1);
    int angles = ofs + 2;
    float vlo = kfetch(kg, angles + hn), vhi = kfetch(kg, angles + hn + vn - 1);
    float hlo = kfetch(kg, angles), hhi = kfetch(kg, angles + hn - 1);
    if (va < vlo || va >= vhi || ha < hlo || ha >= hhi) return 0.0f;
    // (Cycles writes 1e-7, under a float ulp at 2 pi; its wrap is on for profiles to 360 degrees: measured)
    bool wrap_h = hlo < 1e-4f && hhi > K_2PI - 1e-4f, wlow = vlo < 1e-4f, whigh = vhi > K_PI - 1e-4f;
    int hi = 0, vi = 0;
    for (int k = 0; k < 4096; k++) {
        if (hi + 2 >= hn || kfetch(kg, angles + hi + 1) >= ha) break;
        hi++;
    }
    for (int k = 0; k < 4096; k++) {
        if (vi + 2 >= vn || kfetch(kg, angles + hn + vi + 1) >= va) break;
        vi++;
    }
    float hf = kinverse_lerp(kfetch(kg, angles + hi), kfetch(kg, angles + hi + 1), ha);
    float vf = kinverse_lerp(kfetch(kg, angles + hn + vi), kfetch(kg, angles + hn + vi + 1), va);
    int data = angles + hn + vn;
    float a = hi > 0 ? ies_vertical(kg, data, wlow, whigh, vi, vn, vf, hi - 1)
                     : (wrap_h ? ies_vertical(kg, data, wlow, whigh, vi, vn, vf, hn - 2) : 0.0f);
    float b = ies_vertical(kg, data, wlow, whigh, vi, vn, vf, hi);
    float c = ies_vertical(kg, data, wlow, whigh, vi, vn, vf, hi + 1);
    float d = hi + 2 < hn ? ies_vertical(kg, data, wlow, whigh, vi, vn, vf, hi + 2)
                          : (wrap_h ? ies_vertical(kg, data, wlow, whigh, vi, vn, vf, 1) : 0.0f);
    return fmaxf(kcubic_interp(a, b, c, d, hf), 0.0f);
}

// A world direction in the light's frame (X, Y, Z: its local axes; it shines down -Z).
KFN vec3 light_local(KLight l, vec3 v) {
    vec3 x = v3_norm(l.axis_u), y = v3_norm(l.axis_v), z = v3_neg(l.dir);
    return v3(v3_dot(v, x), v3_dot(v, y), v3_dot(v, z));
}

KFN float2 krotate2(float x, float y, float a) {
    float c = cosf(a), s = sinf(a);
    return make_float2(c * x - s * y, s * x + c * y);
}

// A gobo's texel (RGBA8 image of the table, wrapped around or clipped to black).
KFN vec3 gobo_texel(KG_ARG, int base, int w, int h, int x, int y, bool repeat) {
    if (repeat) {
        x = x - w * KINT(floorf(KFLOAT(x) / KFLOAT(w)));
        y = y - h * KINT(floorf(KFLOAT(y) / KFLOAT(h)));
    } else if (x < 0 || y < 0 || x >= w || y >= h) {
        return v3_zero();
    }
    return texel_unpack(ktex_fetch(kg, base + y * w + x)).rgb;
}

// A gobo at (u, v), bilinear: a small form of image_lookup (gobos are 8-bit images without tiles), since the extras
// are inlined at every light call site and the modules with nodes are near SPIR-V's id limit.
KFN vec3 gobo_lookup(KG_ARG, int id, float2 uv, bool repeat, bool srgb) {
    if (id < 0 || id >= kd_int(kg, KD_NUM_IMAGES)) return v3_one();
    int rec = kd_int(kg, KD_IMAGE_OFFSET) + id * KIMG_SIZE;
    int base = kfetch_int(kg, rec + KIMG_OFFSET), w = kfetch_int(kg, rec + KIMG_WIDTH), h = kfetch_int(kg, rec + KIMG_HEIGHT);
    float x = uv.x * KFLOAT(w) - 0.5f, y = uv.y * KFLOAT(h) - 0.5f;
    float fx = floorf(x), fy = floorf(y), tx = x - fx, ty = y - fy;
    int x0 = KINT(fx), y0 = KINT(fy);
    vec3 a = v3_mix(gobo_texel(kg, base, w, h, x0, y0, repeat), gobo_texel(kg, base, w, h, x0 + 1, y0, repeat), tx);
    vec3 b = v3_mix(gobo_texel(kg, base, w, h, x0, y0 + 1, repeat), gobo_texel(kg, base, w, h, x0 + 1, y0 + 1, repeat), tx);
    vec3 c = v3_mix(a, b, ty);
    return srgb ? v3(srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)) : c;
}

// The gobo's color for light reaching P (Pl: the point on an area light).
KFN vec3 light_gobo(KG_ARG, KLight l, vec3 P, vec3 Pl) {
    int ext = IMAGE_EXT_CLIP;
    float2 uv;
    if (l.type == KLIGHT_AREA) {
        vec3 q = v3_sub(Pl, l.P);
        float2 s = krotate2(v3_dot(q, l.axis_u) / v3_dot(l.axis_u, l.axis_u), v3_dot(q, l.axis_v) / v3_dot(l.axis_v, l.axis_v), l.gobo_rot);
        uv = make_float2(0.5f + s.x / l.gobo_scale, 0.5f + s.y / l.gobo_scale);
    } else if (l.type == KLIGHT_SUN) { // planar in world space, repeated: the image is gobo_scale meters wide
        vec3 x = v3_norm(l.axis_u), y = v3_norm(l.axis_v);
        float2 s = krotate2(v3_dot(P, x), v3_dot(P, y), l.gobo_rot);
        uv = make_float2(s.x / l.gobo_scale, s.y / l.gobo_scale);
        ext = IMAGE_EXT_REPEAT;
    } else {
        vec3 d = light_local(l, v3_norm(v3_sub(P, l.P)));
        if (l.type == KLIGHT_SPOT) { // projected over the cone's square
            if (d.z >= -1e-6f) return v3_zero();
            float th = ksafe_sqrt(1.0f - l.cos_half * l.cos_half) / fmaxf(l.cos_half, 1e-6f);
            float2 s = krotate2(d.x / -d.z, d.y / -d.z, l.gobo_rot);
            uv = make_float2(0.5f + 0.5f * s.x / (th * l.gobo_scale), 0.5f + 0.5f * s.y / (th * l.gobo_scale));
        } else { // point: longitude and latitude around it
            uv = make_float2(0.5f + (atan2f(d.y, d.x) + l.gobo_rot) * (0.5f * K_1_PI), 0.5f + asinf(clampf(d.z, -1.0f, 1.0f)) * K_1_PI);
            uv.x *= l.gobo_scale;
            uv.y *= l.gobo_scale;
            ext = IMAGE_EXT_REPEAT;
        }
    }
    return gobo_lookup(kg, l.gobo, uv, ext == IMAGE_EXT_REPEAT, (l.flags & KLF_GOBO_SRGB) != 0);
}

// Cycles' area_light_spread_attenuation: a soft box's grid lets through the share of light under the spread's cone
// (normalized so that the light still emits its power).
KFN float area_spread(KLight l, vec3 from_light) {
    float c = v3_dot(from_light, l.dir);
    if (c <= 0.0f) return 0.0f;
    float tan_a = ksafe_sqrt(1.0f - c * c) / c;
    return fmaxf((l.spread_tan - tan_a) * l.spread_norm, 0.0f);
}

// Cycles' area_light_spread_clamp_light: the part of a rectangle the point P can get light from under the spread (the
// square around the disk of radius t tan(half spread) on the light's plane under P). Sampling and the MIS pdf use it;
// area 0 when P gets nothing.
KFN KLight area_spread_region(KLight l, vec3 P) {
    KLight r = l;
    float t = v3_dot(v3_sub(P, l.P), l.dir);
    float lu = v3_len(l.axis_u), lv = v3_len(l.axis_v);
    if (t <= 0.0f || lu <= 0.0f || lv <= 0.0f) {
        r.area = 0.0f;
        return r;
    }
    vec3 xu = v3_scale(l.axis_u, 1.0f / lu), xv = v3_scale(l.axis_v, 1.0f / lv);
    vec3 q = v3_sub(v3_sub(P, v3_scale(l.dir, t)), l.P);
    float su = v3_dot(xu, q), sv = v3_dot(xv, q), radius = t * l.spread_tan;
    float u0 = fmaxf(su - radius, -0.5f * lu), u1 = fminf(su + radius, 0.5f * lu);
    float v0 = fmaxf(sv - radius, -0.5f * lv), v1 = fminf(sv + radius, 0.5f * lv);
    if (u0 >= u1 || v0 >= v1) {
        r.area = 0.0f;
        return r;
    }
    r.P = v3_add(l.P, v3_add(v3_scale(xu, 0.5f * (u0 + u1)), v3_scale(xv, 0.5f * (v0 + v1))));
    r.axis_u = v3_scale(xu, u1 - u0);
    r.axis_v = v3_scale(xv, v1 - v0);
    r.area = (u1 - u0) * (v1 - v0);
    return r;
}

// What the extras do to light leaving l at Pl towards P: the IES profile, the gobo and the spread.
KFN vec3 light_extra(KG_ARG, KLight l, vec3 P, vec3 Pl) {
    vec3 f = v3_one();
    if (KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_AREA && (l.flags & KLF_SPREAD) != 0)
        f = v3_scale(f, area_spread(l, v3_norm(v3_sub(P, Pl))));
    if (l.ies >= 0 && l.type != KLIGHT_SUN) {
        vec3 d = light_local(l, v3_norm(v3_sub(P, Pl)));
        f = v3_scale(f, kernel_ies_interp(kg, l.ies, atan2f(d.x, d.y) + K_PI, ksafe_acos(-d.z)));
    }
    if (l.gobo >= 0 && !v3_is_zero(f)) f = v3_mul(f, light_gobo(kg, l, P, Pl));
    return f;
}

// The World a portal shows in direction d (the World's color: a World shader would be evaluated here).
KFN vec3 portal_world(KG_ARG, vec3 d) { return kd_vec3(kg, KD_WORLD); }

// Some extra changes what this light sends (IES, gobo, spread).
KFN bool light_has_extra(KLight l) { return KERNEL_FEATURE_LIGHT_EXTRA != 0 && (l.ies >= 0 || l.gobo >= 0 || (l.flags & KLF_SPREAD) != 0); }

// Without the extras: light_sample applies them once (each call inlines them on the GPU).
KFN LightSample light_sample_plain(KG_ARG, KLight l, vec3 P, float2 u) {
    LightSample s = light_sample_empty();
    if (l.type == KLIGHT_BACKGROUND) return world_light_sample(kg, u);
    if (l.type == KLIGHT_TRIANGLE) {
        KTriangle t = fetch_triangle(kg, l.prim);
        float su = sqrtf(u.x);
        s.u = su * (1.0f - u.y);
        s.v = su * u.y;
        vec3 Pl = v3_add(t.p0, v3_add(v3_scale(v3_sub(t.p1, t.p0), s.u), v3_scale(v3_sub(t.p2, t.p0), s.v)));
        vec3 to = v3_sub(Pl, P);
        float d2 = v3_dot(to, to);
        if (d2 < 1e-12f) return s;
        s.dist = sqrtf(d2);
        s.wi = v3_scale(to, 1.0f / s.dist);
        vec3 ng = v3_norm(v3_cross(v3_sub(t.p1, t.p0), v3_sub(t.p2, t.p0)));
        s.pdf = triangle_light_pdf(l.area, s.dist, fabsf(v3_dot(ng, s.wi)));
        s.prim = l.prim;
        s.valid = s.pdf > 0.0f;
        return s;
    }
    if (KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_SUN) {
        vec3 axis = v3_neg(l.dir);
        s.dist = K_INF;
        s.L = l.strength;
        s.Pl = P;
        s.valid = true;
        if (l.one_minus_cos <= 0.0f) {
            s.wi = axis;
            return s;
        }
        s.wi = frame_to_world(frame_from_normal(axis), sample_uniform_cone(l.one_minus_cos, u));
        s.pdf = 1.0f / (K_2PI * l.one_minus_cos);
        return s;
    }
    if (KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_AREA) {
        if (v3_dot(v3_sub(P, l.P), l.dir) <= 0.0f) return s; // behind the emitting side
        // a spread under 180 degrees: only the part of the rectangle that reaches P is sampled (Cycles does the same)
        KLight ls = l;
        if (KERNEL_FEATURE_LIGHT_EXTRA != 0 && (l.flags & KLF_SPREAD) != 0 && !l.ellipse) {
            ls = area_spread_region(l, P);
            if (ls.area <= 0.0f) return s;
        }
        vec3 Pl;
        SphRect r;
        r.S = 0.0f;
        if (!ls.ellipse) r = sph_rect_init(ls, P);
        if (!ls.ellipse && r.S >= AREA_RECT_MIN_SOLID_ANGLE) {
            Pl = sph_rect_sample(r, P, u);
            s.pdf = 1.0f / r.S;
        } else {
            float2 d = ls.ellipse ? sample_concentric_disk(u) : make_float2(2.0f * u.x - 1.0f, 2.0f * u.y - 1.0f);
            Pl = v3_add(ls.P, v3_add(v3_scale(ls.axis_u, 0.5f * d.x), v3_scale(ls.axis_v, 0.5f * d.y)));
        }
        vec3 to = v3_sub(Pl, P);
        float d2 = v3_dot(to, to);
        if (d2 < 1e-12f) return s;
        s.dist = sqrtf(d2);
        s.wi = v3_scale(to, 1.0f / s.dist);
        if (s.pdf == 0.0f) s.pdf = triangle_light_pdf(ls.area, s.dist, fabsf(v3_dot(l.dir, s.wi)));
        s.L = l.strength;
        if (KERNEL_FEATURE_LIGHT_EXTRA != 0 && (l.flags & KLF_PORTAL) != 0) { // the World through the opening: the shadow ray goes on to the sky
            s.L = portal_world(kg, s.wi);
            s.dist = K_INF;
        }
        s.Pl = Pl;
        s.valid = s.pdf > 0.0f && -v3_dot(l.dir, s.wi) > 0.0f;
        return s;
    }
    // Point and spot.
    vec3 to = v3_sub(l.P, P);
    float d2 = v3_dot(to, to);
    if (d2 < 1e-12f) return s;
    float d = sqrtf(d2);
    vec3 axis = v3_scale(to, 1.0f / d);
    float atten = KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_SPOT ? spot_attenuation(l, v3_neg(axis)) : 1.0f;
    if (atten <= 0.0f) return s;
    if (l.radius <= 0.0f) {
        s.wi = axis;
        s.dist = d;
        s.L = v3_scale(l.strength, atten / d2);
        s.Pl = l.P;
        s.valid = true;
        return s;
    }
    float r2 = l.radius * l.radius;
    if (d2 <= r2) return s; // inside the light
    float omc = sphere_one_minus_cos(r2, d2);
    Frame f = frame_from_normal(axis);
    s.wi = frame_to_world(f, sample_uniform_cone(omc, u));
    // Distance to the near side of the sphere along wi.
    float b = v3_dot(s.wi, to);
    float disc = b * b - (d2 - r2);
    s.dist = b - ksafe_sqrt(disc);
    s.pdf = 1.0f / (K_2PI * omc);
    s.L = v3_scale(l.strength, atten / (K_PI * r2));
    s.Pl = l.P;
    s.valid = s.dist > 0.0f;
    return s;
}

KFN LightSample light_sample(KG_ARG, KLight l, vec3 P, float2 u) {
    LightSample s = light_sample_plain(kg, l, P, u);
    if (s.valid && light_has_extra(l)) s.L = v3_mul(s.L, light_extra(kg, l, P, s.Pl));
    return s;
}

// Ray (o, d) against a point, spot or area light before tmax: the radiance it sees and light
// sampling's pdf. Suns are handled where rays leave the scene (sun_hit).
KFN LightHit light_intersect_plain(KG_ARG, KLight l, vec3 o, vec3 d, float tmax) {
    LightHit h = light_hit_empty();
    if (KERNEL_FEATURE_LAMPS != 0 && l.type == KLIGHT_AREA) {
        if (KERNEL_FEATURE_LIGHT_EXTRA != 0 && (l.flags & KLF_PORTAL) != 0) return h; // a portal is no emitter: rays through it reach the World (portal_pdf)
        float dn = v3_dot(d, l.dir);
        if (dn >= 0.0f) return h; // parallel, or seen from the back (which does not emit)
        float t = v3_dot(v3_sub(l.P, o), l.dir) / dn;
        if (t <= 0.0f || t >= tmax) return h;
        vec3 Pl = v3_add(o, v3_scale(d, t));
        vec3 q = v3_sub(Pl, l.P);
        float su = 2.0f * v3_dot(q, l.axis_u) / v3_dot(l.axis_u, l.axis_u);
        float sv = 2.0f * v3_dot(q, l.axis_v) / v3_dot(l.axis_v, l.axis_v);
        if (l.ellipse ? su * su + sv * sv > 1.0f : (fabsf(su) > 1.0f || fabsf(sv) > 1.0f)) return h;
        KLight lr = l; // with a spread: the region light sampling uses from o (outside it the light sends nothing to o)
        if (KERNEL_FEATURE_LIGHT_EXTRA != 0 && (l.flags & KLF_SPREAD) != 0 && !l.ellipse) {
            lr = area_spread_region(l, o);
            if (lr.area <= 0.0f) return h;
            vec3 qr = v3_sub(Pl, lr.P);
            if (fabsf(2.0f * v3_dot(qr, lr.axis_u) / v3_dot(lr.axis_u, lr.axis_u)) > 1.0f ||
                fabsf(2.0f * v3_dot(qr, lr.axis_v) / v3_dot(lr.axis_v, lr.axis_v)) > 1.0f)
                return h;
        }
        h.pdf = area_light_pdf(lr, o, Pl);
        h.hit = h.pdf > 0.0f;
        h.t = t;
        h.L = l.strength;
        h.Pl = Pl;
        return h;
    }
    if ((l.type != KLIGHT_POINT && l.type != KLIGHT_SPOT) || l.radius <= 0.0f) return h;
    vec3 to = v3_sub(l.P, o);
    float d2 = v3_dot(to, to), r2 = l.radius * l.radius;
    if (d2 <= r2) return h;
    float b = v3_dot(d, to);
    float disc = b * b - (d2 - r2);
    if (disc <= 0.0f) return h;
    float t = b - sqrtf(disc);
    if (t <= 0.0f || t >= tmax) return h;
    float atten = spot_attenuation_at(l, o);
    if (atten <= 0.0f) return h;
    h.hit = true;
    h.t = t;
    h.L = v3_scale(l.strength, atten / (K_PI * r2));
    h.Pl = l.P;
    h.pdf = 1.0f / (K_2PI * sphere_one_minus_cos(r2, d2));
    return h;
}

KFN LightHit light_intersect(KG_ARG, KLight l, vec3 o, vec3 d, float tmax) {
    LightHit h = light_intersect_plain(kg, l, o, d, tmax);
    if (h.hit && light_has_extra(l)) h.L = v3_mul(h.L, light_extra(kg, l, o, h.Pl));
    return h;
}

// A ray leaving the scene in direction d against a sun of non-zero angle.
KFN LightHit sun_hit(KG_ARG, KLight l, vec3 o, vec3 d) {
    LightHit h = light_hit_empty();
    if (KERNEL_FEATURE_LAMPS == 0 || l.type != KLIGHT_SUN || l.one_minus_cos <= 0.0f) return h;
    vec3 c = v3_add(d, l.dir); // d - axis: 1 - cos = |d - axis|^2 / 2, precise for small suns
    if (0.5f * v3_dot(c, c) > l.one_minus_cos) return h;
    h.hit = true;
    h.t = K_INF;
    h.L = l.strength;
    if (light_has_extra(l)) h.L = v3_mul(h.L, light_extra(kg, l, o, o));
    h.pdf = 1.0f / (K_2PI * l.one_minus_cos);
    return h;
}


// A ray leaving the scene in direction d through portal l: the pdf portal sampling has for it (MIS of the World's
// light; 0 when the ray misses the opening).
KFN float portal_pdf(KLight l, vec3 o, vec3 d) {
    if (l.type != KLIGHT_AREA || (l.flags & KLF_PORTAL) == 0 || v3_dot(v3_sub(o, l.P), l.dir) <= 0.0f) return 0.0f;
    float dn = v3_dot(d, l.dir);
    if (dn >= 0.0f) return 0.0f;
    float t = v3_dot(v3_sub(l.P, o), l.dir) / dn;
    if (t <= 0.0f) return 0.0f;
    vec3 Pl = v3_add(o, v3_scale(d, t));
    vec3 q = v3_sub(Pl, l.P);
    float su = 2.0f * v3_dot(q, l.axis_u) / v3_dot(l.axis_u, l.axis_u);
    float sv = 2.0f * v3_dot(q, l.axis_v) / v3_dot(l.axis_v, l.axis_v);
    if (l.ellipse ? su * su + sv * sv > 1.0f : (fabsf(su) > 1.0f || fabsf(sv) > 1.0f)) return 0.0f;
    return area_light_pdf(l, o, Pl);
}

#endif
