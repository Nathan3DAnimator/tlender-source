#include "view3d.h"
#include "camera_view.h"

static unsigned s_select_off; // object types a click or a box doesn't select (the Status Line's masks)

void view3d_set_select_mask(unsigned off_types) { s_select_off = off_types; }
unsigned view3d_select_mask(void) { return s_select_off; }
bool view3d_type_selectable(int type) { return type < 0 || type >= 32 || !(s_select_off & (1u << type)); }
#include "manip.h"

#include "i18n.h"
#include "gpencil_draw.h"
#include "gpencil_ux.h"
#include "volume_object.h"
#include "edit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void view3d_init(View3D* v) {
    memset(v, 0, sizeof *v);
    // Close to Blender's startup view: looking at the origin from the front-right, slightly above.
    v->target = v3(0, 0, 0);
    v->dist = 17.0f;
    v->yaw = TL_DEG2RAD(-50.0f);
    v->pitch = TL_DEG2RAD(26.0f);
    v->fov = TL_DEG2RAD(40.0f);
    v->axis = -1;
    v->plane = -1;
    v->manip.part = -1;
    v->orient[0] = v3(1, 0, 0);
    v->orient[1] = v3(0, 1, 0);
    v->orient[2] = v3(0, 0, 1);
    v->xf_scale = v3(1, 1, 1);
    v->show_grid = true;
    v->show_bones = true;
    v->show_gp_onion = true;
    v->bones_over_alpha = 0.35f;
    v->fade_alpha = 0.5f; // Blender's Fade Geometry default
    v->shading = VP_SOLID;
    v->shading_prev = VP_WIREFRAME;
    v->solid_color = SOLID_COLOR_MATERIAL; // Blender's default
    shading_defaults(&v->shade);
    overlays_defaults(&v->ov);
    gizmos_defaults(&v->gz);
    v->fb_scale_x = v->fb_scale_y = 1.0f;
    v->w = v->h = 1.0f;
    v->cam_zoom = 1.0f;
}


void view3d_set_rect(View3D* v, float x, float y, float w, float h, float fb_sx, float fb_sy) {
    v->x = x;
    v->y = y;
    v->w = w > 1.0f ? w : 1.0f;
    v->h = h > 1.0f ? h : 1.0f;
    v->fb_scale_x = fb_sx;
    v->fb_scale_y = fb_sy;
}

void view3d_update(View3D* v) {
    float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
    vec3 dir = v3(cp * cy, cp * sy, sp);
    vec3 up_hint = v3(-sp * cy, -sp * sy, cp); // perpendicular to dir: no singularity at the poles
    v->eye = v3_add(v->target, v3_scale(dir, v->dist));
    v->forward = v3_scale(dir, -1.0f);
    v->right = v3_norm(v3_cross(v->forward, up_hint));
    v->up = v3_cross(v->right, v->forward);
    v->view = mat4_look_at(v->eye, v->target, up_hint);

    float aspect = v->w / v->h;
    if (v->camera_view) {
        // The camera's roll turns the view about its axis.
        float cr = cosf(v->cam_roll), sr = sinf(v->cam_roll);
        v->up = v3_norm(v3_add(v3_scale(v->up, cr), v3_scale(v3_cross(v->forward, v->up), sr)));
        v->right = v3_norm(v3_cross(v->forward, v->up));
        v->view = mat4_look_at(v->eye, v3_add(v->eye, v->forward), v->up);
        // Fit the whole camera frame in the viewport, centered on it (its shift makes the frustum off-center), with a
        // small margin like Blender's passepartout.
        float render_aspect = v->cam_half_w / v->cam_half_h;
        float vh = render_aspect > aspect ? v->cam_half_w / aspect : v->cam_half_h;
        vh *= v->cam_exact ? 1.0f : 1.08f; // the playblast fills its image with the frame
        // the camera view's own zoom and pan (the wheel and Shift+middle through the camera)
        if (!(v->cam_zoom > 0.0f)) v->cam_zoom = 1.0f;
        float vh_base = vh;
        vh /= v->cam_zoom;
        v->cam_view_cx = v->cam_pan_x * vh_base;
        v->cam_view_cy = v->cam_pan_y * vh_base;
        float vw = vh * aspect;
        v->cam_view_hw = vw;
        v->cam_view_hh = vh;
        v->fov = 2.0f * atanf(v->cam_ortho ? vh / 10.0f : vh);
        v->frame_h = v->h * v->cam_half_h / vh;
        v->frame_w = v->frame_h * render_aspect;
        v->frame_cx = v->x + v->w * 0.5f - v->cam_view_cx / vw * v->w * 0.5f;
        v->frame_cy = v->y + v->h * 0.5f + v->cam_view_cy / vh * v->h * 0.5f;
        float ox = v->cam_off_x + v->cam_view_cx, oy = v->cam_off_y + v->cam_view_cy;
        float l = ox - vw, r = ox + vw, b = oy - vh, t = oy + vh;
        float zn = v->cam_clip_start > 1e-3f ? v->cam_clip_start : 1e-3f;
        float zf = v->cam_clip_end > zn * 1.01f ? v->cam_clip_end : zn * 1000.0f;
        if (v->cam_ortho) {
            v->proj = mat4_ortho(l, r, b, t, zn, zf);
        } else { // off-center perspective (mat4_perspective's conventions: Vulkan's y, depth 0..1)
            mat4 p;
            memset(&p, 0, sizeof p);
            p.m[0] = 2.0f / (r - l);
            p.m[8] = (r + l) / (r - l);
            p.m[5] = -2.0f / (t - b);
            p.m[9] = -(t + b) / (t - b);
            p.m[10] = zf / (zn - zf);
            p.m[11] = -1.0f;
            p.m[14] = zn * zf / (zn - zf);
            v->proj = p;
        }
    } else if (v->ortho) {
        float hh = v->dist * tanf(v->fov * 0.5f);
        v->proj = mat4_ortho(-hh * aspect, hh * aspect, -hh, hh, -2000.0f, 2000.0f);
    } else {
        v->proj = mat4_perspective(v->fov, aspect, 0.02f, 2000.0f);
    }
    v->viewproj = mat4_mul(v->proj, v->view);
    if (!mat4_inverse(v->viewproj, &v->inv_viewproj)) v->inv_viewproj = mat4_identity();
    v->grid_fade = fmaxf(60.0f, v->dist * 4.0f);
}

bool view3d_contains(const View3D* v, float mx, float my) {
    return mx >= v->x && my >= v->y && mx < v->x + v->w && my < v->y + v->h;
}

bool view3d_project(const View3D* v, vec3 p, float* sx, float* sy) {
    vec4 c = mat4_mul_v4(v->viewproj, (vec4){ p.x, p.y, p.z, 1.0f });
    if (c.w <= 1e-5f) return false;
    *sx = v->x + (c.x / c.w * 0.5f + 0.5f) * v->w;
    *sy = v->y + (c.y / c.w * 0.5f + 0.5f) * v->h;
    return true;
}

void view3d_ray(const View3D* v, float mx, float my, vec3* origin, vec3* dir) {
    float nx = (mx - v->x) / v->w * 2.0f - 1.0f;
    float ny = (my - v->y) / v->h * 2.0f - 1.0f;
    vec3 a = mat4_mul_point(v->inv_viewproj, v3(nx, ny, 0.0f));
    vec3 b = mat4_mul_point(v->inv_viewproj, v3(nx, ny, 1.0f));
    *origin = a;
    *dir = v3_norm(v3_sub(b, a));
}

float view3d_pixel_size(const View3D* v, vec3 p) {
    float half = tanf(v->fov * 0.5f);
    if (v->camera_view && v->cam_ortho) return 2.0f * v->cam_view_hh / v->h;
    if (v->ortho) return 2.0f * v->dist * half / v->h;
    float depth = v3_dot(v3_sub(p, v->eye), v->forward);
    if (depth < 0.01f) depth = 0.01f;
    return 2.0f * depth * half / v->h;
}

void view3d_enter_camera(View3D* v, vec3 pos, vec3 forward, float half_w, float half_h) {
    view3d_enter_camera_ex(v, pos, forward, v3(0, 0, 0), half_w, half_h, 0.0f, 0.0f, false, 0.02f, 2000.0f);
}

