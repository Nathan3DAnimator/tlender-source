// The camera ray (shared by the CPU and GPU renderers), as Cycles' camera_sample: the pixel filter's importance
// sampled offset (the filter table), the perspective, orthographic and panoramic projections (equirectangular, fisheye
// equidistant and equisolid, mirror ball), the lens shift, depth of field (round or polygonal aperture, rotation,
// anamorphic ratio) and the clipping range. With motion blur the ray gets its time here (kset_time: the shutter
// curve, the rolling shutter) and the camera is placed at that time. The host side is camera.h / render.c
// (render_pack_camera); the viewport's window through the camera is folded into the half sizes and offsets.
#ifndef KERNEL_CAMERA_H
#define KERNEL_CAMERA_H

#include "kernel_motion.h"
#include "kernel_random.h"

#define KCAM_PERSP 0
#define KCAM_ORTHO 1
#define KCAM_PANO 2
// camera.h CameraPano
#define KCAM_PANO_EQUIRECT 0
#define KCAM_PANO_FISHEYE_EQUIDISTANT 1
#define KCAM_PANO_FISHEYE_EQUISOLID 2
#define KCAM_PANO_MIRRORBALL 3
#define KCAM_PANO_FISHEYE_POLYNOMIAL 4
#define KCAM_PANO_CUBEMAP_FACE 5
#define KCAM_PANO_CENTRAL_CYLINDRICAL 6

KSTRUCT(Ray)
struct Ray {
    vec3 o, d;
    float tmax; // the camera's far clip along d; < 0: no ray (outside a fisheye's circle: black)
};

// Point on the aperture (unit radius; Cycles' camera_sample_aperture): a disk, or a regular polygon of `blades` corners
// rotated by the blade rotation; x scaled by the inverse aspect ratio (anamorphic bokeh).
KFN float2 camera_sample_aperture(KG_ARG, float2 u) {
    float blades = KFLOAT(kd_int(kg, KD_CAM_BLADES));
    float2 b;
    if (blades < 3.0f) {
        b = sample_concentric_disk(u);
    } else {
        float corner = floorf(u.x * blades);
        float uu = sqrtf(u.x * blades - corner);
        float vv = u.y * uu;
        uu = 1.0f - uu;
        float angle = K_PI / blades;
        float2 p = make_float2((uu + vv) * cosf(angle), (uu - vv) * sinf(angle));
        float rot = kd_float(kg, KD_CAM_BLADE_ROT) + corner * 2.0f * K_PI / blades;
        float cr = cosf(rot), sr = sinf(rot);
        b = make_float2(cr * p.x - sr * p.y, sr * p.x + cr * p.y);
    }
    b.x *= kd_float(kg, KD_CAM_INV_RATIO);
    return b;
}

