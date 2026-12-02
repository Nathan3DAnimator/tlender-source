#include "camera_view.h"

#include <math.h>
#include <string.h>

void camera_world_frame(const Object* cam, vec3* pos, vec3* right, vec3* up, vec3* fwd) {
    mat4 m = object_matrix(cam);
    *pos = object_world_pos(cam);
    *right = v3_norm(v3(m.m[0], m.m[1], m.m[2]));
    *up = v3_norm(v3(m.m[4], m.m[5], m.m[6]));
    *fwd = v3_scale(v3_norm(v3(m.m[8], m.m[9], m.m[10])), -1.0f);
}

bool camera_plane_corners(const Scene* s, int ci, int w, int h, float depth, vec3 out[4]) {
    if (ci < 0 || ci >= s->object_count) return false;
    const Object* co = &s->objects[ci];
    if (co->cam.type == CAM_PANO) return false;
    CameraView v;
    camera_view_params(&co->cam, co->cam_lens_mm, w, h, &v);
    vec3 pos, right, up, fwd;
    camera_world_frame(co, &pos, &right, &up, &fwd);
    static const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { -1, -1, 1, 1 };
    float k = co->cam.type == CAM_ORTHO ? 1.0f : depth;
    for (int i = 0; i < 4; i++) {
        float x = (sx[i] * v.half_w + v.off_x) * k, y = (sy[i] * v.half_h + v.off_y) * k;
        out[i] = v3_add(pos, v3_add(v3_scale(fwd, depth), v3_add(v3_scale(right, x), v3_scale(up, y))));
    }
    return true;
}

float camera_point_depth(const Scene* s, int ci, vec3 p) {
    if (ci < 0 || ci >= s->object_count) return 0.0f;
    vec3 pos, right, up, fwd;
    camera_world_frame(&s->objects[ci], &pos, &right, &up, &fwd);
    return v3_dot(v3_sub(p, pos), fwd);
}

#define GOLDEN 1.61803398875f

// Blender's drawviewborder_triangle in a frame of w x h with y up (x1, y1 the bottom-left corner).
static int guide_triangle(float w, float h, bool golden, bool b, float (*seg)[4], int n, int cap) {
    float x1 = 0, y1 = 0, x2 = w, y2 = h, ofs;
    float s[6][2];
    if (w > h) {
        ofs = golden ? w * (1.0f - 1.0f / GOLDEN) : h * (h / w);
        if (b) {
            float t = y1;
            y1 = y2;
            y2 = t;
        }
        float p[6][2] = { { x1, y1 }, { x2, y2 }, { x2, y1 }, { x1 + (w - ofs), y2 }, { x1, y2 }, { x1 + ofs, y1 } };
        memcpy(s, p, sizeof s);
    } else {
        ofs = golden ? h * (1.0f - 1.0f / GOLDEN) : w * (w / h);
        if (b) {
            float t = x1;
            x1 = x2;
            x2 = t;
        }
        float p[6][2] = { { x1, y1 }, { x2, y2 }, { x2, y1 }, { x1, y1 + ofs }, { x1, y2 }, { x2, y1 + (h - ofs) } };
        memcpy(s, p, sizeof s);
    }
    for (int i = 0; i < 3 && n < cap; i++, n++) {
        seg[n][0] = s[2 * i][0] / w;
        seg[n][1] = 1.0f - s[2 * i][1] / h;
        seg[n][2] = s[2 * i + 1][0] / w;
        seg[n][3] = 1.0f - s[2 * i + 1][1] / h;
    }
    return n;
}

static int guide_add(float (*seg)[4], int n, int cap, float x0, float y0, float x1, float y1) {
    if (n >= cap) return n;
    seg[n][0] = x0, seg[n][1] = y0, seg[n][2] = x1, seg[n][3] = y1;
    return n + 1;
}