void view3d_enter_camera_ex(View3D* v, vec3 pos, vec3 forward, vec3 up, float half_w, float half_h, float off_x,
                            float off_y, bool ortho, float clip_start, float clip_end) {
    if (!v->camera_view) v->saved_fov = v->fov;
    vec3 f = v3_norm(forward);
    vec3 dir = v3_scale(f, -1.0f); // from target to eye
    v->pitch = asinf(clampf(dir.z, -1.0f, 1.0f));
    v->yaw = atan2f(dir.y, dir.x);
    v->dist = 10.0f;
    v->target = v3_add(pos, v3_scale(f, v->dist)); // eye lands exactly on the camera
    v->ortho = false;
    v->auto_ortho = false;
    v->camera_view = true;
    v->cam_half_w = half_w;
    v->cam_half_h = half_h;
    v->cam_off_x = off_x;
    v->cam_off_y = off_y;
    v->cam_ortho = ortho;
    v->cam_clip_start = clip_start;
    v->cam_clip_end = clip_end;
    // the roll: the angle about the axis from the yaw / pitch view's up (view3d_update's) to the camera's up
    v->cam_roll = 0.0f;
    if (v3_dot(up, up) > 1e-12f) {
        float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
        vec3 up_hint = v3(-sp * cy, -sp * sy, cp);
        vec3 right = v3_norm(v3_cross(f, up_hint));
        vec3 up0 = v3_cross(right, f);
        vec3 u = v3_norm(up);
        v->cam_roll = atan2f(v3_dot(v3_cross(up0, u), f), v3_dot(up0, u));
    }
    v->view_name = N_("Câmera");
}

void view3d_leave_camera(View3D* v) {
    if (!v->camera_view) return;
    v->camera_view = false;
    v->fov = v->saved_fov > 0.0f ? v->saved_fov : TL_DEG2RAD(40.0f);
    v->view_name = NULL;
}

void view3d_orbit(View3D* v, float dx, float dy) {
    view3d_leave_camera(v);
    v->yaw -= dx * 0.0075f;
    v->pitch = clampf(v->pitch + dy * 0.0075f, -TL_PI * 0.5f, TL_PI * 0.5f);
    if (v->auto_ortho) {
        v->ortho = false;
        v->auto_ortho = false;
    }
    v->view_name = NULL;
}

void view3d_look(View3D* v, float dx, float dy) {
    // Turn the head: the eye stays, the target swings around it.
    float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
    // Looking through the camera stays there (the walk then moves the camera object).
    vec3 eye = v3_add(v->target, v3_scale(v3(cp * cy, cp * sy, sp), v->dist));
    v->yaw -= dx * 0.0075f;
    v->pitch = clampf(v->pitch + dy * 0.0075f, -TL_PI * 0.5f, TL_PI * 0.5f);
    if (!v->camera_view) v->view_name = NULL;
    cp = cosf(v->pitch);
    sp = sinf(v->pitch);
    cy = cosf(v->yaw);
    sy = sinf(v->yaw);
    v->target = v3_sub(eye, v3_scale(v3(cp * cy, cp * sy, sp), v->dist));
}

void view3d_walk(View3D* v, float forward, float right, float up) {
    float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
    vec3 fwd = v3(-cp * cy, -cp * sy, -sp);           // where the view looks (pitch included: it flies)
    vec3 rgt = v3_norm(v3_cross(fwd, v3(0, 0, 1)));   // level, whatever the pitch
    if (fabsf(cp) < 1e-4f) rgt = v3(sy, -cy, 0);      // looking straight up or down
    v->target = v3_add(v->target, v3_add(v3_add(v3_scale(fwd, forward), v3_scale(rgt, right)), v3(0, 0, up)));
}

mat4 view3d_camera_matrix(const View3D* v) {
    // Camera axes: +X right, +Y up, -Z forward, at the eye (from yaw/pitch, so it is right before view3d_update).
    float cp = cosf(v->pitch), sp = sinf(v->pitch), cy = cosf(v->yaw), sy = sinf(v->yaw);
    vec3 dir = v3(cp * cy, cp * sy, sp);
    vec3 up_hint = v3(-sp * cy, -sp * sy, cp);
    vec3 eye = v3_add(v->target, v3_scale(dir, v->dist));
    vec3 right = v3_norm(v3_cross(v3_scale(dir, -1.0f), up_hint));
    vec3 up = v3_cross(right, v3_scale(dir, -1.0f));
    if (v->camera_view && v->cam_roll != 0.0f) { // the camera's roll (view3d_enter_camera_ex)
        vec3 f = v3_scale(dir, -1.0f);
        float cr = cosf(v->cam_roll), sr = sinf(v->cam_roll);
        up = v3_norm(v3_add(v3_scale(up, cr), v3_scale(v3_cross(f, up), sr)));
        right = v3_norm(v3_cross(f, up));
    }
    mat4 r = mat4_identity();
    r.m[0] = right.x; r.m[1] = right.y; r.m[2] = right.z;
    r.m[4] = up.x;    r.m[5] = up.y;    r.m[6] = up.z;
    r.m[8] = dir.x;   r.m[9] = dir.y;   r.m[10] = dir.z;
    r.m[12] = eye.x;  r.m[13] = eye.y;  r.m[14] = eye.z;
    return r;
}

void view3d_pan(View3D* v, float dx, float dy) {
    view3d_leave_camera(v);
    float px = view3d_pixel_size(v, v->target);
    v->target = v3_add(v->target, v3_add(v3_scale(v->right, -dx * px), v3_scale(v->up, dy * px)));
}

void view3d_zoom(View3D* v, float factor) {
    view3d_leave_camera(v);
    v->dist = clampf(v->dist * factor, 0.01f, 100000.0f);
}

static void view_basis(float yaw, float pitch, vec3* right, vec3* up, vec3* forward) {
    float cp = cosf(pitch), sp = sinf(pitch), cy = cosf(yaw), sy = sinf(yaw);
    vec3 dir = v3(cp * cy, cp * sy, sp);
    vec3 up_hint = v3(-sp * cy, -sp * sy, cp);
    *forward = v3_scale(dir, -1.0f);
    *right = v3_norm(v3_cross(*forward, up_hint));
    *up = v3_cross(*right, *forward);
}

void view3d_orbit_around(View3D* v, float dx, float dy, vec3 pivot) {
    // Rotate the whole view rig about the pivot: express target - pivot in the old view basis and
    // rebuild it in the new one, so the pivot keeps its place on screen.
    vec3 r0, u0, f0, r1, u1, f1;
    view_basis(v->yaw, v->pitch, &r0, &u0, &f0);
    vec3 off = v3_sub(v->target, pivot);
    float a = v3_dot(off, r0), b = v3_dot(off, u0), c = v3_dot(off, f0);
    view3d_orbit(v, dx, dy);
    view_basis(v->yaw, v->pitch, &r1, &u1, &f1);
    v->target = v3_add(pivot, v3_add(v3_add(v3_scale(r1, a), v3_scale(u1, b)), v3_scale(f1, c)));
}

void view3d_zoom_at(View3D* v, float factor, float mx, float my) {
    float px = view3d_pixel_size(v, v->target);
    float sx = mx - (v->x + v->w * 0.5f), sy = (v->y + v->h * 0.5f) - my;
    vec3 under = v3_add(v->target, v3_add(v3_scale(v->right, sx * px), v3_scale(v->up, sy * px)));
    float old_dist = v->dist;
    view3d_zoom(v, factor);
    float k = v->dist / old_dist;
    v->target = v3_add(under, v3_scale(v3_sub(v->target, under), k));
}

void view3d_axis_view(View3D* v, int numpad, bool opposite) {
    view3d_leave_camera(v);
    switch (numpad) {
    case 1:
        v->yaw = opposite ? TL_PI * 0.5f : -TL_PI * 0.5f;
        v->pitch = 0.0f;
        v->view_name = opposite ? N_("Trás") : N_("Frente");
        break;
    case 3:
        v->yaw = opposite ? TL_PI : 0.0f;
        v->pitch = 0.0f;
        v->view_name = opposite ? N_("Esquerda") : N_("Direita");
        break;
    case 7:
        v->yaw = -TL_PI * 0.5f;
        v->pitch = opposite ? -TL_PI * 0.5f : TL_PI * 0.5f;
        v->view_name = opposite ? N_("Baixo") : N_("Topo");
        break;
    default: return;
    }
    if (!v->ortho) {
        v->ortho = true;
        v->auto_ortho = true;
    }
}