// Direction (camera frame: x right, y up, z forward) of the panoramic projection at its own coordinates (px, py);
// a zero vector outside the image. The same as camera.h's camera_pano_direction.
KFN vec3 camera_pano_dir(KG_ARG, float px, float py) {
    int pano = kd_int(kg, KD_CAM_PANO);
    if (pano == KCAM_PANO_FISHEYE_EQUIDISTANT || pano == KCAM_PANO_FISHEYE_EQUISOLID) {
        float r = sqrtf(px * px + py * py), theta;
        float fov = kd_float(kg, KD_CAM_FISH_FOV);
        if (pano == KCAM_PANO_FISHEYE_EQUIDISTANT) {
            if (r > 1.0f) return v3_zero();
            theta = r * fov * 0.5f;
        } else {
            float lens = fmaxf(kd_float(kg, KD_CAM_FISH_LENS), 1e-4f);
            if (r > 2.0f * lens * sinf(fov * 0.25f)) return v3_zero();
            theta = 2.0f * asinf(fminf(r / (2.0f * lens), 1.0f));
        }
        float cu = r > 0.0f ? px / r : 1.0f, cv = r > 0.0f ? py / r : 0.0f;
        float st = sinf(theta);
        return v3(cu * st, cv * st, cosf(theta));
    }
    if (pano == KCAM_PANO_FISHEYE_POLYNOMIAL) { // Cycles' fisheye_lens_polynomial_to_direction (r in mm)
        float r = sqrtf(px * px + py * py);
        float theta = -(kd_float(kg, KD_CAM_POLY_K) +
                        r * (kd_float(kg, KD_CAM_POLY_K + 1) +
                             r * (kd_float(kg, KD_CAM_POLY_K + 2) + r * (kd_float(kg, KD_CAM_POLY_K + 3) + r * kd_float(kg, KD_CAM_POLY_K + 4)))));
        if (fabsf(theta) > K_PI) return v3_zero();
        float cu = r > 0.0f ? px / r : 1.0f, cv = r > 0.0f ? py / r : 0.0f;
        float st = sinf(theta);
        return v3(cu * st, cv * st, cosf(theta));
    }
    if (pano == KCAM_PANO_CUBEMAP_FACE) return v3_norm(v3(tanf(px), tanf(py), 1.0f));
    if (pano == KCAM_PANO_CENTRAL_CYLINDRICAL) return v3_norm(v3(-sinf(px), py / kd_float(kg, KD_CAM_CYL_RADIUS), cosf(px)));
    if (pano == KCAM_PANO_MIRRORBALL) {
        float rr = px * px + py * py;
        if (rr > 1.0f) return v3_zero();
        float y = -sqrtf(fmaxf(1.0f - rr, 0.0f));
        float d = -2.0f * y; // the reflection of (0, -1, 0) about the ball's normal (Cycles' mirrorball_to_direction)
        return v3(d * px, d * py, -(d * y + 1.0f));
    }
    // equirectangular: phi = px, theta = py (Cycles' spherical_to_direction in its panorama frame)
    float st = sinf(py);
    return v3(-st * sinf(px), cosf(py), st * cosf(px));
}

