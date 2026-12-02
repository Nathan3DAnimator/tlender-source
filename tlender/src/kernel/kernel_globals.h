// Access to scene data from the kernel.
//
// Each side defines, before including this file:
//   float kfetch(KG_ARG, int i);                     // kfloats[i]
//   KTriangle fetch_triangle(KG_ARG, int prim);
//   Hit scene_intersect(KG_ARG, vec3 o, vec3 d, float tmax);   // closest hit in (0, tmax)
//   bool scene_occluded(KG_ARG, vec3 o, vec3 d, float tmax);   // any hit in (0, tmax)
//   kuint ktex_fetch(KG_ARG, int i);                 // texel i of the image buffer (RGBA8)
// and, for Render X's irradiance cache (arrays of uints shared by every thread): the cache as of the last finished
// prepass iteration (read only, what lookups see), and the table being built (every iteration adds to it, and it's
// copied to the first one in between):
//   kuint kcache_load(KG_ARG, int i);                                // finished cache
//   kuint kcache_wload(KG_ARG, int i);                               // table being built
//   kuint kcache_cas(KG_ARG, int i, kuint expected, kuint desired); // table being built; returns the value found
//   kuint kcache_add(KG_ARG, int i, kuint v);                        // table being built; returns the old value
// Everything else is shared and reads through these.
#ifndef KERNEL_GLOBALS_H
#define KERNEL_GLOBALS_H

#include "kernel_types.h"

KFN int kfetch_int(KG_ARG, int i) { return kfloat_as_int(kfetch(kg, i)); }
KFN vec3 kfetch3(KG_ARG, int i) { return v3(kfetch(kg, i), kfetch(kg, i + 1), kfetch(kg, i + 2)); }

KFN float kd_float(KG_ARG, int field) { return kfetch(kg, KD_OFFSET + field); }
KFN int kd_int(KG_ARG, int field) { return kfetch_int(kg, KD_OFFSET + field); }
// The scene has smooth faces (KERNEL_FEATURE_SMOOTH, KD_FLAG_SMOOTH): Cycles' smooth shading paths.
KFN bool kd_smooth(KG_ARG) { return KERNEL_FEATURE_SMOOTH != 0 && (kd_int(kg, KD_FLAGS) & KD_FLAG_SMOOTH) != 0; }
KFN vec3 kd_vec3(KG_ARG, int field) { return kfetch3(kg, KD_OFFSET + field); }

// --- Lookup tables: node-centered grids over [0, 1], linear interpolation ---------------
KFN float lut_1d(KG_ARG, int off, int n, float x) {
    float f = ksaturate(x) * KFLOAT(n - 1);
    int i = kmini(KINT(f), n - 2);
    float t = f - KFLOAT(i);
    return kmix(kfetch(kg, off + i), kfetch(kg, off + i + 1), t);
}
// Layout: index = ix * ny + iy.
KFN float lut_2d(KG_ARG, int off, int nx, int ny, float x, float y) {
    float fx = ksaturate(x) * KFLOAT(nx - 1), fy = ksaturate(y) * KFLOAT(ny - 1);
    int ix = kmini(KINT(fx), nx - 2), iy = kmini(KINT(fy), ny - 2);
    float tx = fx - KFLOAT(ix), ty = fy - KFLOAT(iy);
    int b = off + ix * ny + iy;
    float a0 = kmix(kfetch(kg, b), kfetch(kg, b + 1), ty);
    float a1 = kmix(kfetch(kg, b + ny), kfetch(kg, b + ny + 1), ty);
    return kmix(a0, a1, tx);
}
// Layout: index = (ix * n + iy) * n + iz.
KFN float lut_3d(KG_ARG, int off, int n, float x, float y, float z) {
    float fz = ksaturate(z) * KFLOAT(n - 1);
    int iz = kmini(KINT(fz), n - 2);
    float tz = fz - KFLOAT(iz);
    // Two bilinear lookups in the (x, y) slices around z.
    float fx = ksaturate(x) * KFLOAT(n - 1), fy = ksaturate(y) * KFLOAT(n - 1);
    int ix = kmini(KINT(fx), n - 2), iy = kmini(KINT(fy), n - 2);
    float tx = fx - KFLOAT(ix), ty = fy - KFLOAT(iy);
    float r[2];
    for (int k = 0; k < 2; k++) {
        int z0 = iz + k;
        int b00 = off + (ix * n + iy) * n + z0, b01 = off + (ix * n + iy + 1) * n + z0;
        int b10 = off + ((ix + 1) * n + iy) * n + z0, b11 = off + ((ix + 1) * n + iy + 1) * n + z0;
        r[k] = kmix(kmix(kfetch(kg, b00), kfetch(kg, b01), ty), kmix(kfetch(kg, b10), kfetch(kg, b11), ty), tx);
    }
    return kmix(r[0], r[1], tz);
}