void view3d_frame_bounds(View3D* v, vec3 bmin, vec3 bmax) {
    view3d_leave_camera(v);
    vec3 center = v3_scale(v3_add(bmin, bmax), 0.5f);
    float radius = v3_len(v3_sub(bmax, bmin)) * 0.5f;
    if (radius < 0.1f) radius = 0.1f;
    v->target = center;
    v->dist = radius / sinf(v->fov * 0.5f) * 1.1f;
}

// Camera: pyramid with the apex at the origin looking down local -Z, plus the "up" triangle.
// Point light: three circles forming a wire sphere. renderer.c draws exactly these segments.
#define LIGHT_GIZMO_RADIUS 0.2f
#define LIGHT_GIZMO_SEGMENTS 24
static const vec3 CAMERA_FRAME[4] = { { -0.5f, -0.28f, -1.0f }, { 0.5f, -0.28f, -1.0f }, { 0.5f, 0.28f, -1.0f },
                                      { -0.5f, 0.28f, -1.0f } };

int view3d_gizmo_segments(ObjectType type, vec3* p, int max_segments) {
    int n = 0;
#define SEG(a, b)                                                                                                      \
    do {                                                                                                               \
        if (n < max_segments) {                                                                                        \
            p[n * 2] = (a);                                                                                            \
            p[n * 2 + 1] = (b);                                                                                        \
            n++;                                                                                                       \
        }                                                                                                              \
    } while (0)
    if (type == OBJ_CAMERA) {
        for (int i = 0; i < 4; i++) {
            SEG(v3(0, 0, 0), CAMERA_FRAME[i]);
            SEG(CAMERA_FRAME[i], CAMERA_FRAME[(i + 1) % 4]);
        }
        vec3 t0 = v3(-0.3f, 0.33f, -1.0f), t1 = v3(0.3f, 0.33f, -1.0f), t2 = v3(0.0f, 0.6f, -1.0f);
        SEG(t0, t1);
        SEG(t1, t2);
        SEG(t2, t0);
    } else if (type == OBJ_LIGHT) {
        for (int axis = 0; axis < 3; axis++) {
            for (int i = 0; i < LIGHT_GIZMO_SEGMENTS; i++) {
                float a0 = 2.0f * TL_PI * (float)i / LIGHT_GIZMO_SEGMENTS, a1 = 2.0f * TL_PI * (float)(i + 1) / LIGHT_GIZMO_SEGMENTS;
                vec3 p0, p1;
                if (axis == 0) { p0 = v3(cosf(a0), sinf(a0), 0); p1 = v3(cosf(a1), sinf(a1), 0); }
                else if (axis == 1) { p0 = v3(cosf(a0), 0, sinf(a0)); p1 = v3(cosf(a1), 0, sinf(a1)); }
                else { p0 = v3(0, cosf(a0), sinf(a0)); p1 = v3(0, cosf(a1), sinf(a1)); }
                SEG(v3_scale(p0, LIGHT_GIZMO_RADIUS), v3_scale(p1, LIGHT_GIZMO_RADIUS));
            }
        }
    }
#undef SEG
    return n;
}

static float seg2_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-9f ? clampf(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return sqrtf(cx * cx + cy * cy);
}

static bool in_screen_polygon(float px, float py, const float* xs, const float* ys, int n) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((ys[i] > py) != (ys[j] > py) && px < (xs[j] - xs[i]) * (py - ys[i]) / (ys[j] - ys[i]) + xs[i]) in = !in;
    return in;
}

// Screen distance from the mouse to the nearest projected edge of a mesh object (only edges whose
// distance can beat max_dist are measured; the screen bounds are checked first).
static float mesh_edge_distance(const View3D* v, const Scene* s, const Object* o, float mx, float my, float max_dist) {
    if (o->mesh < 0) return 1e30f;
    const Mesh* m = &s->meshes[o->mesh];
    vec3 bmin, bmax;
    object_world_bounds(s, o, &bmin, &bmax);
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int c = 0; c < 8; c++) {
        vec3 p = v3((c & 1) ? bmax.x : bmin.x, (c & 2) ? bmax.y : bmin.y, (c & 4) ? bmax.z : bmin.z);
        float sx, sy;
        if (!view3d_project(v, p, &sx, &sy)) {
            x0 = -1e30f; // partly behind the eye: no screen-space culling
            y0 = -1e30f;
            x1 = 1e30f;
            y1 = 1e30f;
            break;
        }
        x0 = fminf(x0, sx); y0 = fminf(y0, sy); x1 = fmaxf(x1, sx); y1 = fmaxf(y1, sy);
    }
    if (mx < x0 - max_dist || mx > x1 + max_dist || my < y0 - max_dist || my > y1 + max_dist) return 1e30f;
    mat4 model = object_matrix(o);
    float best = 1e30f;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        float ax, ay, bx, by;
        if (!view3d_project(v, mat4_mul_point(model, m->co[m->edges[e][0]]), &ax, &ay) ||
            !view3d_project(v, mat4_mul_point(model, m->co[m->edges[e][1]]), &bx, &by))
            continue;
        float d = seg2_dist(mx, my, ax, ay, bx, by);
        if (d < best) best = d;
    }
    for (uint32_t e = 0; e < m->loose_count; e++) { // wires: curves without geometry, loose edges
        float ax, ay, bx, by;
        if (!view3d_project(v, mat4_mul_point(model, m->co[m->loose[e][0]]), &ax, &ay) ||
            !view3d_project(v, mat4_mul_point(model, m->co[m->loose[e][1]]), &bx, &by))
            continue;
        float d = seg2_dist(mx, my, ax, ay, bx, by);
        if (d < best) best = d;
    }
    return best;
}

// Screen distance to the nearest of n world segments (2 points each).
static float segments_distance(const View3D* v, const vec3* pts, int n, float mx, float my) {
    float best = 1e30f;
    for (int i = 0; i < n; i++) {
        float ax, ay, bx, by;
        if (!view3d_project(v, pts[i * 2], &ax, &ay) || !view3d_project(v, pts[i * 2 + 1], &bx, &by)) continue;
        float d = seg2_dist(mx, my, ax, ay, bx, by);
        if (d < best) best = d;
    }
    return best;
}