KFN Ray camera_ray(KG_ARG, int px, int py, kuint seed, int sample_index) {
    float2 j = path_rng_2d(seed, sample_index, RNG_FILTER);
    j = make_float2(0.5f + lut_1d(kg, FILTER_TABLE_OFFSET, FILTER_TABLE_SIZE, j.x),
                    0.5f + lut_1d(kg, FILTER_TABLE_OFFSET, FILTER_TABLE_SIZE, j.y));
    float w = KFLOAT(kd_int(kg, KD_WIDTH)), h = KFLOAT(kd_int(kg, KD_HEIGHT));
    float sx = (KFLOAT(px) + j.x) / w * 2.0f - 1.0f;
    float sy = 1.0f - (KFLOAT(py) + j.y) / h * 2.0f;
    vec3 cpos = kd_vec3(kg, KD_CAM_POS), cfwd = kd_vec3(kg, KD_CAM_FWD);
    vec3 cright = kd_vec3(kg, KD_CAM_RIGHT), cup = kd_vec3(kg, KD_CAM_UP);
    float half_w = kd_float(kg, KD_CAM_HALF_W), half_h = kd_float(kg, KD_CAM_HALF_H);
    float off_x = kd_float(kg, KD_CAM_OFF_X), off_y = kd_float(kg, KD_CAM_OFF_Y);
    if (kd_int(kg, KD_MB_STEPS) > 0 && mb_blur(kg)) {
        // the sensor line this pixel is on: its row, or its column (KD_MB_ROLL_COLUMNS), counted from the first one read
        int mbf = kd_int(kg, KD_MB_FLAGS);
        float line = (mbf & KD_MB_ROLL_COLUMNS) != 0 ? KFLOAT(px) + j.x : KFLOAT(py) + j.y;
        float lines = (mbf & KD_MB_ROLL_COLUMNS) != 0 ? w : h;
        if ((mbf & KD_MB_ROLL_REVERSE) != 0) line = lines - line;
        float t = mb_sample_time(kg, path_rng_2d(seed, sample_index, RNG_TIME).x, line, lines);
        kset_time(kg, t);
        MbCamera c = mb_camera(kg, t);
        cpos = c.pos;
        cfwd = c.fwd;
        cright = c.right;
        cup = c.up;
        // an animated lens scales the shift with the field of view
        off_x *= half_w != 0.0f ? c.half_w / half_w : 1.0f;
        off_y *= half_h != 0.0f ? c.half_h / half_h : 1.0f;
        half_w = c.half_w;
        half_h = c.half_h;
    }
    float cx = sx * half_w + off_x, cy = sy * half_h + off_y;
    int type = kd_int(kg, KD_CAM_ORTHO);
    float aperture = kd_float(kg, KD_CAM_APERTURE), focus = kd_float(kg, KD_CAM_FOCUS);
    float near = kd_float(kg, KD_CAM_CLIP_NEAR), clen = kd_float(kg, KD_CAM_CLIP_LEN);
    float2 lens = make_float2(0.0f, 0.0f);
    if (aperture > 0.0f) {
        lens = camera_sample_aperture(kg, path_rng_2d(seed, sample_index, RNG_LENS));
        lens.x *= aperture;
        lens.y *= aperture;
    }
    Ray r;
    if (type == KCAM_ORTHO) {
        vec3 p = v3_add(cpos, v3_add(v3_scale(cright, cx + lens.x), v3_scale(cup, cy + lens.y)));
        vec3 d = cfwd;
        if (aperture > 0.0f)
            d = v3_norm(v3_sub(v3_scale(cfwd, focus), v3_add(v3_scale(cright, lens.x), v3_scale(cup, lens.y))));
        r.o = v3_madd(p, cfwd, near);
        r.d = d;
        r.tmax = clen > 0.0f ? clen : K_INF;
    } else if (type == KCAM_PANO) {
        vec3 dc = camera_pano_dir(kg, cx, cy);
        if (v3_dot(dc, dc) < 0.5f) {
            r.o = cpos;
            r.d = cfwd;
            r.tmax = -1.0f;
            return r;
        }
        vec3 d = v3_norm(v3_add(v3_add(v3_scale(cright, dc.x), v3_scale(cup, dc.y)), v3_scale(cfwd, dc.z)));
        vec3 p = cpos;
        if (aperture > 0.0f) { // Cycles' camera_sample_panorama: the lens is the plane perpendicular to the direction
            vec3 uax = v3_sub(cfwd, v3_scale(d, v3_dot(d, cfwd)));
            float ul = v3_len(uax);
            uax = ul > 1e-6f ? v3_scale(uax, 1.0f / ul) : cright;
            vec3 vax = v3_cross(d, uax);
            vec3 lp = v3_add(v3_scale(uax, lens.x), v3_scale(vax, lens.y));
            p = v3_add(cpos, lp);
            d = v3_norm(v3_sub(v3_scale(d, focus), lp));
        }
        r.o = v3_madd(p, d, near);
        r.d = d;
        r.tmax = clen > 0.0f ? clen : K_INF;
    } else {
        vec3 pin = v3_add(cfwd, v3_add(v3_scale(cright, cx), v3_scale(cup, cy))); // z = 1 in the camera's frame
        float zinv = v3_len(pin);
        vec3 d = v3_scale(pin, 1.0f / zinv);
        vec3 p = cpos;
        if (aperture > 0.0f) {
            vec3 lp = v3_add(v3_scale(cright, lens.x), v3_scale(cup, lens.y));
            p = v3_add(cpos, lp);
            d = v3_norm(v3_sub(v3_scale(pin, focus), lp));
        }
        r.o = v3_madd(p, d, near * zinv);
        r.d = d;
        r.tmax = clen > 0.0f ? clen * zinv : K_INF;
    }
    return r;
}

#endif