int camera_guide_lines(uint32_t mask, float aspect, float (*seg)[4], int cap) {
    int n = 0;
    float w = aspect > 1e-6f ? aspect : 1.0f, h = 1.0f;
    if (mask & CAM_GUIDE_CENTER) {
        n = guide_add(seg, n, cap, 0.5f, 0.0f, 0.5f, 1.0f);
        n = guide_add(seg, n, cap, 0.0f, 0.5f, 1.0f, 0.5f);
    }
    if (mask & CAM_GUIDE_CENTER_DIAG) {
        n = guide_add(seg, n, cap, 0.0f, 0.0f, 1.0f, 1.0f);
        n = guide_add(seg, n, cap, 0.0f, 1.0f, 1.0f, 0.0f);
    }
    if (mask & CAM_GUIDE_THIRDS)
        for (int i = 1; i <= 2; i++) {
            n = guide_add(seg, n, cap, i / 3.0f, 0.0f, i / 3.0f, 1.0f);
            n = guide_add(seg, n, cap, 0.0f, i / 3.0f, 1.0f, i / 3.0f);
        }
    if (mask & CAM_GUIDE_GOLDEN) {
        float f = 1.0f - 1.0f / GOLDEN;
        n = guide_add(seg, n, cap, f, 0.0f, f, 1.0f);
        n = guide_add(seg, n, cap, 1.0f - f, 0.0f, 1.0f - f, 1.0f);
        n = guide_add(seg, n, cap, 0.0f, f, 1.0f, f);
        n = guide_add(seg, n, cap, 0.0f, 1.0f - f, 1.0f, 1.0f - f);
    }
    if (mask & CAM_GUIDE_GOLDEN_TRI_A) n = guide_triangle(w, h, true, false, seg, n, cap);
    if (mask & CAM_GUIDE_GOLDEN_TRI_B) n = guide_triangle(w, h, true, true, seg, n, cap);
    if (mask & CAM_GUIDE_HARMONY_TRI_A) n = guide_triangle(w, h, false, false, seg, n, cap);
    if (mask & CAM_GUIDE_HARMONY_TRI_B) n = guide_triangle(w, h, false, true, seg, n, cap);
    return n;
}

RenderDisplay render_display_fit(int img_w, int img_h, float avail_w, float avail_h, float origin_x, float origin_y,
                                 float zoom, float pan_x, float pan_y) {
    RenderDisplay d;
    float iw = (float)(img_w > 0 ? img_w : 1), ih = (float)(img_h > 0 ? img_h : 1);
    float k = zoom;
    if (!(k > 0.0f)) {
        k = fminf(avail_w / iw, avail_h / ih);
        if (k >= 1.0f) k = floorf(k); // whole factors: every image pixel covers the same screen pixels
        if (!(k > 0.0f)) k = 1.0f;
    }
    d.zoom = k;
    d.w = iw * k;
    d.h = ih * k;
    d.x = floorf(origin_x + (avail_w - d.w) * 0.5f + pan_x + 0.5f);
    d.y = floorf(origin_y + fmaxf(0.0f, (avail_h - d.h) * 0.5f) + pan_y + 0.5f);
    d.nearest = k >= 1.0f;
    return d;
}

void camera_display_shape(const Scene* s, int ci, vec3 q[4], vec3* origin, vec3 tri[3], float* fac_out) {
    const Object* o = &s->objects[ci];
    const CameraSettings* c = &o->cam;
    const RenderSettings* rs = &s->render;
    int rw = rs->res_x * rs->res_percent / 100, rh = rs->res_y * rs->res_percent / 100;
    if (rw < 1) rw = 1;
    if (rh < 1) rh = 1;
    float aspx = (float)rw, aspy = (float)rh;
    bool fit_h = camera_fit_horizontal(c, aspx / aspy);
    float asp0 = fit_h ? 1.0f : aspx / aspy, asp1 = fit_h ? aspy / aspx : 1.0f;
    float ds = c->display_size > 0.0f ? c->display_size : 1.0f;
    float facx, facy, shx, shy, depth, fac;
    if (c->type == CAM_ORTHO) {
        facx = 0.5f * c->ortho_scale * asp0;
        facy = 0.5f * c->ortho_scale * asp1;
        shx = c->shift_x * c->ortho_scale;
        shy = c->shift_y * c->ortho_scale;
        depth = -ds;
        fac = 0.5f * c->ortho_scale;
    } else {
        float half_sensor = 0.5f * camera_sensor_size(c);
        fac = ds * 0.5f;
        float lens = c->type == CAM_PANO ? 18.0f : o->cam_lens_mm;
        depth = -fac * lens / (half_sensor > 1e-3f ? half_sensor : 1e-3f);
        facx = fac * asp0;
        facy = fac * asp1;
        shx = c->shift_x * fac * 2.0f;
        shy = c->shift_y * fac * 2.0f;
    }
    mat4 m = object_matrix(o);
    static const float sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
    for (int i = 0; i < 4; i++) q[i] = mat4_mul_point(m, v3(sx[i] * facx + shx, sy[i] * facy + shy, depth));
    *origin = mat4_mul_point(m, v3(c->type == CAM_ORTHO ? shx : 0.0f, c->type == CAM_ORTHO ? shy : 0.0f, 0.0f));
    float ty = facy * 1.1f + shy, tw = 0.7f * facx;
    tri[0] = mat4_mul_point(m, v3(shx - tw, ty, depth));
    tri[1] = mat4_mul_point(m, v3(shx + tw, ty, depth));
    tri[2] = mat4_mul_point(m, v3(shx, ty + 0.7f * fac * (asp0 < 1.0f ? asp0 : 1.0f), depth));
    if (fac_out) *fac_out = ds;
}