// Armatures (their posed bones, head to tail) and empties (their axes): picked by their lines on screen.
static float lines_distance(const View3D* v, const Scene* s, const Object* o, float mx, float my) {
    mat4 model = object_matrix(o);
    float best = 1e30f;
    if (object_is_image_empty(o)) { // the image's quad: inside it, or near its frame
        vec3 c[4], pts[8];
        scene_image_empty_corners(s, o, c);
        float xs[4], ys[4];
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) ok = view3d_project(v, c[i], &xs[i], &ys[i]);
        if (ok && in_screen_polygon(mx, my, xs, ys, 4)) return 0.0f;
        for (int e = 0; e < 4; e++) pts[e * 2] = c[e], pts[e * 2 + 1] = c[(e + 1) & 3];
        return segments_distance(v, pts, 4, mx, my);
    }
    if (o->type == OBJ_EMPTY) {
        float r = o->empty_size > 0.0f ? o->empty_size : 1.0f;
        vec3 pts[6] = { v3(-r, 0, 0), v3(r, 0, 0), v3(0, -r, 0), v3(0, r, 0), v3(0, 0, -r), v3(0, 0, r) };
        for (int i = 0; i < 6; i++) pts[i] = mat4_mul_point(model, pts[i]);
        return segments_distance(v, pts, 3, mx, my);
    }
    if (o->type == OBJ_VOLUME) { // the box's edges
        vec3 lo, hi, pts[24];
        if (!volume_object_bounds((Scene*)s, (int)(o - s->objects), &lo, &hi)) return best;
        static const int E[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
        for (int e = 0; e < 12; e++)
            for (int k = 0; k < 2; k++) {
                int c = E[e][k];
                pts[e * 2 + k] = mat4_mul_point(model, v3((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z));
            }
        return segments_distance(v, pts, 12, mx, my);
    }
    const Armature* a = object_armature_c(s, o);
    if (!a) return best;
    for (int b = 0; b < a->bone_count; b++) {
        if (a->bones[b].hide) continue;
        vec3 seg[2] = { mat4_mul_point(model, bone_pose_head(&a->bones[b])), mat4_mul_point(model, bone_pose_tail(&a->bones[b])) };
        float d = segments_distance(v, seg, 1, mx, my);
        if (d < best) best = d;
    }
    return best;
}

// An armature is picked on the shapes its bones are drawn with (custom shapes, control shapes, the bone bodies), as
// Pose Mode picks a bone (bone_pick_all_ex), not only near the head-tail lines (tlender-reports suggestion 8). *t: the
// ray parameter of the bone under the mouse, so a mesh in front still wins and one behind doesn't.
static bool armature_shape_hit(const View3D* v, const Scene* s, const Object* o, vec3 rd, float mx, float my, float* t) {
    const Armature* a = object_armature_c(s, o);
    int bone;
    float depth;
    if (!a || bone_pick_all_shown(s, v, o, a, false, mx, my, 3.0f, &bone, NULL, &depth, 1) < 1) return false;
    *t = depth / fmaxf(v3_dot(rd, v->forward), 1e-3f);
    return true;
}

// A light's lines as the viewport draws them (renderer.c, draw_light_gizmo), in the world: the sphere at the light
// (not for an area light), the direction line of a sun, the cone of a spot, the emitting square or disk of an area
// light with its normal. Returns the segment count (2 points each).
static int light_wire(const Object* o, vec3* pts, int max_segments) {
    mat4 m = object_matrix(o);
    int n = 0;
#define LSEG(a, b)                                                                                                         do {                                                                                                                       if (n < max_segments) {                                                                                                    pts[n * 2] = mat4_mul_point(m, (a));                                                                                   pts[n * 2 + 1] = mat4_mul_point(m, (b));                                                                               n++;                                                                                                               }                                                                                                                  } while (0)
    if (o->light_type != LIGHT_AREA) {
        vec3 g[2 * 96];
        int k = view3d_gizmo_segments(OBJ_LIGHT, g, 96);
        for (int i = 0; i < k; i++) LSEG(g[i * 2], g[i * 2 + 1]);
    }
    if (o->light_type == LIGHT_SUN) {
        LSEG(v3(0, 0, 0), v3(0, 0, -3));
    } else if (o->light_type == LIGHT_SPOT) {
        float half = 0.5f * fminf(fmaxf(o->light_spot_size, TL_DEG2RAD(1.0f)), TL_DEG2RAD(179.0f));
        float len = 2.0f, base = 2.0f * len * tanf(half);
        if (base > 8.0f) {
            len *= 8.0f / base;
            base = 8.0f;
        }
        float r = 0.5f * base;
        for (int i = 0; i < 24; i++) {
            float a0 = 2.0f * TL_PI * (float)i / 24, a1 = 2.0f * TL_PI * (float)(i + 1) / 24;
            LSEG(v3(r * cosf(a0), r * sinf(a0), -len), v3(r * cosf(a1), r * sinf(a1), -len));
        }
        LSEG(v3(0, 0, 0), v3(r, 0, -len));
        LSEG(v3(0, 0, 0), v3(-r, 0, -len));
        LSEG(v3(0, 0, 0), v3(0, r, -len));
        LSEG(v3(0, 0, 0), v3(0, -r, -len));
    } else if (o->light_type == LIGHT_AREA) {
        bool two = o->light_shape == AREA_RECTANGLE || o->light_shape == AREA_ELLIPSE;
        bool disk = o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE;
        float hx = 0.5f * fmaxf(o->light_size, 1e-3f), hy = 0.5f * fmaxf(two ? o->light_size_y : o->light_size, 1e-3f);
        if (disk) {
            for (int i = 0; i < 24; i++) {
                float a0 = 2.0f * TL_PI * (float)i / 24, a1 = 2.0f * TL_PI * (float)(i + 1) / 24;
                LSEG(v3(hx * cosf(a0), hy * sinf(a0), 0), v3(hx * cosf(a1), hy * sinf(a1), 0));
            }
        } else {
            vec3 sq[4] = { v3(-hx, -hy, 0), v3(hx, -hy, 0), v3(hx, hy, 0), v3(-hx, hy, 0) };
            for (int i = 0; i < 4; i++) LSEG(sq[i], sq[(i + 1) % 4]);
        }
        LSEG(v3(0, 0, 0), v3(0, 0, -1));
    }
#undef LSEG
    return n;
}

// Hit test of a camera or light on the lines the viewport draws (tlender-reports #161: an area light was picked on a
// small sphere at its center while its square was drawn, and a camera on a fixed frame instead of the one its lens
// and display size give): exact (on a line within 3 px, inside the camera frame or the area light's shape, on the
// light's center) or near (a line within the tolerance). Returns the screen distance (0 for exact hits) or a huge
// value.
static float gizmo_distance(const View3D* v, const Scene* s, const Object* o, float mx, float my, bool* exact) {
    vec3 pts[2 * 128];
    int n = 0;
    vec3 face[4];
    int nface = 0;
    if (o->type == OBJ_CAMERA) {
        vec3 q[4], origin, tri[3];
        camera_display_shape(s, (int)(o - s->objects), q, &origin, tri, NULL);
        for (int i = 0; i < 4; i++) {
            pts[n * 2] = q[i], pts[n * 2 + 1] = q[(i + 1) % 4], n++;
            pts[n * 2] = origin, pts[n * 2 + 1] = q[i], n++;
        }
        for (int i = 0; i < 3; i++) pts[n * 2] = tri[i], pts[n * 2 + 1] = tri[(i + 1) % 3], n++;
        for (int i = 0; i < 4; i++) face[i] = q[i];
        nface = 4;
    } else if (o->type == OBJ_LIGHT) {
        n = light_wire(o, pts, 128);
        if (o->light_type == LIGHT_AREA && o->light_shape != AREA_DISK && o->light_shape != AREA_ELLIPSE) {
            for (int i = 0; i < 4; i++) face[i] = pts[i * 2]; // the square's corners, in order
            nface = 4;
        }
    }
    float best = segments_distance(v, pts, n, mx, my);
    *exact = best <= 3.0f;
    if (nface) {
        float xs[4], ys[4];
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) ok = view3d_project(v, face[i], &xs[i], &ys[i]);
        if (ok && in_screen_polygon(mx, my, xs, ys, 4)) *exact = true;
    }
    if (o->type == OBJ_LIGHT) {
        float cx, cy;
        vec3 at = object_world_pos(o);
        if (view3d_project(v, at, &cx, &cy)) {
            float scale = fmaxf(fabsf(o->scale.x), fmaxf(fabsf(o->scale.y), fabsf(o->scale.z)));
            float r = LIGHT_GIZMO_RADIUS * scale / view3d_pixel_size(v, at);
            if (r < 8.0f) r = 8.0f; // a distant light stays clickable
            if ((mx - cx) * (mx - cx) + (my - cy) * (my - cy) <= r * r) *exact = true;
        }
    }
    return *exact ? 0.0f : best;
}

// Pixels from the pointer to the origin of a Grease Pencil object that shows nothing (the viewport marks it there)
static float gpencil_origin_distance(const View3D* v, const Object* o, float mx, float my) {
    float x, y;
    if (!view3d_project(v, object_world_pos(o), &x, &y)) return 1e30f;
    return sqrtf((x - mx) * (x - mx) + (y - my) * (y - my));
}

