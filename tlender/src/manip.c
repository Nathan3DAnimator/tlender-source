#include "manip.h"

#include "i18n.h"

#include <stdio.h>
#include <string.h>

// Blender's proportions: the single tools put their handles inside one gizmo unit; the Transform tool
// pushes the move arrows outside the rotation rings and pulls the scale boxes inside them.
static const ManipLayout LAYOUT_SINGLE = { 0.17f, 0.25f, 1.0f, 0.22f, 0.075f, 0.25f, 0.92f, 0.07f, 0.32f, 0.52f, 1.0f, 1.22f };
static const ManipLayout LAYOUT_ALL = { 0.17f, 1.08f, 1.62f, 0.22f, 0.075f, 0.25f, 0.72f, 0.065f, 0.32f, 0.52f, 1.0f, 1.22f };

#define RING_SAMPLES 96
#define MOVE_SNAP 0.1f   // m, with Ctrl
#define ROTATE_SNAP 5.0f // degrees
#define SCALE_SNAP 0.1f

static float smooth01(float x, float lo, float hi) {
    float t = clampf((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-9f ? clampf(((px - ax) * dx + (py - ay) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return sqrtf(cx * cx + cy * cy);
}

static bool in_polygon(float px, float py, const float* xs, const float* ys, int n) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((ys[i] > py) != (ys[j] > py) && px < (xs[j] - xs[i]) * (py - ys[i]) / (ys[j] - ys[i]) + xs[i]) in = !in;
    return in;
}

bool manip_setup(Manip* g, const View3D* v, int kinds, vec3 pivot, const vec3 axes[3], float size_px, float pick_px) {
    memset(g, 0, sizeof *g);
    g->kinds = kinds;
    g->pivot = pivot;
    for (int i = 0; i < 3; i++) g->axis[i] = axes[i];
    g->size = size_px;
    g->pick_px = pick_px;
    g->lay = kinds == MANIP_ALL ? LAYOUT_ALL : LAYOUT_SINGLE;
    if (!kinds || !view3d_project(v, pivot, &g->cx, &g->cy)) return false;
    if (!v->ortho && v3_dot(v3_sub(pivot, v->eye), v->forward) < 0.05f) return false; // at or behind the eye
    g->unit = size_px * view3d_pixel_size(v, pivot);
    g->to_eye = v->ortho ? v3_scale(v->forward, -1.0f) : v3_norm(v3_sub(v->eye, pivot));
    for (int i = 0; i < 3; i++) {
        float c = fabsf(v3_dot(axes[i], g->to_eye));
        g->axis_vis[i] = smooth01(sqrtf(fmaxf(0.0f, 1.0f - c * c)), 0.12f, 0.26f);
        g->plane_vis[i] = smooth01(c, 0.12f, 0.26f);
    }
    return true;
}

bool manip_point(const Manip* g, const View3D* v, float a, float b, float c, float* x, float* y) {
    vec3 off = v3_add(v3_add(v3_scale(g->axis[0], a), v3_scale(g->axis[1], b)), v3_scale(g->axis[2], c));
    return view3d_project(v, v3_add(g->pivot, v3_scale(off, g->unit)), x, y);
}

static bool axis_point(const Manip* g, const View3D* v, int axis, float t, float* x, float* y) {
    return manip_point(g, v, axis == 0 ? t : 0.0f, axis == 1 ? t : 0.0f, axis == 2 ? t : 0.0f, x, y);
}

void manip_ring(const Manip* g, const View3D* v, int axis, float radius, int n, float* xs, float* ys, bool* front) {
    // (u, w, axis) is right handed, so the angle atan2(w, u) grows with a positive rotation about the axis.
    vec3 u = g->axis[(axis + 1) % 3], w = g->axis[(axis + 2) % 3];
    for (int k = 0; k < n; k++) {
        float t = 2.0f * TL_PI * (float)k / (float)n;
        vec3 d = v3_add(v3_scale(u, cosf(t)), v3_scale(w, sinf(t)));
        bool ok = view3d_project(v, v3_add(g->pivot, v3_scale(d, radius * g->unit)), &xs[k], &ys[k]);
        front[k] = ok && v3_dot(d, g->to_eye) >= -0.02f; // the back half is hidden, like Blender's clipped dials
    }
}

bool manip_plane_quad(const Manip* g, const View3D* v, int n, float xs[4], float ys[4]) {
    static const float corners[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    int a = (n + 1) % 3, b = (n + 2) % 3;
    for (int k = 0; k < 4; k++) {
        float off[3] = { 0, 0, 0 };
        off[a] = corners[k][0] ? g->lay.plane_hi : g->lay.plane_lo;
        off[b] = corners[k][1] ? g->lay.plane_hi : g->lay.plane_lo;
        if (!manip_point(g, v, off[0], off[1], off[2], &xs[k], &ys[k])) return false;
    }
    return true;
}

ModalMode manip_part_mode(ManipPart part) {
    if (part >= MP_MOVE_X && part <= MP_MOVE_VIEW) return MODAL_GRAB;
    if (part >= MP_ROT_X && part <= MP_ROT_TRACKBALL) return MODAL_ROTATE;
    if (part >= MP_SCALE_X && part <= MP_SCALE_VIEW) return MODAL_SCALE;
    return MODAL_NONE;
}

int manip_part_axis(ManipPart part) {
    if (part >= MP_MOVE_X && part <= MP_MOVE_XY) return (part - MP_MOVE_X) % 3;
    if (part >= MP_ROT_X && part <= MP_ROT_Z) return part - MP_ROT_X;
    if (part >= MP_SCALE_X && part <= MP_SCALE_XY) return (part - MP_SCALE_X) % 3;
    return -1;
}

bool manip_part_is_plane(ManipPart part) {
    return (part >= MP_MOVE_YZ && part <= MP_MOVE_XY) || (part >= MP_SCALE_YZ && part <= MP_SCALE_XY);
}

bool manip_part_visible(const Manip* g, ManipPart part) {
    bool scale_only = g->kinds == MANIP_SCALE;
    int a = manip_part_axis(part);
    switch (part) {
    case MP_MOVE_X: case MP_MOVE_Y: case MP_MOVE_Z: return (g->kinds & MANIP_MOVE) && g->axis_vis[a] > 0.3f;
    case MP_MOVE_YZ: case MP_MOVE_ZX: case MP_MOVE_XY: return (g->kinds & MANIP_MOVE) && g->plane_vis[a] > 0.3f;
    case MP_MOVE_VIEW: return (g->kinds & MANIP_MOVE) != 0;
    case MP_ROT_X: case MP_ROT_Y: case MP_ROT_Z: case MP_ROT_VIEW: case MP_ROT_TRACKBALL:
        return (g->kinds & MANIP_ROTATE) != 0;
    case MP_SCALE_X: case MP_SCALE_Y: case MP_SCALE_Z: return (g->kinds & MANIP_SCALE) && g->axis_vis[a] > 0.3f;
    case MP_SCALE_YZ: case MP_SCALE_ZX: case MP_SCALE_XY: return scale_only && g->plane_vis[a] > 0.3f;
    case MP_SCALE_VIEW: return scale_only;
    default: return false;
    }
}

// Priority: center ball, arrows and scale lines, plane squares, axis rings, outer ring, trackball. Rings get a
// wide band so rotating is comfortable; everything inside the rings rotates freely.
ManipPart manip_hit(const Manip* g, const View3D* v, float mx, float my) {
    const ManipLayout* L = &g->lay;
    float S = g->size, pick = g->pick_px;
    float dx = mx - g->cx, dy = my - g->cy, dc = sqrtf(dx * dx + dy * dy);
    if (dc <= L->ball_r * S + pick * 0.4f) {
        if (manip_part_visible(g, MP_MOVE_VIEW)) return MP_MOVE_VIEW;
        if (manip_part_visible(g, MP_SCALE_VIEW)) return MP_SCALE_VIEW;
    }

    ManipPart best = MP_NONE;
    float best_d = 1e30f;
    for (int i = 0; i < 3; i++) {
        float x0, y0, x1, y1;
        if (manip_part_visible(g, (ManipPart)(MP_MOVE_X + i)) && axis_point(g, v, i, L->arrow_start, &x0, &y0) &&
            axis_point(g, v, i, L->arrow_end, &x1, &y1)) {
            float d = seg_dist(mx, my, x0, y0, x1, y1), tol = fmaxf(pick, L->head_w * S + 3.0f);
            if (d <= tol && d < best_d) { best_d = d; best = (ManipPart)(MP_MOVE_X + i); }
        }
        if (manip_part_visible(g, (ManipPart)(MP_SCALE_X + i)) && axis_point(g, v, i, L->box_start, &x0, &y0) &&
            axis_point(g, v, i, L->box_at + L->box_r, &x1, &y1)) {
            float d = seg_dist(mx, my, x0, y0, x1, y1), tol = fmaxf(pick, L->box_r * S * 1.3f);
            if (d <= tol && d < best_d) { best_d = d; best = (ManipPart)(MP_SCALE_X + i); }
        }
    }
    if (best != MP_NONE) return best;

    for (int n = 0; n < 3; n++) {
        float xs[4], ys[4];
        bool move = manip_part_visible(g, (ManipPart)(MP_MOVE_YZ + n));
        bool scale = manip_part_visible(g, (ManipPart)(MP_SCALE_YZ + n));
        if ((move || scale) && manip_plane_quad(g, v, n, xs, ys)) {
            bool in = in_polygon(mx, my, xs, ys, 4);
            for (int k = 0; k < 4 && !in; k++) in = seg_dist(mx, my, xs[k], ys[k], xs[(k + 1) % 4], ys[(k + 1) % 4]) <= 3.0f;
            if (in) return (ManipPart)((move ? MP_MOVE_YZ : MP_SCALE_YZ) + n);
        }
    }

    if (g->kinds & MANIP_ROTATE) {
        float band = pick * 1.5f;
        for (int a = 0; a < 3; a++) {
            float xs[RING_SAMPLES], ys[RING_SAMPLES];
            bool front[RING_SAMPLES];
            manip_ring(g, v, a, L->ring_r, RING_SAMPLES, xs, ys, front);
            for (int k = 0; k < RING_SAMPLES; k++) {
                int k1 = (k + 1) % RING_SAMPLES;
                if (!front[k] || !front[k1]) continue;
                float d = seg_dist(mx, my, xs[k], ys[k], xs[k1], ys[k1]);
                if (d <= band && d < best_d) { best_d = d; best = (ManipPart)(MP_ROT_X + a); }
            }
        }
        if (best != MP_NONE) return best;
        if (fabsf(dc - L->view_ring_r * S) <= band) return MP_ROT_VIEW;
        if (dc <= L->ring_r * S) return MP_ROT_TRACKBALL;
    }
    if (manip_part_visible(g, MP_SCALE_VIEW) && fabsf(dc - L->view_ring_r * S) <= pick * 1.3f) return MP_SCALE_VIEW;
    return MP_NONE;
}

// ---------------------------------------------------------------------------
// Dragging
// ---------------------------------------------------------------------------

static bool ray_plane(vec3 o, vec3 d, vec3 p, vec3 n, vec3* hit) {
    float den = v3_dot(d, n);
    if (fabsf(den) < 1e-6f) return false;
    *hit = v3_add(o, v3_scale(d, v3_dot(v3_sub(p, o), n) / den));
    return true;
}

// Parameter t of the point p + a * t (a unit) closest to the ray o + d * s (d unit).
static bool line_param(vec3 o, vec3 d, vec3 p, vec3 a, float* t) {
    vec3 w = v3_sub(p, o);
    float ad = v3_dot(a, d), den = 1.0f - ad * ad;
    if (den < 1e-4f) return false;
    *t = (ad * v3_dot(d, w) - v3_dot(a, w)) / den;
    return true;
}

// Normal of the plane handle n (the two other axes; Gimbal's are not orthogonal).
static vec3 plane_n(const View3D* v, int n) {
    vec3 c = v3_cross(v->orient[(n + 1) % 3], v->orient[(n + 2) % 3]);
    float l = v3_len(c);
    return l > 1e-8f ? v3_scale(c, 1.0f / l) : v->orient[n];
}

static vec3 view_dir_at(const View3D* v, vec3 p) { return v->ortho ? v->forward : v3_norm(v3_sub(p, v->eye)); }

static float ring_angle(const View3D* v, int axis, vec3 hit) {
    vec3 r = v3_sub(hit, v->pivot);
    return atan2f(v3_dot(r, v->orient[(axis + 2) % 3]), v3_dot(r, v->orient[(axis + 1) % 3]));
}

static float i_is(int a, int i) { return a == i ? 1.0f : 0.0f; }

static float snap_to(float x, float step) { return roundf(x / step) * step; }

void manip_drag_begin(View3D* v, const Manip* g, ManipPart part, float mx, float my) {
    ManipDrag* m = &v->manip;
    memset(m, 0, sizeof *m);
    m->part = part;
    m->size = g->size;
    m->ring_px = g->lay.ring_r * g->size;
    for (int i = 0; i < 3; i++) v->orient[i] = g->axis[i];
    v->orient_cur = 1; // the manipulator shows the scene's orientation
    v->start_mx = mx;
    v->start_my = my;
    int a = manip_part_axis(part);
    bool plane = manip_part_is_plane(part);
    v->axis = (a >= 0 && !plane) ? a : -1; // draws the constraint line through the pivot
    vec3 o, d;
    view3d_ray(v, mx, my, &o, &d);
    float psx = mx, psy = my;
    view3d_project(v, v->pivot, &psx, &psy);

    switch (manip_part_mode(part)) {
    case MODAL_GRAB:
        if (part == MP_MOVE_VIEW) break;
        if (plane) m->fallback = fabsf(v3_dot(d, plane_n(v, a))) < 0.08f || !ray_plane(o, d, v->pivot, plane_n(v, a), &m->start);
        else m->fallback = !line_param(o, d, v->pivot, v->orient[a], &m->t0) || fabsf(v3_dot(d, v->orient[a])) > 0.97f;
        break;
    case MODAL_ROTATE:
        if (part == MP_ROT_VIEW) {
            m->last = m->start_angle = atan2f(my - psy, mx - psx);
        } else if (part != MP_ROT_TRACKBALL) {
            vec3 n = v->orient[a];
            vec3 hit;
            m->fallback = fabsf(v3_dot(n, view_dir_at(v, v->pivot))) < 0.2f || !ray_plane(o, d, v->pivot, n, &hit);
            if (!m->fallback) {
                m->last = m->start_angle = ring_angle(v, a, hit);
            } else {
                // Seen edge-on: drag along the ring's tangent at the grabbed point.
                float xs[RING_SAMPLES], ys[RING_SAMPLES];
                bool front[RING_SAMPLES];
                manip_ring(g, v, a, g->lay.ring_r, RING_SAMPLES, xs, ys, front);
                int best = 0;
                float best_d = 1e30f;
                for (int k = 0; k < RING_SAMPLES; k++) {
                    float dd = (xs[k] - mx) * (xs[k] - mx) + (ys[k] - my) * (ys[k] - my) + (front[k] ? 0.0f : 1e6f);
                    if (dd < best_d) { best_d = dd; best = k; }
                }
                float t = 2.0f * TL_PI * (float)best / RING_SAMPLES;
                vec3 r = v3_add(v3_scale(v->orient[(a + 1) % 3], cosf(t)), v3_scale(v->orient[(a + 2) % 3], sinf(t)));
                m->start = v3_add(v->pivot, v3_scale(r, g->lay.ring_r * g->unit));
                vec3 tangent = v3_cross(n, r);
                float x0, y0, x1, y1;
                if (view3d_project(v, m->start, &x0, &y0) &&
                    view3d_project(v, v3_add(m->start, v3_scale(tangent, 0.1f * g->unit)), &x1, &y1)) {
                    float l = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
                    if (l > 1e-4f) { m->sdx = (x1 - x0) / l; m->sdy = (y1 - y0) / l; }
                }
            }
        }
        break;
    case MODAL_SCALE:
        if (a >= 0 && !plane) {
            float x1, y1;
            if (view3d_project(v, v3_add(v->pivot, v3_scale(v->orient[a], g->unit)), &x1, &y1)) {
                float l = sqrtf((x1 - psx) * (x1 - psx) + (y1 - psy) * (y1 - psy));
                if (l > 1e-4f) { m->sdx = (x1 - psx) / l; m->sdy = (y1 - psy) / l; }
            }
        }
        break;
    default: break;
    }
}

static void move_header(View3D* v, vec3 delta) {
    snprintf(v->header, sizeof v->header, TR("Mover   Δ X: %.4f m   Y: %.4f m   Z: %.4f m"), delta.x, delta.y, delta.z);
}

void manip_drag_update(View3D* v, float mx, float my, bool snap) {
    ManipDrag* m = &v->manip;
    int a = manip_part_axis(m->part);
    bool plane = manip_part_is_plane(m->part);
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_axes = false;
    v->xf_coord = v3(0, 0, 0);
    v->xf_rot_axis[0] = v->xf_rot_axis[1] = -1;
    v->xf_scale = v3(1, 1, 1);
    float psx = mx, psy = my;
    view3d_project(v, v->pivot, &psx, &psy);
    float dx = mx - v->start_mx, dy = my - v->start_my;
    vec3 o, d;
    view3d_ray(v, mx, my, &o, &d);

    if (v->modal == MODAL_GRAB) {
        vec3 delta = v3(0, 0, 0);
        if (m->part == MP_MOVE_VIEW || (plane && m->fallback)) {
            float px = view3d_pixel_size(v, v->pivot);
            delta = v3_add(v3_scale(v->right, dx * px), v3_scale(v->up, -dy * px));
        } else if (plane) {
            vec3 hit;
            if (ray_plane(o, d, v->pivot, plane_n(v, a), &hit)) delta = v3_sub(hit, m->start);
        } else {
            float t = 0.0f;
            if (m->fallback || !line_param(o, d, v->pivot, v->orient[a], &t)) {
                // Arrow pointing almost at the viewer: mouse motion projected on its screen direction.
                float s1x, s1y;
                if (view3d_project(v, v3_add(v->pivot, v->orient[a]), &s1x, &s1y)) {
                    float svx = s1x - psx, svy = s1y - psy, len2 = svx * svx + svy * svy;
                    if (len2 > 1e-6f) t = (dx * svx + dy * svy) / len2;
                }
            } else {
                t -= m->t0;
            }
            delta = v3_scale(v->orient[a], t);
        }
        if (snap) { // increments along the manipulator's axes
            vec3 snapped = v3(0, 0, 0);
            for (int i = 0; i < 3; i++)
                snapped = v3_add(snapped, v3_scale(v->orient[i], snap_to(v3_dot(delta, v->orient[i]), MOVE_SNAP)));
            delta = snapped;
        }
        v->xf_delta = delta;
        if (m->part != MP_MOVE_VIEW && !(plane && m->fallback)) { // along the axes: each element in its own
            v->xf_axes = true;
            for (int i = 0; i < 3; i++) v3_set(&v->xf_coord, i, v3_dot(delta, v->orient[i]));
            if (!plane) v->xf_coord = v3_scale(v3(i_is(a, 0), i_is(a, 1), i_is(a, 2)), v3_dot(delta, v->orient[a]));
            else v3_set(&v->xf_coord, a, 0.0f);
        }
        move_header(v, delta);
    } else if (v->modal == MODAL_ROTATE) {
        if (m->part == MP_ROT_TRACKBALL) {
            // Free rotation: the surface under the mouse follows it (one ring radius of motion = 1 radian).
            float k = 1.0f / fmaxf(m->ring_px, 1.0f);
            float ax = dx * k, ay = dy * k;
            if (snap) {
                ax = TL_DEG2RAD(snap_to(TL_RAD2DEG(ax), ROTATE_SNAP));
                ay = TL_DEG2RAD(snap_to(TL_RAD2DEG(ay), ROTATE_SNAP));
            }
            v->xf_rot = mat4_mul(mat4_rot_axis(v->up, ax), mat4_rot_axis(v->right, ay));
            snprintf(v->header, sizeof v->header, "Trackball   %.2f°   %.2f°", TL_RAD2DEG(ax), TL_RAD2DEG(ay));
            return;
        }
        vec3 axis = m->part == MP_ROT_VIEW ? v->forward : v->orient[a];
        float angle;
        if (m->part != MP_ROT_VIEW && m->fallback) {
            angle = (dx * m->sdx + dy * m->sdy) / fmaxf(m->ring_px, 1.0f);
        } else {
            float raw = m->last;
            vec3 hit;
            if (m->part == MP_ROT_VIEW) raw = atan2f(my - psy, mx - psx);
            else if (ray_plane(o, d, v->pivot, axis, &hit)) raw = ring_angle(v, a, hit);
            float step = raw - m->last; // unwrapped: several turns accumulate
            while (step > TL_PI) step -= 2.0f * TL_PI;
            while (step < -TL_PI) step += 2.0f * TL_PI;
            m->angle += step;
            m->last = raw;
            angle = m->angle;
        }
        if (snap) angle = TL_DEG2RAD(snap_to(TL_RAD2DEG(angle), ROTATE_SNAP));
        m->shown_angle = angle;
        v->xf_rot = mat4_rot_axis(axis, angle);
        if (m->part != MP_ROT_VIEW) {
            v->xf_axes = true;
            v->xf_rot_axis[0] = a;
            v->xf_ang[0] = angle;
        }
        static const char* names[3] = { " X", " Y", " Z" };
        snprintf(v->header, sizeof v->header, TR("Rotacionar%s   %.2f°"), m->part == MP_ROT_VIEW ? "" : names[a],
                 TL_RAD2DEG(angle));
    } else if (v->modal == MODAL_SCALE) {
        float f;
        float sx0 = v->start_mx - psx, sy0 = v->start_my - psy, cx = mx - psx, cy = my - psy;
        if (a >= 0 && !plane) {
            float ref = sx0 * m->sdx + sy0 * m->sdy, cur = cx * m->sdx + cy * m->sdy;
            f = fabsf(ref) > 4.0f ? cur / ref : 1.0f + (cur - ref) / fmaxf(m->size, 1.0f);
        } else {
            float ds = sqrtf(sx0 * sx0 + sy0 * sy0), dn = sqrtf(cx * cx + cy * cy);
            // From the ring or a square: proportional to the distance; from the center ball: by the motion.
            f = ds > 0.3f * m->size ? dn / ds : fmaxf(0.0f, 1.0f + (dn - ds) / fmaxf(m->size, 1.0f));
        }
        if (snap) f = snap_to(f, SCALE_SNAP);
        vec3 s = v3(f, f, f);
        if (a >= 0) {
            s = plane ? v3(f, f, f) : v3(1, 1, 1);
            v3_set(&s, a, plane ? 1.0f : f);
        }
        v->xf_factor = f;
        v->xf_scale = s;
        v->xf_axes = a >= 0;
        snprintf(v->header, sizeof v->header, TR("Escalar   X: %.3f   Y: %.3f   Z: %.3f"), s.x, s.y, s.z);
    }
}