// --- Materials and lights ----------------------------------------------------------------
KFN KMaterial material_fetch(KG_ARG, int id) {
    int b = kd_int(kg, KD_MAT_OFFSET) + id * KMAT_SIZE;
    KMaterial m;
    m.bsdf.base_color = kfetch3(kg, b + KMAT_BASE_COLOR);
    m.bsdf.metallic = kfetch(kg, b + KMAT_METALLIC);
    m.bsdf.roughness = kfetch(kg, b + KMAT_ROUGHNESS);
    m.bsdf.ior = kfetch(kg, b + KMAT_IOR);
    m.bsdf.alpha = kfetch(kg, b + KMAT_ALPHA);
    m.bsdf.diffuse_roughness = kfetch(kg, b + KMAT_DIFFUSE_ROUGHNESS);
    m.bsdf.subsurface_weight = kfetch(kg, b + KMAT_SSS_WEIGHT);
    m.bsdf.subsurface_radius = kfetch3(kg, b + KMAT_SSS_RADIUS);
    m.bsdf.subsurface_scale = kfetch(kg, b + KMAT_SSS_SCALE);
    m.bsdf.subsurface_ior = kfetch(kg, b + KMAT_SSS_IOR);
    m.bsdf.subsurface_anisotropy = kfetch(kg, b + KMAT_SSS_ANISOTROPY);
    m.bsdf.subsurface_method = kfetch_int(kg, b + KMAT_SSS_METHOD);
    m.bsdf.specular_ior_level = kfetch(kg, b + KMAT_SPECULAR_IOR_LEVEL);
    m.bsdf.specular_tint = kfetch3(kg, b + KMAT_SPECULAR_TINT);
    m.bsdf.anisotropic = kfetch(kg, b + KMAT_ANISOTROPIC);
    m.bsdf.anisotropic_rotation = kfetch(kg, b + KMAT_ANISOTROPIC_ROTATION);
    m.bsdf.transmission_weight = kfetch(kg, b + KMAT_TRANSMISSION);
    m.bsdf.coat_weight = kfetch(kg, b + KMAT_COAT_WEIGHT);
    m.bsdf.coat_roughness = kfetch(kg, b + KMAT_COAT_ROUGHNESS);
    m.bsdf.coat_ior = kfetch(kg, b + KMAT_COAT_IOR);
    m.bsdf.coat_tint = kfetch3(kg, b + KMAT_COAT_TINT);
    m.bsdf.sheen_weight = kfetch(kg, b + KMAT_SHEEN_WEIGHT);
    m.bsdf.sheen_roughness = kfetch(kg, b + KMAT_SHEEN_ROUGHNESS);
    m.bsdf.sheen_tint = kfetch3(kg, b + KMAT_SHEEN_TINT);
    m.bsdf.emission_color = kfetch3(kg, b + KMAT_EMISSION_COLOR);
    m.bsdf.emission_strength = kfetch(kg, b + KMAT_EMISSION_STRENGTH);
    m.bsdf.thin_film_thickness = kfetch(kg, b + KMAT_THIN_FILM_THICKNESS);
    m.bsdf.thin_film_ior = kfetch(kg, b + KMAT_THIN_FILM_IOR);
    m.bsdf.dispersion_scale = kfetch(kg, b + KMAT_DISPERSION_SCALE);
    m.bsdf.dispersion_abbe = kfetch(kg, b + KMAT_DISPERSION_ABBE);
    m.flags = kfetch_int(kg, b + KMAT_FLAGS);
    m.vol.color = kfetch3(kg, b + KMAT_VOL_COLOR);
    m.vol.density = kfetch(kg, b + KMAT_VOL_DENSITY);
    m.vol.anisotropy = kfetch(kg, b + KMAT_VOL_ANISOTROPY);
    m.vol.absorption_color = kfetch3(kg, b + KMAT_VOL_ABSORPTION);
    m.vol.emission_strength = kfetch(kg, b + KMAT_VOL_EMISSION_STRENGTH);
    m.vol.emission_color = kfetch3(kg, b + KMAT_VOL_EMISSION_COLOR);
    m.vol.blackbody_intensity = kfetch(kg, b + KMAT_VOL_BLACKBODY);
    m.vol.blackbody_tint = kfetch3(kg, b + KMAT_VOL_BLACKBODY_TINT);
    m.vol.temperature = kfetch(kg, b + KMAT_VOL_TEMPERATURE);
    return m;
}

KFN int material_flags(KG_ARG, int id) {
    return kfetch_int(kg, kd_int(kg, KD_MAT_OFFSET) + id * KMAT_SIZE + KMAT_FLAGS);
}