int view3d_pick_ex(const View3D* v, const Scene* s, float mx, float my, float tolerance_px) {
    vec3 ro, rd;
    view3d_ray(v, mx, my, &ro, &rd);
    // Exact hits (mesh under the mouse, on a gizmo) win by depth; otherwise the nearest object within the
    // tolerance on screen. Mesh edges get a smaller tolerance than gizmos, larger in X-ray.
    int exact = -1, near = -1;
    float exact_t = 1e30f, near_d = 1e30f;
    bool exact_front = false; // the exact hit is drawn over the meshes: no mesh takes it back, whatever the order
    float mesh_tol = v->xray ? fmaxf(tolerance_px * 0.75f, 6.0f) : fminf(tolerance_px, 4.0f);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || o->coll_hide_select || !view3d_shows(v, o)) continue; // Disable Selection of its collections
        if (!view3d_type_selectable(o->type)) continue;                          // the selection masks
        if (object_has_mesh(o)) {
            float t = object_ray_hit(s, o, ro, rd, NULL);
            if (t >= 0.0f) {
                if (t < exact_t && !exact_front) { exact_t = t; exact = i; }
                continue;
            }
            float d = mesh_edge_distance(v, s, o, mx, my, mesh_tol);
            if (d <= mesh_tol && d < near_d) { near_d = d; near = i; }
        } else {
            // A gizmo at or behind the eye (the camera looked through, Numpad 0) cannot be clicked: its frame
            // projects over the whole view and would win every click.
            float t = v3_dot(v3_sub(object_world_pos(o), ro), rd);
            if (o->type == OBJ_GPENCIL && gpx_object_shows_nothing(s, o)) { // nothing drawn here: its origin's marker
                float d = gpencil_origin_distance(v, o, mx, my);
                if (d <= 8.0f && t < exact_t) exact_t = t, exact = i, exact_front = false;
                else if (d > 8.0f && d <= tolerance_px && d < near_d) near_d = d, near = i;
                continue;
            }
            if (o->type == OBJ_GPENCIL) { // its strokes: on one (3 px) it is an exact hit at its origin's depth
                float gd = gp_pick_px(s, o, v, s->frame_current, mx, my, tolerance_px);
                if (gd >= 0.0f && gd <= 3.0f && t < exact_t) exact_t = t, exact = i, exact_front = false;
                else if (gd > 3.0f && gd < near_d) near_d = gd, near = i;
                continue;
            }
            bool lines = o->type == OBJ_ARMATURE || o->type == OBJ_EMPTY || o->type == OBJ_VOLUME;
            if (t <= 1e-3f && !lines) continue;
            if (o->type == OBJ_ARMATURE && !v->show_bones) continue; // the Bones overlay is off: not drawn
            bool is_exact = false;
            float d = lines ? lines_distance(v, s, o, mx, my) : gizmo_distance(v, s, o, mx, my, &is_exact);
            if (lines) is_exact = d <= 3.0f;
            if (o->type == OBJ_ARMATURE && armature_shape_hit(v, s, o, rd, mx, my, &t)) is_exact = true;
            const Armature* arm = o->type == OBJ_ARMATURE ? object_armature_c(s, o) : NULL;
            bool in_front = (arm && (arm->in_front || v->bones_over)) || v->xray; // drawn over the meshes: it wins
            if (is_exact) {
                // A gizmo behind an opaque mesh is hidden, unless the click was right on its wire.
                if (t < exact_t || (in_front && exact >= 0 && s->objects[exact].type == OBJ_MESH)) {
                    exact_t = t;
                    exact = i;
                    exact_front = in_front;
                }
            } else if (d <= tolerance_px && d < near_d) {
                near_d = d;
                near = i;
            }
        }
    }
    return exact >= 0 ? exact : near;
}

int view3d_pick(const View3D* v, const Scene* s, float mx, float my) { return view3d_pick_ex(v, s, mx, my, 12.0f); }

typedef struct PickCand {
    int object;
    int exact;   // 0 exact hits (ordered by depth) before 1 near ones (ordered by screen distance)
    float key;
} PickCand;

static int pick_cand_cmp(const void* pa, const void* pb) {
    const PickCand *a = pa, *b = pb;
    if (a->exact != b->exact) return a->exact - b->exact;
    return a->key < b->key ? -1 : (a->key > b->key ? 1 : 0);
}

int view3d_pick_all(const View3D* v, const Scene* s, float mx, float my, float tolerance_px, int* out, int max) {
    if (max <= 0) return 0;
    vec3 ro, rd;
    view3d_ray(v, mx, my, &ro, &rd);
    PickCand* c = malloc(sizeof *c * (size_t)(s->object_count ? s->object_count : 1));
    if (!c) return 0;
    int n = 0;
    float mesh_tol = v->xray ? fmaxf(tolerance_px * 0.75f, 6.0f) : fminf(tolerance_px, 4.0f);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || o->coll_hide_select || !view3d_shows(v, o) || !view3d_type_selectable(o->type)) continue;
        if (object_has_mesh(o)) {
            float t = object_ray_hit(s, o, ro, rd, NULL); // every mesh along the ray, not only the nearest
            if (t >= 0.0f) {
                c[n++] = (PickCand){ i, 0, t };
                continue;
            }
            float d = mesh_edge_distance(v, s, o, mx, my, mesh_tol);
            if (d <= mesh_tol) c[n++] = (PickCand){ i, 1, d };
            continue;
        }
        float t = v3_dot(v3_sub(object_world_pos(o), ro), rd);
        if (o->type == OBJ_GPENCIL && gpx_object_shows_nothing(s, o)) {
            float d = gpencil_origin_distance(v, o, mx, my);
            if (d <= tolerance_px) c[n++] = (PickCand){ i, d <= 8.0f ? 0 : 1, d <= 8.0f ? t : d };
            continue;
        }
        if (o->type == OBJ_GPENCIL) {
            float gd = gp_pick_px(s, o, v, s->frame_current, mx, my, tolerance_px);
            if (gd >= 0.0f) c[n++] = (PickCand){ i, gd <= 3.0f ? 0 : 1, gd <= 3.0f ? t : gd };
            continue;
        }
        bool lines = o->type == OBJ_ARMATURE || o->type == OBJ_EMPTY || o->type == OBJ_VOLUME;
        if (t <= 1e-3f && !lines) continue;
        if (o->type == OBJ_ARMATURE && !v->show_bones) continue;
        bool is_exact = false;
        float d = lines ? lines_distance(v, s, o, mx, my) : gizmo_distance(v, s, o, mx, my, &is_exact);
        if (lines) is_exact = d <= 3.0f;
        if (o->type == OBJ_ARMATURE && armature_shape_hit(v, s, o, rd, mx, my, &t)) is_exact = true;
        if (is_exact && o->type == OBJ_ARMATURE && v->bones_over) c[n++] = (PickCand){ i, 0, 0.0f }; // over everything
        else if (is_exact) c[n++] = (PickCand){ i, 0, t };
        else if (d <= tolerance_px) c[n++] = (PickCand){ i, 1, d }; // bones inside a mesh land here, behind it
    }
    qsort(c, (size_t)n, sizeof *c, pick_cand_cmp);
    int count = n < max ? n : max;
    for (int k = 0; k < count; k++) out[k] = c[k].object;
    free(c);
    return count;
}

// ---------------------------------------------------------------------------
// Modal transforms (G / R / S), with X/Y/Z or custom axis constraints and Ctrl snapping.
// The transform itself is generic; the caller applies it to objects or vertices (xform.c).
// ---------------------------------------------------------------------------

static vec3 axis_vec(const View3D* v, int axis) {
    if (axis == AXIS_CUSTOM) return v->custom_axis;
    return v->orient[axis];
}

int view3d_modal_orientation(const View3D* v) {
    int cur = v->orient_cur >= 1 && v->orient_cur <= 2 ? v->orient_cur : 1;
    return v->orient_type[cur];
}

static const char* orient_label(int o) {
    static const char* names[ORIENT_COUNT] = { N_("Global"), N_("Local"), N_("Normal"), N_("Gimbal"),
                                               N_("Vista"),  N_("Cursor"), N_("Pai") };
    return o >= 0 && o < ORIENT_COUNT ? TR(names[o]) : "";
}

static void axis_label(const View3D* v, char* out, size_t cap) {
    static const char* planes[3] = { "YZ", "ZX", "XY" };
    static const char* names[3] = { "X", "Y", "Z" };
    const char* o = orient_label(view3d_modal_orientation(v));
    if (v->plane >= 0 && v->plane < 3) {
        snprintf(out, cap, TR(" no plano %s %s"), planes[v->plane], o);
        return;
    }
    if (v->axis >= 0 && v->axis < 3) snprintf(out, cap, TR(" ao longo de %s %s"), names[v->axis], o);
    else if (v->axis == AXIS_CUSTOM)
        snprintf(out, cap, TR(" ao longo da %s"), TR(v->custom_axis_name ? v->custom_axis_name : N_("normal")));
    else out[0] = '\0';
}

static void identity_axes(vec3 a[3]) {
    a[0] = v3(1, 0, 0);
    a[1] = v3(0, 1, 0);
    a[2] = v3(0, 0, 1);
}

