// The cameras in the 3D view (camera.h): each camera's shape as Blender draws it (BKE_camera_view_frame_ex: a frame of
// fixed size at the depth its lens gives, its shift and the render's aspect, the lines to its origin and the triangle
// on top; the clipping limits with the focus point) and, for the cameras with depth of field, the focus plane: a
// translucent purple rectangle of the frame at the focus distance, depth tested so it shows where it cuts through the
// scene, with the near and far limits of the depth of field.
#include <math.h>
#include <string.h>

#include "camera_view.h"
#include "renderer.h"
#include "renderer_internal.h"
#include "render.h"

static void put(LineVertex* v, vec3 p, const float c[4]) {
    v->pos[0] = p.x, v->pos[1] = p.y, v->pos[2] = p.z;
    memcpy(v->col, c, sizeof v->col);
}

static void render_size(const Scene* s, int* w, int* h) {
    const RenderSettings* rs = &s->render;
    *w = rs->res_x * rs->res_percent / 100;
    *h = rs->res_y * rs->res_percent / 100;
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
}

void rnd_camera_shape(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const Scene* s, int ci, const float col[4],
                      float width) {
    const Object* o = &s->objects[ci];
    const CameraSettings* c = &o->cam;
    vec3 q[4], origin, tri[3];
    float ds;
    camera_display_shape(s, ci, q, &origin, tri, &ds); // the same lines the 3D view picks it by
    LineVertex lv[32];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        put(&lv[n++], q[i], col);
        put(&lv[n++], q[(i + 1) % 4], col);
        put(&lv[n++], origin, col);
        put(&lv[n++], q[i], col);
    }
    // the triangle on top (which way is up)
    vec3 t0 = tri[0], t1 = tri[1], t2 = tri[2];
    put(&lv[n++], t0, col), put(&lv[n++], t1, col);
    put(&lv[n++], t1, col), put(&lv[n++], t2, col);
    put(&lv[n++], t2, col), put(&lv[n++], t0, col);
    rnd_draw_world_verts(r, ctx, cmd, v, lv, (uint32_t)n, false, width);
    if (ci == s->active && o->selected) { // the active camera's triangle filled, as Blender
        LineVertex tri[3];
        float fc[4] = { col[0], col[1], col[2], col[3] * 0.8f };
        put(&tri[0], t0, fc), put(&tri[1], t1, fc), put(&tri[2], t2, fc);
        rnd_draw_world_verts(r, ctx, cmd, v, tri, 3, true, 1.0f);
    }
    if (c->flags & CAM_SHOW_LIMITS) { // the clipping range along the axis and the focus point (Blender's limits)
        vec3 pos, right, up, fwd;
        camera_world_frame(o, &pos, &right, &up, &fwd);
        static const float lc[4] = { 0.95f, 0.85f, 0.35f, 0.9f };
        float end = fminf(c->clip_end, c->clip_start + 1e4f);
        LineVertex ll[6];
        put(&ll[0], v3_add(pos, v3_scale(fwd, c->clip_start)), lc);
        put(&ll[1], v3_add(pos, v3_scale(fwd, end)), lc);
        float f = scene_camera_focus(s, o);
        float k = 0.05f * ds * fmaxf(f, 1.0f) * 0.25f;
        vec3 fp = v3_add(pos, v3_scale(fwd, f));
        put(&ll[2], v3_sub(fp, v3_scale(right, k)), lc), put(&ll[3], v3_add(fp, v3_scale(right, k)), lc);
        put(&ll[4], v3_sub(fp, v3_scale(up, k)), lc), put(&ll[5], v3_add(fp, v3_scale(up, k)), lc);
        rnd_draw_world_verts(r, ctx, cmd, v, ll, 6, false, 1.0f);
    }
}

// One rectangle (corners q): its outline and, with fill > 0, two translucent triangles.
static int plane_verts(LineVertex* lv, int n, const vec3 q[4], const float col[4], float fill, LineVertex* tv, int* nt) {
    for (int i = 0; i < 4; i++) {
        put(&lv[n++], q[i], col);
        put(&lv[n++], q[(i + 1) % 4], col);
    }
    if (fill > 0.0f) {
        float fc[4] = { col[0], col[1], col[2], fill };
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) put(&tv[(*nt)++], q[idx[i]], fc);
    }
    return n;
}

void rnd_camera_focus(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const Scene* s, bool plane, bool limits) {
    if (!plane && !limits) return;
    int rw, rh;
    render_size(s, &rw, &rh);
    int view_cam = v->camera_view ? render_find_camera(s) : -1;
    for (int ci = 0; ci < s->object_count; ci++) {
        const Object* o = &s->objects[ci];
        if (o->type != OBJ_CAMERA || !o->visible || !o->cam.use_dof || o->cam.type == CAM_PANO) continue;
        if (!(o->selected || ci == view_cam)) continue;
        const CameraSettings* c = &o->cam;
        float f = scene_camera_focus(s, o);
        LineVertex lv[40], tv[24];
        int n = 0, nt = 0;
        vec3 q[4];
        bool through = ci == view_cam; // seen face on: a fainter fill (it covers the whole frame)
        if (plane && (c->flags & CAM_SHOW_FOCUS_PLANE) && camera_plane_corners(s, ci, rw, rh, f, q)) {
            static const float pc[4] = { 0.66f, 0.32f, 1.0f, 0.95f };
            n = plane_verts(lv, n, q, pc, through ? 0.10f : 0.22f, tv, &nt);
        }
        if (limits && (c->flags & CAM_SHOW_DOF_LIMITS)) {
            float nr, fr;
            camera_dof_limits(c, o->cam_lens_mm, f, &nr, &fr);
            static const float lc[4] = { 0.80f, 0.62f, 1.0f, 0.55f };
            vec3 qn[4], qf[4];
            bool hn = nr > c->clip_start && camera_plane_corners(s, ci, rw, rh, nr, qn);
            bool hf = !isinf(fr) && fr < c->clip_end && camera_plane_corners(s, ci, rw, rh, fr, qf);
            if (hn) n = plane_verts(lv, n, qn, lc, through ? 0.0f : 0.05f, tv, &nt);
            if (hf) n = plane_verts(lv, n, qf, lc, through ? 0.0f : 0.05f, tv, &nt);
            if (hn && hf && !through) // the sharp volume's edges
                for (int i = 0; i < 4; i++) {
                    put(&lv[n++], qn[i], lc);
                    put(&lv[n++], qf[i], lc);
                }
        }
        if (nt) rnd_draw_world_verts(r, ctx, cmd, v, tv, (uint32_t)nt, true, 1.0f);
        if (n) rnd_draw_world_verts(r, ctx, cmd, v, lv, (uint32_t)n, false, 1.5f);
    }
}
