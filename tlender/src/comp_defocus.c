// The Defocus node (Blender 5.1): a circle of confusion radius per pixel from the Z input (scaled, or from the depth
// with the camera's lens, f-stop and focus distance), then a gathering blur with a bokeh kernel where a sample counts
// only when both its radius and the center's reach it.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "i18n.h"
#include "platform.h"

bool comp_bokeh_kernel(CompCtx* x, int size, int sides, float rotation, float roundness, float catadioptric,
                       float lens_shift, CompVal* out); // comp_filter.c

typedef struct DefocusJob {
    const CompVal *in, *radius, *kernel;
    CompVal* out;
    int search;
    // The kernel resampled for radii in steps of 1 / quant px (the weight of offset (dx, dy) at radius q / quant): the
    // bilinear sample per gathered pixel was most of the time. NULL: sampled per pixel (huge radii).
    const float* table;
    int quant;
} DefocusJob;

typedef struct TableJob {
    const CompVal* kernel;
    float* table;
    int search, quant;
} TableJob;

// Bilinear sample with extended boundaries of a 4 channel image (cv_sample's, inlined: the gather is the hot loop).
static inline int ext_coord(float u, int size) { return u < 0.0f ? 0 : (u < (float)size ? (int)u : size - 1); }
static inline void kernel_sample(const float* d, int kw, int kh, float u, float v, float out[4]) {
    float uu = u * (float)kw - 0.5f, vv = v * (float)kh - 0.5f;
    int x1 = ext_coord(uu, kw), x2 = ext_coord(uu + 1.0f, kw), y1 = ext_coord(vv, kh), y2 = ext_coord(vv + 1.0f, kh);
    float a = uu - floorf(uu), b = vv - floorf(vv);
    const float *p11 = d + ((size_t)y1 * kw + x1) * 4, *p12 = d + ((size_t)y2 * kw + x1) * 4,
                *p21 = d + ((size_t)y1 * kw + x2) * 4, *p22 = d + ((size_t)y2 * kw + x2) * 4;
    float w11 = (1 - a) * (1 - b), w12 = (1 - a) * b, w21 = a * (1 - b), w22 = a * b;
    for (int c = 0; c < 4; c++) out[c] = w11 * p11[c] + w12 * p12[c] + w21 * p21[c] + w22 * p22[c];
}

static void table_item(void* arg, int q) {
    TableJob* t = arg;
    int s = t->search, n = 2 * s + 1;
    float rad = (float)q / (float)t->quant, inv = 1.0f / (rad * 2.0f + 1.0f);
    float* o = t->table + (size_t)q * n * n * 4;
    for (int dy = -s; dy <= s; dy++)
        for (int dx = -s; dx <= s; dx++)
            kernel_sample(cv_data(t->kernel), t->kernel->w, t->kernel->h, 1.0f - ((float)dx + rad + 0.5f) * inv,
                          1.0f - ((float)dy + rad + 0.5f) * inv, o + ((size_t)(dy + s) * n + (dx + s)) * 4);
}

static void defocus_rows(void* arg, int y0, int y1) {
    DefocusJob* j = arg;
    int w = j->out->w, h = j->out->h, s = j->search;
    const float* img = cv_data(j->in);
    const float* rad_img = j->radius->image ? cv_data(j->radius) : NULL;
    float rad_single = j->radius->v[0];
    const float* kd = cv_data(j->kernel);
    int kw = j->kernel->w, kh = j->kernel->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float center = fmaxf(0.0f, rad_img ? rad_img[(size_t)y * w + x] : rad_single);
            // A sample farther than the center's radius never counts (its radius is capped by the center's)
            int reach = (int)ceilf(center);
            if (reach > s) reach = s;
            float acc[4] = { 0, 0, 0, 0 }, wacc[4] = { 0, 0, 0, 0 };
            for (int dy = -reach; dy <= reach; dy++) {
                int yy = y + dy < 0 ? 0 : (y + dy >= h ? h - 1 : y + dy);
                const float* rrow = rad_img ? rad_img + (size_t)yy * w : NULL;
                const float* crow = img + (size_t)yy * w * 4;
                for (int dx = -reach; dx <= reach; dx++) {
                    int xx = x + dx < 0 ? 0 : (x + dx >= w ? w - 1 : x + dx);
                    float rad = fminf(center, fmaxf(0.0f, rrow ? rrow[xx] : rad_single));
                    if ((float)(abs(dx) > abs(dy) ? abs(dx) : abs(dy)) > rad) continue;
                    float wbuf[4];
                    const float* wt = wbuf;
                    if (j->table) {
                        int q = (int)(rad * (float)j->quant + 0.5f);
                        wt = j->table + (((size_t)q * (2 * s + 1) + (size_t)(dy + s)) * (2 * s + 1) + (size_t)(dx + s)) * 4;
                    } else {
                        float inv = 1.0f / (rad * 2.0f + 1.0f);
                        kernel_sample(kd, kw, kh, 1.0f - ((float)dx + rad + 0.5f) * inv, 1.0f - ((float)dy + rad + 0.5f) * inv, wbuf);
                    }
                    const float* c = crow + (size_t)xx * 4;
                    for (int k = 0; k < 4; k++) acc[k] += c[k] * wt[k], wacc[k] += wt[k];
                }
            }
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = wacc[k] != 0.0f ? acc[k] / wacc[k] : 0.0f;
        }
}