void view3d_modal_begin(View3D* v, ModalMode mode, vec3 pivot, float mx, float my) {
    v->modal = mode;
    v->axis = -1;
    v->plane = -1;
    v->trackball = false;
    v->manip.part = -1;
    identity_axes(v->orient);
    v->orient_cur = 0;
    for (int k = 0; k < 3; k++) {
        v->orient_type[k] = k == 2 ? ORIENT_LOCAL : ORIENT_GLOBAL;
        identity_axes(v->orient_slot[k]);
    }
    v->pivot = pivot;
    v->start_mx = mx;
    v->start_my = my;
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_scale = v3(1, 1, 1);
    v->xf_axes = false;
    v->xf_coord = v3(0, 0, 0);
    v->xf_rot_axis[0] = v->xf_rot_axis[1] = -1;
    v->xf_ang[0] = v->xf_ang[1] = 0.0f;
    v->xf_turn = v->xf_turn_raw = 0.0f;
    v->xf_turn_axis = v3(0, 0, 0);
    numinput_reset(&v->num, mode == MODAL_ROTATE ? 1 : 3,
                   num_unit(mode == MODAL_GRAB ? NUMU_LENGTH : mode == MODAL_ROTATE ? NUMU_ANGLE : NUMU_NONE, 1.0));
    float px = mx, py = my;
    view3d_project(v, pivot, &px, &py);
    v->start_angle = atan2f(my - py, mx - px);
    v->start_len = sqrtf((mx - px) * (mx - px) + (my - py) * (my - py));
    if (v->start_len < 1.0f) v->start_len = 1.0f;
}

void view3d_modal_set_orientations(View3D* v, const int types[2], const vec3 axes[2][3]) {
    for (int k = 0; k < 3; k++) {
        int src = k == 2 ? 1 : 0;
        v->orient_type[k] = types[src];
        for (int i = 0; i < 3; i++) v->orient_slot[k][i] = axes[src][i];
    }
    for (int i = 0; i < 3; i++) v->orient[i] = v->orient_slot[v->orient_cur][i];
}

// Coordinates of d along three axes (any basis: Gimbal's is not orthogonal).
static vec3 basis_coords(const vec3 a[3], vec3 d) {
    mat4 m = mat4_identity(), inv;
    for (int i = 0; i < 3; i++) {
        m.m[i * 4] = a[i].x;
        m.m[i * 4 + 1] = a[i].y;
        m.m[i * 4 + 2] = a[i].z;
    }
    if (!mat4_inverse(m, &inv)) return v3(v3_dot(d, a[0]), v3_dot(d, a[1]), v3_dot(d, a[2]));
    return mat4_mul_dir(inv, d);
}

// Normal of the plane of the two axes other than n.
static vec3 plane_normal(const vec3 a[3], int n) {
    vec3 c = v3_cross(a[(n + 1) % 3], a[(n + 2) % 3]);
    float l = v3_len(c);
    return l > 1e-8f ? v3_scale(c, 1.0f / l) : a[n];
}

void view3d_modal_compute(View3D* v, float mx, float my, bool snap) {
    char label[64];
    axis_label(v, label, sizeof label);
    float psx = mx, psy = my;
    view3d_project(v, v->pivot, &psx, &psy);
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_scale = v3(1, 1, 1);
    v->xf_axes = false;
    v->xf_coord = v3(0, 0, 0);
    v->xf_rot_axis[0] = v->xf_rot_axis[1] = -1;
    v->xf_turn_axis = v3(0, 0, 0);

    if (v->modal == MODAL_GRAB && v->plane >= 0) {
        // The plane through the pivot: where the mouse ray crosses it now minus where it crossed at the start.
        vec3 n = plane_normal(v->orient, v->plane);
        vec3 o0, d0, o1, d1;
        view3d_ray(v, v->start_mx, v->start_my, &o0, &d0);
        view3d_ray(v, mx, my, &o1, &d1);
        float den0 = v3_dot(d0, n), den1 = v3_dot(d1, n);
        vec3 delta;
        if (fabsf(den0) > 0.05f && fabsf(den1) > 0.05f) {
            vec3 h0 = v3_add(o0, v3_scale(d0, v3_dot(v3_sub(v->pivot, o0), n) / den0));
            vec3 h1 = v3_add(o1, v3_scale(d1, v3_dot(v3_sub(v->pivot, o1), n) / den1));
            delta = v3_sub(h1, h0);
        } else { // seen edge-on: the screen motion without its part along the normal
            float px = view3d_pixel_size(v, v->pivot);
            delta = v3_add(v3_scale(v->right, (mx - v->start_mx) * px), v3_scale(v->up, -(my - v->start_my) * px));
            delta = v3_sub(delta, v3_scale(n, v3_dot(delta, n)));
        }
        vec3 c = basis_coords(v->orient, delta);
        v3_set(&c, v->plane, 0.0f);
        if (snap) // 0.1 m steps along both axes of the plane
            for (int k = 0; k < 3; k++) v3_set(&c, k, roundf(v3_get(c, k) * 10.0f) / 10.0f);
        delta = v3_add(v3_add(v3_scale(v->orient[0], c.x), v3_scale(v->orient[1], c.y)), v3_scale(v->orient[2], c.z));
        v->xf_delta = delta;
        v->xf_axes = true;
        v->xf_coord = c;
        snprintf(v->header, sizeof v->header, TR("Mover%s   Δ X: %.4f m   Y: %.4f m   Z: %.4f m"), label, delta.x, delta.y,
                 delta.z);
    } else if (v->modal == MODAL_ROTATE && v->plane >= 0) {
        // About both other axes at once: horizontal motion turns about the first, vertical about the second.
        int i1 = (v->plane + 1) % 3, i2 = (v->plane + 2) % 3;
        vec3 a1 = v->orient[i1], a2 = v->orient[i2];
        float ax = (mx - v->start_mx) * 0.01f, ay = (my - v->start_my) * 0.01f;
        if (snap) {
            ax = TL_DEG2RAD(roundf(TL_RAD2DEG(ax) / 5.0f) * 5.0f);
            ay = TL_DEG2RAD(roundf(TL_RAD2DEG(ay) / 5.0f) * 5.0f);
        }
        v->xf_rot = mat4_mul(mat4_rot_axis(a1, ax), mat4_rot_axis(a2, ay));
        v->xf_axes = true;
        v->xf_rot_axis[0] = i1;
        v->xf_rot_axis[1] = i2;
        v->xf_ang[0] = ax;
        v->xf_ang[1] = ay;
        static const char* names[3] = { "X", "Y", "Z" };
        snprintf(v->header, sizeof v->header, TR("Rotacionar%s   %s: %.2f°   %s: %.2f°"), label, names[i1], TL_RAD2DEG(ax),
                 names[i2], TL_RAD2DEG(ay));
    } else if (v->modal == MODAL_GRAB) {
        float dx = mx - v->start_mx, dy = my - v->start_my;
        vec3 delta = v3(0, 0, 0);
        if (v->axis < 0) {
            float px = view3d_pixel_size(v, v->pivot);
            delta = v3_add(v3_scale(v->right, dx * px), v3_scale(v->up, -dy * px));
        } else {
            // Move along the axis by the mouse motion projected onto the axis' screen direction.
            vec3 a = axis_vec(v, v->axis);
            float s0x, s0y, s1x, s1y;
            if (view3d_project(v, v->pivot, &s0x, &s0y) && view3d_project(v, v3_add(v->pivot, a), &s1x, &s1y)) {
                float svx = s1x - s0x, svy = s1y - s0y, len2 = svx * svx + svy * svy;
                float t = 0.0f;
                bool ok = true;
                // seen end on: the axis shows under 2% of its length across the screen
                float side = v3_len(a) / view3d_pixel_size(v, v->pivot) * 0.02f;
                if (len2 > 1e-6f && len2 > side * side) {
                    t = (dx * svx + dy * svy) / len2;
                } else { // the axis points at the viewer (seen end on): up moves along it away from the view
                    float al = v3_len(a);
                    float sgn = v3_dot(a, v->forward) >= 0.0f ? 1.0f : -1.0f;
                    t = al > 1e-9f ? -dy * view3d_pixel_size(v, v->pivot) * sgn / al : 0.0f;
                    ok = al > 1e-9f;
                }
                if (ok) {
                    if (snap) t = roundf(t * 10.0f) / 10.0f;
                    delta = v3_scale(a, t);
                    if (v->axis < 3) {
                        v->xf_axes = true;
                        v3_set(&v->xf_coord, v->axis, t);
                    }
                }
            }
        }
        if (snap && v->axis < 0) delta = v3(roundf(delta.x), roundf(delta.y), roundf(delta.z));
        v->xf_delta = delta;
        if (v->axis == AXIS_CUSTOM)
            snprintf(v->header, sizeof v->header, TR("Mover%s   D: %.4f m"), label, v3_dot(delta, axis_vec(v, AXIS_CUSTOM)));
        else
            snprintf(v->header, sizeof v->header, TR("Mover%s   Δ X: %.4f m   Y: %.4f m   Z: %.4f m"), label, delta.x, delta.y,
                     delta.z);
    } else if (v->modal == MODAL_ROTATE && v->trackball) {
        // Blender's trackball: horizontal motion turns around the view's up axis, vertical around its right axis.
        float ax = (mx - v->start_mx) * 0.01f, ay = (my - v->start_my) * 0.01f;
        if (snap) {
            ax = TL_DEG2RAD(roundf(TL_RAD2DEG(ax) / 5.0f) * 5.0f);
            ay = TL_DEG2RAD(roundf(TL_RAD2DEG(ay) / 5.0f) * 5.0f);
        }
        v->xf_rot = mat4_mul(mat4_rot_axis(v->up, ax), mat4_rot_axis(v->right, ay));
        snprintf(v->header, sizeof v->header, "Trackball   %.2f°   %.2f°", TL_RAD2DEG(ax), TL_RAD2DEG(ay));
    } else if (v->modal == MODAL_ROTATE) {
        float angle = atan2f(my - psy, mx - psx) - v->start_angle;
        while (angle > TL_PI) angle -= 2.0f * TL_PI;
        while (angle < -TL_PI) angle += 2.0f * TL_PI;
        // the turns so far: each step's change wrapped, added up (past 180 degrees as the mouse goes round)
        float step = angle - v->xf_turn_raw;
        while (step > TL_PI) step -= 2.0f * TL_PI;
        while (step < -TL_PI) step += 2.0f * TL_PI;
        v->xf_turn_raw = angle;
        v->xf_turn += step;
        angle = v->xf_turn;
        vec3 axis = v->forward;
        if (v->axis >= 0) {
            axis = axis_vec(v, v->axis);
            if (v3_dot(axis, v->forward) < 0.0f) angle = -angle;
        }
        if (snap) angle = TL_DEG2RAD(roundf(TL_RAD2DEG(angle) / 5.0f) * 5.0f);
        v->xf_rot = mat4_rot_axis(axis, angle);
        v->xf_turn_axis = axis;
        v->xf_turn_angle = angle;
        if (v->axis >= 0 && v->axis < 3) {
            v->xf_axes = true;
            v->xf_rot_axis[0] = v->axis;
            v->xf_ang[0] = angle;
        }
        snprintf(v->header, sizeof v->header, TR("Rotacionar%s   %.2f°"), label, TL_RAD2DEG(angle));
    } else if (v->modal == MODAL_SCALE) {
        float len = sqrtf((mx - psx) * (mx - psx) + (my - psy) * (my - psy));
        float f = len / v->start_len;
        if (snap) f = roundf(f * 10.0f) / 10.0f;
        v->xf_factor = f;
        v->xf_scale = v3(f, f, f);
        if (v->axis >= 0 && v->axis < 3) {
            v->xf_scale = v3(1, 1, 1);
            v3_set(&v->xf_scale, v->axis, f);
            v->xf_axes = true;
        } else if (v->plane >= 0) {
            v3_set(&v->xf_scale, v->plane, 1.0f); // the two other axes
            v->xf_axes = true;
        }
        snprintf(v->header, sizeof v->header, TR("Escalar%s   %.3f"), label, f);
    }
}