KFN KLight light_fetch(KG_ARG, int i) {
    int b = kd_int(kg, KD_LIGHT_OFFSET) + i * KL_SIZE;
    KLight l;
    l.type = kfetch_int(kg, b + KL_TYPE);
    l.P = kfetch3(kg, b + KL_POS);
    l.prim = kfetch_int(kg, b + KL_POS);
    l.dir = kfetch3(kg, b + KL_DIR);
    l.strength = kfetch3(kg, b + KL_STRENGTH);
    l.radius = kfetch(kg, b + KL_RADIUS);
    l.cos_half = kfetch(kg, b + KL_COS_HALF);
    l.spot_smooth = kfetch(kg, b + KL_SPOT_SMOOTH);
    l.axis_u = kfetch3(kg, b + KL_AXIS_U);
    l.axis_v = kfetch3(kg, b + KL_AXIS_V);
    l.area = kfetch(kg, b + KL_AREA);
    l.ellipse = kfetch_int(kg, b + KL_ELLIPSE) != 0;
    l.one_minus_cos = kfetch(kg, b + KL_ONE_MINUS_COS);
    // Lighting extras: read only when some light uses them (scenes without them keep the loads of before)
    l.flags = 0;
    l.group = -1;
    l.link = -1;
    l.shadow_link = -1;
    l.ies = -1;
    l.gobo = -1;
    l.gobo_scale = 1.0f;
    l.gobo_rot = 0.0f;
    l.spread_tan = 0.0f;
    l.spread_norm = 0.0f;
    int kf = KERNEL_FEATURE_LIGHT_EXTRA != 0 ? kd_int(kg, KD_FLAGS) : 0;
    if ((kf & (KD_FLAG_LIGHT_EXTRA | KD_FLAG_PORTALS)) != 0) {
        l.flags = kfetch_int(kg, b + KL_FLAGS);
        l.ies = kfetch_int(kg, b + KL_IES);
        l.gobo = kfetch_int(kg, b + KL_GOBO);
        l.gobo_scale = kfetch(kg, b + KL_GOBO_SCALE);
        l.gobo_rot = kfetch(kg, b + KL_GOBO_ROT);
        l.spread_tan = kfetch(kg, b + KL_SPREAD_TAN);
        l.spread_norm = kfetch(kg, b + KL_SPREAD_NORM);
    }
    if ((kf & KD_FLAG_LINKING) != 0) l.link = kfetch_int(kg, b + KL_LINK);
    if ((kf & KD_FLAG_SHADOW_LINKING) != 0) l.shadow_link = kfetch_int(kg, b + KL_SHADOW_LINK);
    if ((kf & KD_FLAG_LIGHTGROUPS) != 0) l.group = kfetch_int(kg, b + KL_GROUP);
    return l;
}

// Light linking (Cycles' light sets): the receiver / blocker set of an object, and whether a light's mask has it.
KFN int object_light_set(KG_ARG, int object) {
    return object >= 0 ? kfetch_int(kg, kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_LIGHT_SET) : 0;
}
KFN int object_shadow_set(KG_ARG, int object) {
    return object >= 0 ? kfetch_int(kg, kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_SHADOW_SET) : 0;
}
KFN bool light_set_has(int mask, int set) { return ((KUINT(mask) >> KUINT(set)) & 1u) != 0u; }
// A light's mask and channel by index, without the whole record (emission hits of emissive triangles).
KFN int light_link_mask(KG_ARG, int i) { return kfetch_int(kg, kd_int(kg, KD_LIGHT_OFFSET) + i * KL_SIZE + KL_LINK); }
KFN int light_channel(KG_ARG, int i) { return kfetch_int(kg, kd_int(kg, KD_LIGHT_OFFSET) + i * KL_SIZE + KL_GROUP); }

// Probability of picking light i (light CDF holds num_lights + 1 entries).
KFN float light_select_pdf(KG_ARG, int i) {
    int c = kd_int(kg, KD_CDF_OFFSET);
    return kfetch(kg, c + i + 1) - kfetch(kg, c + i);
}

// Light whose CDF interval contains u (binary search).
KFN int light_select(KG_ARG, float u) {
    int n = kd_int(kg, KD_NUM_LIGHTS), c = kd_int(kg, KD_CDF_OFFSET);
    int lo = 0, hi = n - 1;
    for (int k = 0; k < 32; k++) {
        if (lo >= hi) break;
        int mid = (lo + hi) / 2;
        if (kfetch(kg, c + mid + 1) <= u) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

KFN vec3 object_generated(KG_ARG, int object, vec3 P) {
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_GENERATED;
    return v3(kfetch(kg, b) * P.x + kfetch(kg, b + 1) * P.y + kfetch(kg, b + 2) * P.z + kfetch(kg, b + 3),
              kfetch(kg, b + 4) * P.x + kfetch(kg, b + 5) * P.y + kfetch(kg, b + 6) * P.z + kfetch(kg, b + 7),
              kfetch(kg, b + 8) * P.x + kfetch(kg, b + 9) * P.y + kfetch(kg, b + 10) * P.z + kfetch(kg, b + 11));
}

#endif