typedef struct RadiusJob {
    const CompVal* z;
    CompVal* out;
    bool from_scale;
    float scale, max_radius;
    float focal, f_stop, ppm, v_focus;
} RadiusJob;

static float coc_radius(const RadiusJob* j, float depth) {
    if (j->from_scale) {
        float r = depth * j->scale;
        return r < 0.0f ? 0.0f : (r > j->max_radius ? j->max_radius : r);
    }
    float vu = (j->focal * depth) / (depth - j->focal);
    float diameter = fabsf((vu - j->v_focus) * (j->focal / (j->f_stop * vu)));
    float r = (diameter / 2.0f) * j->ppm;
    return fminf(j->max_radius, r);
}

static void radius_rows(void* arg, int y0, int y1) {
    RadiusJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float z[4];
            cv_get(j->z, y * w + x, z);
            cv_data(j->out)[(size_t)y * w + x] = coc_radius(j, z[0]);
        }
}

bool comp_exec_defocus(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    float max_blur = n->in[5][0];
    if (!img.image || max_blur < 1.0f) {
        out[0] = img;
        return true;
    }
    int bktype = cmp_menu(n, 2);
    float rotation = n->in[3][0], f_stop = fmaxf(1e-3f, n->in[4][0]);
    bool use_z = cmp_bool(n, 6);
    float z_scale = n->in[7][0];
    RadiusJob rj;
    memset(&rj, 0, sizeof rj);
    rj.from_scale = !use_z;
    rj.scale = z_scale;
    rj.max_radius = max_blur;
    // The camera (Blender: the scene camera; DEFAULT_SENSOR_WIDTH 36 mm, focus 10 m without one)
    const CompInput* ci = x->in;
    float lens_mm = ci->camera_lens_mm > 0.0f ? ci->camera_lens_mm : 50.0f;
    float sensor_mm = ci->camera_sensor_mm > 0.0f ? ci->camera_sensor_mm : 36.0f;
    float focus = ci->focus_distance > 0.0f ? ci->focus_distance : 10.0f;
    rj.focal = fmaxf(1e-6f, lens_mm / 1000.0f);
    rj.f_stop = f_stop;
    rj.ppm = (img.w > img.h ? (float)img.w : (float)img.h) / (sensor_mm / 1000.0f);
    rj.v_focus = (rj.focal * focus) / (focus - rj.focal);
    float max_radius;
    if (rj.from_scale) {
        max_radius = max_blur;
    } else {
        float max_diameter = fabsf((rj.v_focus / (f_stop * rj.focal)) - (rj.focal / f_stop));
        max_radius = fminf((max_diameter / 2.0f) * rj.ppm, max_blur);
    }
    CompVal z, radius;
    bool ok = cv_realize(x, &in[1], img.w, img.h, img.xf, &z);
    if (ok && !z.image) {
        cv_single(&radius, CV_FLOAT, coc_radius(&rj, z.v[0]), 0, 0, 1);
    } else if (ok) {
        ok = cv_alloc_like(x, &radius, CV_FLOAT, &img);
        if (ok) {
            rj.z = &z, rj.out = &radius;
            comp_parallel_rows(img.h, radius_rows, &rj);
        }
        // From depth: an erode-blur so objects in focus keep their edges (Blender's morphological_blur)
        if (ok && !rj.from_scale) {
            CompVal blurred;
            ok = cv_alloc_like(x, &blurred, CV_FLOAT, &radius);
            if (ok) {
                memcpy(cv_data(&blurred), cv_data(&radius), sizeof(float) * (size_t)radius.w * radius.h);
                ok = comp_blur_separable(x, &blurred, max_radius, max_radius, CMP_BLUR_GAUSS);
                if (ok) {
                    float* b = cv_data(&blurred);
                    const float* r = cv_data(&radius);
                    for (size_t p = 0; p < (size_t)radius.w * radius.h; p++) b[p] = fminf(r[p], b[p]);
                    cv_release(&radius);
                    radius = blurred;
                } else {
                    cv_release(&blurred);
                }
            }
        }
    }
    cv_release(&z);
    int search = (int)ceilf(max_radius);
    CompVal kernel = { 0 };
    bool circle = bktype == 0;
    if (ok) ok = comp_bokeh_kernel(x, search * 2 + 1, circle ? 3 : bktype, rotation, circle ? 1.0f : 0.0f, 0.0f, 0.0f, &kernel);
    if (ok) ok = cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        DefocusJob j = { &img, &radius, &kernel, &out[0], search, NULL, 0 };
        // The kernel table, 1 / 32 px steps (fewer for big radii: up to 64 MB)
        size_t cells = (size_t)(2 * search + 1) * (2 * search + 1) * 4;
        int quant = 32;
        while (quant > 1 && cells * ((size_t)search * quant + 1) * sizeof(float) > ((size_t)64 << 20)) quant /= 2;
        float* table = cells * ((size_t)search * quant + 1) * sizeof(float) <= ((size_t)64 << 20)
                           ? malloc(cells * ((size_t)search * quant + 1) * sizeof(float)) : NULL;
        if (table) {
            TableJob tj = { &kernel, table, search, quant };
            tl_parallel_for(search * quant + 1, table_item, &tj);
            j.table = table, j.quant = quant;
        }
        comp_parallel_rows(img.h, defocus_rows, &j);
        free(table);
    }
    cv_release(&kernel);
    cv_release(&radius);
    cv_release(&img);
    return ok;
}