// A * diag(s) * A^-1: scale by s along the axes a (orthonormal: the sum of s[i] a[i] a[i]^T).
static mat4 basis_scale(const vec3 a[3], vec3 s) {
    if (s.x == s.y && s.y == s.z) return mat4_scale(s);
    mat4 m = mat4_identity(), inv;
    for (int i = 0; i < 3; i++) {
        m.m[i * 4] = a[i].x;
        m.m[i * 4 + 1] = a[i].y;
        m.m[i * 4 + 2] = a[i].z;
    }
    if (!mat4_inverse(m, &inv)) return mat4_identity();
    return mat4_mul(m, mat4_mul(mat4_scale(s), inv));
}

void view3d_modal_xf(const View3D* v, const vec3* axes, mat4* lin, vec3* delta) {
    const vec3* a = axes && v->xf_axes ? axes : v->orient;
    *lin = mat4_identity();
    *delta = v3(0, 0, 0);
    switch (v->modal) {
    case MODAL_GRAB:
        *delta = axes && v->xf_axes
                     ? v3_add(v3_add(v3_scale(a[0], v->xf_coord.x), v3_scale(a[1], v->xf_coord.y)), v3_scale(a[2], v->xf_coord.z))
                     : v->xf_delta;
        break;
    case MODAL_ROTATE:
        if (axes && v->xf_axes && v->xf_rot_axis[0] >= 0) {
            *lin = mat4_rot_axis(a[v->xf_rot_axis[0]], v->xf_ang[0]);
            if (v->xf_rot_axis[1] >= 0) *lin = mat4_mul(*lin, mat4_rot_axis(a[v->xf_rot_axis[1]], v->xf_ang[1]));
        } else {
            *lin = v->xf_rot;
        }
        break;
    case MODAL_SCALE:
        if (v->axis == AXIS_CUSTOM) {
            vec3 c = axis_vec(v, AXIS_CUSTOM);
            float k = v->xf_factor - 1.0f;
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) lin->m[i * 4 + j] += k * v3_get(c, i) * v3_get(c, j);
        } else {
            *lin = basis_scale(a, v->xf_scale);
        }
        break;
    default: break;
    }
}

vec3 view3d_modal_apply_point(const View3D* v, vec3 p) {
    if (v->modal == MODAL_GRAB) return v3_add(p, v->xf_delta);
    mat4 lin;
    vec3 delta;
    view3d_modal_xf(v, NULL, &lin, &delta);
    return v3_add(v3_add(v->pivot, mat4_mul_dir(lin, v3_sub(p, v->pivot))), delta);
}

vec3 view3d_modal_scale_factors(const View3D* v) {
    if (v->modal != MODAL_SCALE) return v3(1, 1, 1);
    if (v->axis == AXIS_CUSTOM) return v3(v->xf_factor, v->xf_factor, v->xf_factor);
    return v->xf_scale;
}

// X / Y / Z (Shift: the plane), Blender's transform_event_xyz_constraint: with no constraint or on the same axis
// the orientation slot advances (the scene's, the alternate one, off); another axis keeps the slot.
static void constraint_key(View3D* v, int axis, bool plane) {
    bool same = plane ? v->plane == axis : (v->axis == axis && v->plane < 0);
    bool none = v->plane < 0 && (v->axis < 0 || v->axis == AXIS_CUSTOM);
    if (v->manip.part >= 0 && !same) v->orient_cur = 1; // the manipulator's axes are the scene's
    if (none || same) v->orient_cur = (v->orient_cur + 1) % 3;
    if (v->orient_cur == 0) {
        v->axis = -1;
        v->plane = -1;
    } else {
        v->axis = plane ? -1 : axis;
        v->plane = plane ? axis : -1;
    }
    for (int i = 0; i < 3; i++) v->orient[i] = v->orient_slot[v->orient_cur][i];
    v->trackball = false;
    v->manip.part = -1; // the keyboard constraint takes over a manipulator drag
}

void view3d_modal_toggle_plane(View3D* v, int excluded_axis) { constraint_key(v, excluded_axis, true); }

void view3d_modal_toggle_axis(View3D* v, int axis) { constraint_key(v, axis, false); }

void view3d_modal_switch(View3D* v, ModalMode mode, float mx, float my) {
    if (v->modal == MODAL_NONE || mode == MODAL_NONE) return;
    bool trackball = mode == MODAL_ROTATE && v->modal == MODAL_ROTATE && !v->trackball && v->manip.part < 0;
    vec3 pivot = v->pivot;
    int types[3];
    vec3 slots[3][3];
    memcpy(types, v->orient_type, sizeof types);
    memcpy(slots, v->orient_slot, sizeof slots);
    view3d_modal_begin(v, mode, pivot, mx, my);
    memcpy(v->orient_type, types, sizeof types); // keep the orientations for X / Y / Z
    memcpy(v->orient_slot, slots, sizeof slots);
    for (int i = 0; i < 3; i++) v->orient[i] = v->orient_slot[0][i];
    v->trackball = trackball;
}

void view3d_modal_finish(View3D* v) {
    v->modal = MODAL_NONE;
    v->axis = -1;
    v->plane = -1;
    v->manip.part = -1;
    v->orient_cur = 0;
    v->custom_axis_name = NULL;
    v->header[0] = '\0';
    memset(&v->num, 0, sizeof v->num);
}

// ---------------------------------------------------------------------------
// Typed values (Blender's NumInput during a transform)
// ---------------------------------------------------------------------------

bool view3d_modal_numinput(View3D* v) {
    NumInput* n = &v->num;
    if (v->modal == MODAL_NONE) return false;
    // what the constraint takes: an axis, a plane (the two other axes), or free
    int a = v->axis, plane = v->plane;
    bool trackball = v->trackball;
    if (v->manip.part >= 0) {
        int pa = manip_part_axis((ManipPart)v->manip.part);
        bool pl = manip_part_is_plane((ManipPart)v->manip.part);
        a = pl ? -1 : pa;
        plane = pl ? pa : -1;
        trackball = v->manip.part == MP_ROT_TRACKBALL;
    }
    int count = v->modal == MODAL_ROTATE ? (trackball || plane >= 0 ? 2 : 1) : (a >= 0 ? 1 : plane >= 0 ? 2 : 3);
    numinput_set_count(n, count);
    if (!n->active) return false;

    double val[NUMINPUT_MAX];
    bool typed[NUMINPUT_MAX];
    char err[160] = "";
    double def = v->modal == MODAL_SCALE ? 1.0 : 0.0;
    for (int i = 0; i < NUMINPUT_MAX; i++) {
        typed[i] = i < count && numinput_value(n, i, &val[i], err, sizeof err);
        if (!typed[i]) val[i] = def;
    }
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_scale = v3(1, 1, 1);
    v->xf_axes = false;
    v->xf_coord = v3(0, 0, 0);
    v->xf_rot_axis[0] = v->xf_rot_axis[1] = -1;

    char label[64];
    axis_label(v, label, sizeof label);
    char t[NUMINPUT_MAX][NUMINPUT_LEN + 8];
    for (int i = 0; i < NUMINPUT_MAX; i++) numinput_text(n, i, t[i], sizeof t[i]);
    static const char* names[3] = { "X", "Y", "Z" };
    int i1 = plane >= 0 ? (plane + 1) % 3 : 0, i2 = plane >= 0 ? (plane + 2) % 3 : 1;
    char vals[256];
    if (v->modal == MODAL_GRAB) {
        vec3 c = v3(0, 0, 0);
        if (a == AXIS_CUSTOM) {
            v->xf_delta = v3_scale(axis_vec(v, AXIS_CUSTOM), (float)val[0]);
        } else {
            if (a >= 0) v3_set(&c, a, (float)val[0]);
            else if (plane >= 0) {
                v3_set(&c, i1, (float)val[0]);
                v3_set(&c, i2, (float)val[1]);
            } else c = v3((float)val[0], (float)val[1], (float)val[2]);
            v->xf_delta = v3_add(v3_add(v3_scale(v->orient[0], c.x), v3_scale(v->orient[1], c.y)), v3_scale(v->orient[2], c.z));
            v->xf_axes = true;
            v->xf_coord = c;
        }
        if (count == 1) snprintf(vals, sizeof vals, "D: %s m", t[0]);
        else if (count == 2) snprintf(vals, sizeof vals, "%s: %s m   %s: %s m", names[i1], t[0], names[i2], t[1]);
        else snprintf(vals, sizeof vals, "X: %s m   Y: %s m   Z: %s m", t[0], t[1], t[2]);
        snprintf(v->header, sizeof v->header, "%s%s   %s", TR("Mover"), label, vals);
    } else if (v->modal == MODAL_ROTATE) {
        float a0 = TL_DEG2RAD((float)val[0]), a1 = TL_DEG2RAD((float)val[1]);
        if (trackball) {
            v->xf_rot = mat4_mul(mat4_rot_axis(v->up, a0), mat4_rot_axis(v->right, a1));
            snprintf(vals, sizeof vals, "%s°   %s°", t[0], t[1]);
            snprintf(v->header, sizeof v->header, "Trackball   %s", vals);
            goto done;
        }
        if (plane >= 0) {
            v->xf_rot = mat4_mul(mat4_rot_axis(v->orient[i1], a0), mat4_rot_axis(v->orient[i2], a1));
            v->xf_axes = true;
            v->xf_rot_axis[0] = i1;
            v->xf_rot_axis[1] = i2;
            v->xf_ang[0] = a0;
            v->xf_ang[1] = a1;
            snprintf(vals, sizeof vals, "%s: %s°   %s: %s°", names[i1], t[0], names[i2], t[1]);
        } else {
            vec3 axis = a >= 0 ? axis_vec(v, a) : v->forward;
            v->xf_rot = mat4_rot_axis(axis, a0);
            if (a >= 0 && a < 3) {
                v->xf_axes = true;
                v->xf_rot_axis[0] = a;
                v->xf_ang[0] = a0;
            }
            snprintf(vals, sizeof vals, "%s°", t[0]);
        }
        snprintf(v->header, sizeof v->header, "%s%s   %s", TR("Rotacionar"), label, vals);
    } else if (v->modal == MODAL_SCALE) {
        float f = (float)val[0];
        v->xf_factor = f;
        if (a == AXIS_CUSTOM) {
            v->xf_scale = v3(f, f, f);
        } else if (a >= 0) {
            v3_set(&v->xf_scale, a, f);
            v->xf_axes = true;
        } else if (plane >= 0) {
            v3_set(&v->xf_scale, i1, f);
            v3_set(&v->xf_scale, i2, typed[1] ? (float)val[1] : f);
            v->xf_axes = true;
        } else if (!typed[1] && !typed[2]) { // one value: uniform (Blender's NUM_AFFECT_ALL)
            v->xf_scale = v3(f, f, f);
        } else {
            v->xf_scale = v3(f, (float)val[1], (float)val[2]);
            v->xf_axes = true;
        }
        if (count == 1) snprintf(vals, sizeof vals, "%s", t[0]);
        else if (count == 2) snprintf(vals, sizeof vals, "%s: %s   %s: %s", names[i1], t[0], names[i2], t[1]);
        else snprintf(vals, sizeof vals, "X: %s   Y: %s   Z: %s", t[0], t[1], t[2]);
        snprintf(v->header, sizeof v->header, "%s%s   %s", TR("Escalar"), label, vals);
    }
done:
    if (n->expr) {
        size_t len = strlen(v->header);
        snprintf(v->header + len, sizeof v->header - len, "   %s", TR("(expressão: X/Y/Z digitam)"));
    }
    if (err[0]) {
        size_t len = strlen(v->header);
        snprintf(v->header + len, sizeof v->header - len, "   %s", err);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Zoom and pan of the camera view
// ---------------------------------------------------------------------------

void view3d_camera_zoom(View3D* v, float factor, float mx, float my) {
    if (!v->camera_view || !(factor > 0.0f)) return;
    if (!(v->cam_zoom > 0.0f)) v->cam_zoom = 1.0f;
    float z0 = v->cam_zoom, z1 = clampf(z0 / factor, 0.1f, 40.0f);
    if (z1 == z0) return;
    // the point under the mouse stays: its tangent-plane offset from the view center scales with 1 / zoom
    float hh0 = v->cam_view_hh > 0.0f ? v->cam_view_hh : 1.0f, base = hh0 * z0;
    float nx = (mx - (v->x + v->w * 0.5f)) / (v->w * 0.5f), ny = -(my - (v->y + v->h * 0.5f)) / (v->h * 0.5f);
    float hw0 = v->cam_view_hw > 0.0f ? v->cam_view_hw : hh0;
    float px = v->cam_view_cx + nx * hw0, py = v->cam_view_cy + ny * hh0; // the point, tangent plane
    float hw1 = hw0 * z0 / z1, hh1 = hh0 * z0 / z1;
    v->cam_pan_x = (px - nx * hw1) / base;
    v->cam_pan_y = (py - ny * hh1) / base;
    v->cam_zoom = z1;
    view3d_update(v);
}

void view3d_camera_pan(View3D* v, float dx, float dy) {
    if (!v->camera_view) return;
    if (!(v->cam_zoom > 0.0f)) v->cam_zoom = 1.0f;
    float hh = v->cam_view_hh > 0.0f ? v->cam_view_hh : 1.0f, hw = v->cam_view_hw > 0.0f ? v->cam_view_hw : hh;
    float base = hh * v->cam_zoom;
    v->cam_pan_x -= dx / (v->w * 0.5f) * hw / base;
    v->cam_pan_y += dy / (v->h * 0.5f) * hh / base;
    view3d_update(v);
}

void view3d_camera_view_reset(View3D* v) {
    v->cam_zoom = 1.0f;
    v->cam_pan_x = v->cam_pan_y = 0.0f;
    view3d_update(v);
}
