// Grease Pencil Draw Mode, the pure half (gpencil_draw.h): picking, the pointer on the drawing plane, the live stroke,
// the eraser and the tool settings.
#include "gpencil_draw.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "gpencil_shape.h"
#include "scene.h"
#include "view3d.h"

void gp_tool_settings_default(GpToolSettings* t) { // Blender 4.5's "Pencil" and eraser brushes (test gpencil-padroes)
    memset(t, 0, sizeof *t);
    t->tool = GP_TOOL_DRAW;
    t->radius_px = 20.0f;
    t->strength = 0.6f;
    t->pressure_radius = true;
    t->pressure_strength = true;
    t->erase_radius_px = 30.0f;
    t->erase_mode = GP_ERASE_POINT;
    t->placement = GP_PLACE_ORIGIN;
    t->plane = GP_PLANE_FRONT;
    t->additive = false;
    t->spacing_px = 1.0f;
    t->use_stabilizer = false;
    t->stabilizer_radius_px = 40.0f;
    t->stabilizer_factor = 0.9f;
    t->active_smooth = 0.35f;
    t->use_postprocess = true;
    t->post_smooth = 0.0f;
    t->post_smooth_steps = 1;
    t->simplify_px = 0.4f;
    // the Fill tool: Blender 4.5.2's "Fill" brush (gap closure off)
    t->fill.precision = 1.0f;
    t->fill.dilate_px = 1;
    t->fill.thickness_px = 5.0f;
    t->fill.gap_px = 0.0f;
    t->fill.gap_mode = GP_FILL_EXTEND;
    t->fill.layers = GP_FILL_LAYERS_VISIBLE;
    t->fill.simplify = 1;
}

GpToolSettings* scene_gp_tool(Scene* s) {
    if (!s->gp_tool) {
        s->gp_tool = malloc(sizeof *s->gp_tool);
        if (s->gp_tool) gp_tool_settings_default(s->gp_tool);
    }
    return s->gp_tool;
}

// Distance from p to the segment a-b in pixels; *t: where on it
static float segment_px(float px, float py, float ax, float ay, float bx, float by, float* t) {
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
    float u = l > 1e-12f ? ((px - ax) * dx + (py - ay) * dy) / l : 0.0f;
    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
    float ex = ax + dx * u - px, ey = ay + dy * u - py;
    *t = u;
    return sqrtf(ex * ex + ey * ey);
}

// The mean scale of a matrix's axes (object units to world units)
static float mean_scale(const mat4* m) {
    float s = 0.0f;
    for (int c = 0; c < 3; c++) s += v3_len(v3(m->m[c * 4], m->m[c * 4 + 1], m->m[c * 4 + 2]));
    return s / 3.0f;
}

// --- The pointer and the live stroke -----------------------------------------------------------------------------------

vec3 gp_plane_normal(const View3D* v, const Scene* s, const GpToolSettings* t) {
    if (t->plane == GP_PLANE_FRONT) return v3(0, 1, 0);
    if (t->plane == GP_PLANE_SIDE) return v3(1, 0, 0);
    if (t->plane == GP_PLANE_TOP) return v3(0, 0, 1);
    if (t->plane == GP_PLANE_CURSOR) return mat4_mul_dir(mat4_euler_xyz(s->cursor_rot), v3(0, 0, 1));
    return v->forward;
}

bool gp_pointer_to_world(const View3D* v, const Scene* s, const Object* o, const GpToolSettings* t, float mx, float my,
                         vec3* out) {
    vec3 at = t->placement == GP_PLACE_CURSOR || !o ? s->cursor : object_world_pos(o);
    vec3 n = gp_plane_normal(v, s, t);
    vec3 ro, rd;
    view3d_ray(v, mx, my, &ro, &rd);
    float denom = v3_dot(rd, n);
    if (fabsf(denom) < 1e-4f) return false; // the plane seen edge on
    vec3 hit = v3_add(ro, v3_scale(rd, v3_dot(v3_sub(at, ro), n) / denom));
    bool ortho = v->ortho || (v->camera_view && v->cam_ortho);
    if (!ortho && v3_dot(v3_sub(hit, v->eye), v->forward) <= 1e-4f) return false; // behind the eye
    *out = hit;
    return true;
}

float gp_radius_px_to_object(const View3D* v, const Object* o, vec3 p, float r_px) {
    mat4 m = object_matrix(o);
    float scale = mean_scale(&m);
    return r_px * view3d_pixel_size(v, p) / (scale > 1e-9f ? scale : 1.0f);
}

// Room for one more point and its sample
static bool live_reserve(GpLiveStroke* ls) {
    if (ls->count >= ls->cap) {
        int cap = ls->cap ? ls->cap * 2 : 256;
        GpPoint* p = realloc(ls->pts, sizeof *p * (size_t)cap);
        if (!p) return false;
        ls->pts = p;
        ls->cap = cap;
    }
    if (ls->scr_cap < ls->cap) {
        GpInputSample* q = realloc(ls->scr, sizeof *q * (size_t)ls->cap);
        if (!q) return false;
        ls->scr = q;
        ls->scr_cap = ls->cap;
    }
    return true;
}

// A screen sample as a point of the stroke, in the object's space (inv: the object's inverse matrix); false off the plane
static bool live_project(const View3D* v, const Scene* s, const Object* o, const mat4* inv, const GpToolSettings* t,
                         const GpInputSample* in, GpPoint* out) {
    vec3 w;
    if (!gp_pointer_to_world(v, s, o, t, in->x, in->y, &w)) return false;
    float pr = in->pressure;
    float radius = gp_radius_px_to_object(v, o, w, t->radius_px * (t->pressure_radius ? pr : 1.0f));
    float opacity = t->strength * (t->pressure_strength ? pr : 1.0f);
    out->co = mat4_mul_point(*inv, w);
    out->radius = radius > 1e-5f ? radius : 1e-5f;
    out->opacity = opacity < 0.0f ? 0.0f : opacity > 1.0f ? 1.0f : opacity;
    return true;
}

// One sample appended: the spacing, the projection. 1 added, 0 dropped, -1 without memory
static int live_push(GpLiveStroke* ls, const View3D* v, const Scene* s, const Object* o, const mat4* inv,
                     const GpToolSettings* t, GpInputSample in) {
    if (ls->count) {
        float dx = in.x - ls->last_x, dy = in.y - ls->last_y;
        if (dx * dx + dy * dy < t->spacing_px * t->spacing_px) return 0;
    }
    in.pressure = in.pressure < 0.0f ? 1.0f : in.pressure > 1.0f ? 1.0f : in.pressure; // a mouse has none
    GpPoint q;
    if (!live_project(v, s, o, inv, t, &in, &q)) return 0;
    if (!live_reserve(ls)) return -1;
    ls->pts[ls->count] = q;
    ls->scr[ls->count] = in;
    ls->count++;
    ls->last_x = in.x;
    ls->last_y = in.y;
    ls->serial++;
    return 1;
}

// The object drawn on and its inverse matrix
static const Object* live_object(const GpLiveStroke* ls, const Scene* s, mat4* inv) {
    if (ls->object < 0 || ls->object >= s->object_count) return NULL;
    const Object* o = &s->objects[ls->object];
    return mat4_inverse(object_matrix(o), inv) ? o : NULL;
}

bool gp_live_add(GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t, float mx, float my,
                 float pressure) {
    mat4 inv;
    const Object* o = live_object(ls, s, &inv);
    if (!o) return false;
    ls->samples_in++;
    return live_push(ls, v, s, o, &inv, t, (GpInputSample){ mx, my, pressure, 0.0f }) > 0;
}

int gp_live_feed(GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t, const GpInputSample* in, int n) {
    mat4 inv;
    const Object* o = live_object(ls, s, &inv);
    if (!o) return 0;
    int added = 0;
    for (int i = 0; i < n; i++) {
        ls->samples_in++;
        GpInputSample q = in[i];
        if (q.pressure < 0.0f) q.pressure = 1.0f; // before the stabilizer mixes it
        if (ls->stabilize && !gp_stabilizer_step(&ls->stab, t->stabilizer_radius_px, t->stabilizer_factor, &q, &q)) continue;
        int r = live_push(ls, v, s, o, &inv, t, q);
        if (r < 0) break;
        if (!r) continue;
        added++;
        int window = ls->count - 1 - GP_ACTIVE_SMOOTH_WINDOW;
        for (int k = gp_active_smooth(ls->scr, ls->count, window, t->active_smooth); k < ls->count - 1; k++)
            live_project(v, s, o, &inv, t, &ls->scr[k], &ls->pts[k]); // off the plane (never near it): where it was
        if (window + 1 > ls->fixed) ls->fixed = window + 1;
    }
    return added;
}

bool gp_live_finish(GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t) {
    mat4 inv;
    const Object* o = live_object(ls, s, &inv);
    int n = ls->count;
    // (points written straight into pts have no samples: nothing to filter)
    if (!o || !t->use_postprocess || n < 3 || ls->scr_cap < n) return true;
    int* work = malloc((sizeof *work + 1) * (size_t)n); // the simplify's stack, then its marks
    if (!work) return false;
    uint8_t* keep = (uint8_t*)(work + n);
    bool smooth = t->post_smooth > 0.0f && t->post_smooth_steps > 0;
    if (smooth) gp_smooth_stroke(ls->scr, n, t->post_smooth, t->post_smooth_steps);
    int kept = gp_simplify(ls->scr, n, t->simplify_px, t->radius_px, t->pressure_radius, t->pressure_strength, keep, work);
    if (kept < n || smooth) {
        int out = 0;
        for (int i = 0; i < n; i++) {
            if (!keep[i]) continue;
            ls->scr[out] = ls->scr[i];
            ls->pts[out] = ls->pts[i];
            if (smooth) live_project(v, s, o, &inv, t, &ls->scr[out], &ls->pts[out]);
            out++;
        }
        ls->count = out;
        ls->fixed = out;
        ls->serial++;
    }
    free(work);
    return true;
}

void gp_live_clear(GpLiveStroke* ls) {
    ls->count = 0;
    ls->fixed = 0;
    gp_stabilizer_reset(&ls->stab);
    ls->stabilize = false;
    ls->samples_in = 0;
    ls->cyclic = false;
    ls->serial++;
}

void gp_live_free(GpLiveStroke* ls) {
    free(ls->pts);
    free(ls->scr);
    ls->pts = NULL;
    ls->scr = NULL;
    ls->count = ls->cap = ls->scr_cap = 0;
}

int gp_stroke_commit(Scene* s, GpLiveStroke* ls, int scene_frame, bool autokey, bool additive, int* why) {
    int reason = GP_OK, stroke = -1;
    GpData* g = ls->object >= 0 && ls->object < s->object_count ? object_gpencil(s, &s->objects[ls->object]) : NULL;
    if (!g || g->layer_active < 0 || g->layer_active >= g->layer_count) reason = GP_REFUSE_NO_LAYER;
    else if (g->layers[g->layer_active].lock) reason = GP_REFUSE_LOCKED;
    else if (g->layers[g->layer_active].hide) reason = GP_REFUSE_HIDDEN;
    else if (ls->count > 0) {
        int at = gp_frame_for_drawing(g, scene_frame, autokey, additive, NULL);
        GpDrawing* d = at >= 0 ? gp_frame_drawing_mutable(&g->layers[g->layer_active].frames[at]) : NULL;
        stroke = d ? gp_drawing_add_stroke(d, ls->pts, ls->count, ls->mat, ls->cyclic) : -1;
        if (stroke < 0) reason = GP_REFUSE_MEMORY;
    }
    if (why) *why = reason;
    gp_live_clear(ls);
    return stroke;
}

bool gp_live_shape(GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t, const GpShape* sh) {
    mat4 inv;
    const Object* o = live_object(ls, s, &inv);
    int cap = 4 * (sh->subdiv + 1) + 2 + sh->ctrl_count * (sh->subdiv + 1); // never less than the shape's samples
    GpInputSample* in = o ? malloc(sizeof *in * (size_t)cap) : NULL;
    gp_live_clear(ls);
    if (!in) return false;
    bool cyclic = false, ok = true;
    int n = gp_shape_samples(sh, in, cap, &cyclic);
    for (int i = 0; i < n && ok; i++) {
        ls->samples_in++;
        ok = live_push(ls, v, s, o, &inv, t, in[i]) >= 0;
    }
    free(in);
    ls->cyclic = cyclic;
    return ok;
}

const char* gp_refusal_msgid(int why) {
    switch (why) {
    case GP_REFUSE_NO_LAYER: return N_("Sem camada ativa");
    case GP_REFUSE_LOCKED: return N_("Camada travada");
    case GP_REFUSE_HIDDEN: return N_("Camada oculta");
    case GP_REFUSE_MEMORY: return N_("Memória insuficiente");
    default: return "";
    }
}

// --- Screen helpers ------------------------------------------------------------------------------------------------------

// A point in UI pixels with its clip w (view3d_project's math; m = viewproj x the object's matrix); w 0: not projected
typedef struct ScreenPt {
    float x, y, w;
} ScreenPt;

static ScreenPt screen_of(const View3D* v, const mat4* m, vec3 p) {
    vec4 c = mat4_mul_v4(*m, (vec4){ p.x, p.y, p.z, 1.0f });
    ScreenPt o = { 0.0f, 0.0f, 0.0f };
    if (c.w <= 1e-5f) return o;
    o.x = v->x + (c.x / c.w * 0.5f + 0.5f) * v->w;
    o.y = v->y + (c.y / c.w * 0.5f + 0.5f) * v->h;
    o.w = c.w;
    return o;
}

// The screen rectangle of an object-space box; false when a corner does not project (nothing may be rejected by it)
static bool screen_rect(const View3D* v, const mat4* m, vec3 lo, vec3 hi, float r[4]) {
    vec4 base = mat4_mul_v4(*m, (vec4){ lo.x, lo.y, lo.z, 1.0f });
    float d[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z };
    r[0] = r[1] = FLT_MAX;
    r[2] = r[3] = -FLT_MAX;
    for (int i = 0; i < 8; i++) {
        float x = base.x, y = base.y, w = base.w;
        for (int a = 0; a < 3; a++)
            if (i & (1 << a)) x += m->m[a * 4] * d[a], y += m->m[a * 4 + 1] * d[a], w += m->m[a * 4 + 3] * d[a];
        if (!(w > 1e-5f)) return false;
        float inv = 1.0f / w;
        float sx = v->x + (x * inv * 0.5f + 0.5f) * v->w, sy = v->y + (y * inv * 0.5f + 0.5f) * v->h;
        r[0] = sx < r[0] ? sx : r[0], r[1] = sy < r[1] ? sy : r[1];
        r[2] = sx > r[2] ? sx : r[2], r[3] = sy > r[3] ? sy : r[3];
    }
    return true;
}

static float rect_point_sq(const float r[4], float x, float y) {
    float dx = x < r[0] ? r[0] - x : x > r[2] ? x - r[2] : 0.0f;
    float dy = y < r[1] ? r[1] - y : y > r[3] ? y - r[3] : 0.0f;
    return dx * dx + dy * dy;
}

// --- The eraser ----------------------------------------------------------------------------------------------------------

// The capsule of radius r around the UI-pixel segment (x0, y0) - (x1, y1); with box, the rectangle whose corners they
// are (x0 <= x1, y0 <= y1)
typedef struct Eraser {
    const View3D* v;
    mat4 mvp; // viewproj x the object's matrix
    float x0, y0, x1, y1, r;
    bool box;
} Eraser;

static bool box_has(const Eraser* e, const ScreenPt* p) {
    return p->w > 0.0f && p->x >= e->x0 && p->x <= e->x1 && p->y >= e->y0 && p->y <= e->y1;
}

// Whether the rectangle is farther than r from the capsule's segment (two convex shapes apart are closest at a vertex of
// one of them; Liang-Barsky says whether they meet)
static bool rect_outside(const Eraser* e, const float r[4]) {
    float t0 = 0.0f, t1 = 1.0f, dx = e->x1 - e->x0, dy = e->y1 - e->y0;
    float p[4] = { -dx, dx, -dy, dy }, q[4] = { e->x0 - r[0], r[2] - e->x0, e->y0 - r[1], r[3] - e->y0 };
    bool meet = true;
    for (int i = 0; i < 4 && meet; i++) {
        if (p[i] == 0.0f) meet = q[i] >= 0.0f;
        else if (p[i] < 0.0f) t0 = fmaxf(t0, q[i] / p[i]);
        else t1 = fminf(t1, q[i] / p[i]);
    }
    if (meet && t0 <= t1) return false;
    float lim = (e->r + 0.5f) * (e->r + 0.5f); // half a pixel of slack for the rounding
    if (rect_point_sq(r, e->x0, e->y0) <= lim || rect_point_sq(r, e->x1, e->y1) <= lim) return false;
    for (int i = 0; i < 4; i++) {
        float t, d = segment_px(r[i & 1 ? 2 : 0], r[i & 2 ? 3 : 1], e->x0, e->y0, e->x1, e->y1, &t);
        if (d * d <= lim) return false;
    }
    return true;
}

static bool box_outside(const Eraser* e, vec3 lo, vec3 hi) {
    float r[4];
    if (!screen_rect(e->v, &e->mvp, lo, hi, r)) return false;
    if (!e->box) return rect_outside(e, r);
    // half a pixel of slack for the rounding
    return r[2] < e->x0 - 0.5f || r[0] > e->x1 + 0.5f || r[3] < e->y0 - 0.5f || r[1] > e->y1 + 0.5f;
}

// Grows [*lo, *hi] with [a, b] (the parts of one convex shape: their union is one interval)
static void join(float* lo, float* hi, float a, float b) {
    if (a >= b) return;
    if (a < *lo) *lo = a;
    if (b > *hi) *hi = b;
}

// The line a + s * d inside the circle at (cx, cy)
static void circle_part(float ax, float ay, float dx, float dy, float cx, float cy, float r, float* lo, float* hi) {
    float fx = ax - cx, fy = ay - cy;
    float qa = dx * dx + dy * dy, qb = 2.0f * (fx * dx + fy * dy), qc = fx * fx + fy * fy - r * r;
    float disc = qb * qb - 4.0f * qa * qc;
    if (disc <= 0.0f) return;
    float root = sqrtf(disc);
    join(lo, hi, (-qb - root) / (2.0f * qa), (-qb + root) / (2.0f * qa));
}

// k0 + k1 * s kept inside [min, max]: narrows [*a, *b]
static void slab(float k0, float k1, float min, float max, float* a, float* b) {
    if (fabsf(k1) < 1e-9f) {
        if (k0 < min || k0 > max) *b = *a - 1.0f;
        return;
    }
    float p = (min - k0) / k1, q = (max - k0) / k1;
    *a = fmaxf(*a, fminf(p, q));
    *b = fminf(*b, fmaxf(p, q));
}

// The part [*t0, *t1] of the segment a-b inside the capsule, as OBJECT-space parameters (found on the screen segment and
// corrected by the ends' clip w: the new end lands on the capsule's border); false when none or an end does not project
static bool inside_part(const Eraser* e, const ScreenPt* a, const ScreenPt* b, float* t0, float* t1) {
    if (a->w <= 0.0f || b->w <= 0.0f) return false;
    float dx = b->x - a->x, dy = b->y - a->y, len2 = dx * dx + dy * dy;
    if (len2 < 1e-12f) {
        float t;
        if (segment_px(a->x, a->y, e->x0, e->y0, e->x1, e->y1, &t) > e->r) return false;
        *t0 = 0.0f, *t1 = 1.0f;
        return true;
    }
    float lo = FLT_MAX, hi = -FLT_MAX;
    circle_part(a->x, a->y, dx, dy, e->x0, e->y0, e->r, &lo, &hi);
    float ux = e->x1 - e->x0, uy = e->y1 - e->y0, len = sqrtf(ux * ux + uy * uy);
    if (len > 1e-6f) { // the other end's circle and the body between them
        circle_part(a->x, a->y, dx, dy, e->x1, e->y1, e->r, &lo, &hi);
        ux /= len, uy /= len;
        float fx = a->x - e->x0, fy = a->y - e->y0, from = -1e30f, to = 1e30f;
        slab(fx * ux + fy * uy, dx * ux + dy * uy, 0.0f, len, &from, &to);
        slab(fy * ux - fx * uy, dy * ux - dx * uy, -e->r, e->r, &from, &to);
        join(&lo, &hi, from, to);
    }
    if (hi <= 0.0f || lo >= 1.0f) return false;
    float s0 = lo > 0.0f ? lo : 0.0f, s1 = hi < 1.0f ? hi : 1.0f;
    // a sliver: an end the last pass left on the border is not cut again (a still pointer changes nothing)
    if ((s0 > 0.0f || s1 < 1.0f) && (s1 - s0) * sqrtf(len2) < 0.01f) return false;
    *t0 = s0 <= 0.0f ? 0.0f : s0 * a->w / (s0 * a->w + (1.0f - s0) * b->w);
    *t1 = s1 >= 1.0f ? 1.0f : s1 * a->w / (s1 * a->w + (1.0f - s1) * b->w);
    return true;
}

static int stroke_segments(const GpStroke* st) { return st->count == 1 ? 1 : st->count - 1 + (st->cyclic ? 1 : 0); }

static bool stroke_hit(const Eraser* e, const ScreenPt* sp, const GpStroke* st) {
    if (e->box) {
        for (int i = 0; i < st->count; i++)
            if (box_has(e, &sp[i])) return true;
        return false;
    }
    for (int i = 0; i < stroke_segments(st); i++) {
        float t0, t1;
        if (inside_part(e, &sp[i], &sp[(i + 1) % st->count], &t0, &t1)) return true;
    }
    return false;
}

static GpPoint lerp_point(const GpPoint* a, const GpPoint* b, float t) {
    GpPoint p;
    p.co = v3_add(a->co, v3_scale(v3_sub(b->co, a->co), t));
    p.radius = a->radius + (b->radius - a->radius) * t;
    p.opacity = a->opacity + (b->opacity - a->opacity) * t;
    return p;
}

// Stroke k of d (exclusive) replaced by its pieces outside the capsule (sp: its points on screen); the pieces of one
// point go
static bool cut_stroke(const Eraser* e, GpDrawing* d, int k, const ScreenPt* sp) {
    const GpPoint* src = NULL;
    const GpStroke* st = gp_drawing_stroke(d, k, &src);
    if (st->count == 1) return gp_drawing_replace_stroke(d, k, NULL, NULL, 0) >= 0; // a hit dot goes
    int segs = stroke_segments(st);
    GpPoint* buf = malloc(sizeof *buf * (size_t)(3 * segs + 2)); // the pieces one after the other
    GpPoint* out = malloc(sizeof *out * (size_t)(3 * segs + 2)); // the ones that stay, in order
    int* ends = malloc(sizeof *ends * (size_t)(segs + 2));
    int* counts = malloc(sizeof *counts * (size_t)(segs + 2));
    if (!buf || !out || !ends || !counts) {
        free(buf), free(out), free(ends), free(counts);
        return false;
    }
    int n = 0, pieces = 0, start = 0;
    float t0, t1;
    bool first_open = !(inside_part(e, &sp[0], &sp[1], &t0, &t1) && t0 <= 0.0f); // the first piece begins at point 0
    if (first_open) buf[n++] = src[0];
    for (int i = 0; i < segs; i++) {
        const GpPoint *a = &src[i], *b = &src[(i + 1) % st->count];
        if (!inside_part(e, &sp[i], &sp[(i + 1) % st->count], &t0, &t1)) {
            buf[n++] = *b;
            continue;
        }
        if (t0 > 0.0f) buf[n++] = lerp_point(a, b, t0);
        if (n > start) ends[pieces++] = n, start = n; // the piece ends at the capsule
        if (t1 < 1.0f) {
            buf[n++] = lerp_point(a, b, t1);
            buf[n++] = *b;
        }
    }
    bool last_open = n > start; // the last piece reaches the stroke's end
    if (last_open) ends[pieces++] = n;
    int from = 0, first = 0, kept = 0, used = 0;
    if (st->cyclic && first_open && last_open && pieces > 1) { // joined over the closing point (point 0 is in both)
        int head = ends[0], tail_from = ends[pieces - 2], tail = ends[pieces - 1] - tail_from;
        memcpy(out, buf + tail_from, sizeof *out * (size_t)tail);
        memcpy(out + tail, buf + 1, sizeof *out * (size_t)(head - 1));
        if (tail + head - 1 > 1) used = counts[kept++] = tail + head - 1;
        from = ends[0];
        first = 1;
        pieces--;
    }
    for (int i = first; i < pieces; i++) {
        int len = ends[i] - from;
        if (len > 1) {
            memcpy(out + used, buf + from, sizeof *out * (size_t)len);
            counts[kept++] = len;
            used += len;
        }
        from = ends[i];
    }
    bool ok = gp_drawing_replace_stroke(d, k, out, counts, kept) >= 0;
    free(buf), free(out), free(ends), free(counts);
    return ok;
}

// Stroke k of d replaced by the runs of its points outside the rectangle (a run of one point stays, as Blender's box
// erase); a closed stroke opens, the run that wraps around its end first
static bool cut_box(const Eraser* e, GpDrawing* d, int k, const ScreenPt* sp) {
    const GpPoint* src = NULL;
    const GpStroke* st = gp_drawing_stroke(d, k, &src);
    int n = st->count, from = 0;
    GpPoint* out = malloc(sizeof *out * (size_t)n);
    int* counts = malloc(sizeof *counts * (size_t)(n / 2 + 1));
    if (!out || !counts) {
        free(out), free(counts);
        return false;
    }
    if (st->cyclic && !box_has(e, &sp[0]) && !box_has(e, &sp[n - 1])) { // from where the wrapping run begins
        from = n - 1;
        while (from > 0 && !box_has(e, &sp[from - 1])) from--;
    }
    int used = 0, runs = 0, run = 0;
    for (int j = 0; j < n; j++) {
        int i = (from + j) % n;
        if (!box_has(e, &sp[i])) {
            out[used++] = src[i];
            run++;
        } else if (run) {
            counts[runs++] = run;
            run = 0;
        }
    }
    if (run) counts[runs++] = run;
    bool ok = gp_drawing_replace_stroke(d, k, out, counts, runs) >= 0;
    free(out), free(counts);
    return ok;
}

// A stroke the pass touched: its index in the drawing and where its points on screen are in the scratch
typedef struct EraseHit {
    int stroke;
    size_t at;
} EraseHit;

typedef struct Sweep {
    ScreenPt* sp; // the scratch: every point of a kept stroke projected once; the hit strokes' stay
    size_t sp_count, sp_cap;
    EraseHit* hits;
    int hit_count, hit_cap;
} Sweep;

// The strokes of d the capsule touches, in order. False without memory.
static bool sweep_find(const Eraser* e, const GpDrawing* d, Sweep* sw) {
    for (int j = 0; j < d->block_count; j++) {
        const GpBlock* bk = d->blocks[j];
        vec3 lo, hi;
        if (gp_block_bounds(bk, &lo, &hi) && box_outside(e, lo, hi)) continue;
        for (int k = 0; k < bk->stroke_count; k++) {
            const GpStroke* st = &bk->strokes[k];
            if (gp_block_stroke_bounds(bk, k, &lo, &hi) && box_outside(e, lo, hi)) continue;
            size_t need = sw->sp_count + (size_t)st->count;
            if (need > sw->sp_cap) {
                size_t cap = sw->sp_cap ? sw->sp_cap * 2 : 1024;
                if (cap < need) cap = need;
                ScreenPt* p = realloc(sw->sp, sizeof *p * cap);
                if (!p) return false;
                sw->sp = p;
                sw->sp_cap = cap;
            }
            ScreenPt* sp = sw->sp + sw->sp_count;
            for (int i = 0; i < st->count; i++) sp[i] = screen_of(e->v, &e->mvp, bk->points[st->first + i].co);
            if (!stroke_hit(e, sp, st)) continue;
            if (sw->hit_count == sw->hit_cap) {
                int cap = sw->hit_cap ? sw->hit_cap * 2 : 16;
                EraseHit* p = realloc(sw->hits, sizeof *p * (size_t)cap);
                if (!p) return false;
                sw->hits = p;
                sw->hit_cap = cap;
            }
            sw->hits[sw->hit_count++] = (EraseHit){ d->block_first[j] + k, sw->sp_count };
            sw->sp_count = need;
        }
    }
    return true;
}

// The hits of one drawing applied: how many strokes changed
static int erase_hits(const Eraser* e, GpFrame* key, const Sweep* sw, int mode) {
    // copy on write: only the blocks hit are made again, the others stay shared with whoever holds the old drawing
    GpDrawing* m = gp_frame_drawing_mutable(key);
    if (!m) return 0;
    if (mode != GP_ERASE_POINT) { // the whole strokes, in one pass
        uint8_t* drop = calloc((size_t)m->stroke_count, 1);
        if (!drop) return 0;
        for (int i = 0; i < sw->hit_count; i++) drop[sw->hits[i].stroke] = 1;
        int gone = gp_drawing_remove_strokes(m, drop);
        free(drop);
        return gone > 0 ? gone : 0;
    }
    int changed = 0;
    // from the last to the first: a replacement does not move the earlier indices
    for (int i = sw->hit_count - 1; i >= 0; i--) {
        const ScreenPt* sp = sw->sp + sw->hits[i].at;
        bool ok = e->box ? cut_box(e, m, sw->hits[i].stroke, sp) : cut_stroke(e, m, sw->hits[i].stroke, sp);
        if (!ok) break; // without memory: what was cut stays cut
        changed++;
    }
    return changed;
}

// The eraser on every editable layer's shown drawing, or on the active one's alone ("Active Layer")
static int erase_layers(Scene* s, int object, int scene_frame, Eraser* e, int mode) {
    if (object < 0 || object >= s->object_count) return 0;
    GpData* g = object_gpencil(s, &s->objects[object]);
    if (!g) return 0;
    bool active_only = s->gp_tool && s->gp_tool->erase_active_only;
    e->mvp = mat4_mul(e->v->viewproj, object_matrix(&s->objects[object]));
    Sweep sw = { 0 };
    int changed = 0;
    for (int li = 0; li < g->layer_count; li++) {
        if (active_only && li != g->layer_active) continue;
        GpLayer* l = &g->layers[li];
        int at = l->lock || l->hide ? -1 : gp_layer_frame_at(l, scene_frame);
        if (at < 0) continue;
        sw.sp_count = 0;
        sw.hit_count = 0;
        // nothing touched: no copy, no new revision
        if (sweep_find(e, l->frames[at].drawing, &sw) && sw.hit_count) changed += erase_hits(e, &l->frames[at], &sw, mode);
    }
    free(sw.sp);
    free(sw.hits);
    return changed;
}

int gp_erase_sweep(Scene* s, int object, const View3D* v, int scene_frame, float x0, float y0, float x1, float y1,
                   float r_px, int mode) {
    Eraser e = { v, { { 0 } }, x0, y0, x1, y1, r_px, false };
    return erase_layers(s, object, scene_frame, &e, mode);
}

int gp_erase(Scene* s, int object, const View3D* v, int scene_frame, float mx, float my, float r_px, int mode) {
    return gp_erase_sweep(s, object, v, scene_frame, mx, my, mx, my, r_px, mode);
}

int gp_erase_box(Scene* s, int object, const View3D* v, int scene_frame, float x0, float y0, float x1, float y1, int mode) {
    if (x0 == x1 || y0 == y1) return 0;
    Eraser e = { v, { { 0 } }, fminf(x0, x1), fminf(y0, y1), fmaxf(x0, x1), fmaxf(y0, y1), 0.0f, true };
    return erase_layers(s, object, scene_frame, &e, mode);
}

// The object's world radius is the mean of its axes' scales: a box grown by the radius covers it on screen only when the
// axes are (nearly) equal and square to each other, else nothing is rejected by the boxes
static bool pick_boxes_hold(const mat4* m) {
    vec3 a[3];
    float len[3];
    for (int c = 0; c < 3; c++) {
        a[c] = v3(m->m[c * 4], m->m[c * 4 + 1], m->m[c * 4 + 2]);
        len[c] = v3_len(a[c]);
    }
    float lo = fminf(len[0], fminf(len[1], len[2])), hi = fmaxf(len[0], fmaxf(len[1], len[2]));
    if (!(lo > 1e-9f) || hi > lo * 1.001f) return false;
    for (int c = 0; c < 3; c++)
        if (fabsf(v3_dot(a[c], a[(c + 1) % 3])) > 1e-3f * lo * lo) return false;
    return true;
}

bool gp_screen_point(const View3D* v, const mat4* mvp, vec3 p, float* x, float* y) {
    ScreenPt at = screen_of(v, mvp, p);
    *x = at.x, *y = at.y;
    return at.w > 0.0f;
}

bool gp_screen_box(const View3D* v, const mat4* mvp, vec3 lo, vec3 hi, float rect[4]) {
    return screen_rect(v, mvp, lo, hi, rect);
}

float gp_pick_strokes(const Scene* s, const Object* o, const View3D* v, int scene_frame, float mx, float my, float max_px,
                      bool editable, int* layer, int* frame_index, int* stroke) {
    const GpData* g = object_gpencil_c(s, o);
    if (!g) return -1.0f;
    mat4 m = object_matrix(o);
    mat4 mvp = mat4_mul(v->viewproj, m);
    float scale = mean_scale(&m), best = FLT_MAX;
    bool boxes = pick_boxes_hold(&m);
    float reach = (max_px + 1.0f) * (max_px + 1.0f), r[4];
    vec3 lo, hi;
    if (boxes) { // the whole object far from the pointer
        if (!gp_data_bounds(g, scene_frame, &lo, &hi)) return -1.0f;
        if (screen_rect(v, &mvp, lo, hi, r) && rect_point_sq(r, mx, my) > reach) return -1.0f;
    }
    for (int li = 0; li < g->layer_count; li++) {
        const GpLayer* l = &g->layers[li];
        int at = l->hide || (editable && l->lock) ? -1 : gp_layer_frame_at(l, scene_frame);
        if (at < 0) continue;
        const GpDrawing* d = l->frames[at].drawing;
        for (int j = 0; j < d->block_count; j++) {
            const GpBlock* bk = d->blocks[j];
            if (boxes && gp_block_bounds(bk, &lo, &hi) && screen_rect(v, &mvp, lo, hi, r) && rect_point_sq(r, mx, my) > reach)
                continue;
            for (int k = 0; k < bk->stroke_count; k++) {
                const GpStroke* st = &bk->strokes[k];
                if (boxes && gp_block_stroke_bounds(bk, k, &lo, &hi) && screen_rect(v, &mvp, lo, hi, r) &&
                    rect_point_sq(r, mx, my) > reach)
                    continue;
                const GpPoint* p = bk->points + st->first;
                int segs = st->count == 1 ? 1 : st->count - 1 + (st->cyclic ? 1 : 0);
                ScreenPt first = screen_of(v, &mvp, p[0].co), pa = first;
                for (int i = 0; i < segs; i++) {
                    int n = (i + 1) % st->count;
                    ScreenPt pb = n ? screen_of(v, &mvp, p[n].co) : first, from = pa;
                    pa = pb;
                    if (from.w <= 0.0f || pb.w <= 0.0f) continue;
                    float t, dist = segment_px(mx, my, from.x, from.y, pb.x, pb.y, &t);
                    const GpPoint *a = &p[i], *b = &p[n];
                    vec3 at_obj = v3_add(a->co, v3_scale(v3_sub(b->co, a->co), t));
                    dist -= (a->radius + (b->radius - a->radius) * t) * scale /
                            view3d_pixel_size(v, mat4_mul_point(m, at_obj));
                    if (dist < 0.0f) dist = 0.0f;
                    if (dist <= best) { // a tie goes to the one drawn last (the one on top)
                        best = dist;
                        if (layer) *layer = li, *frame_index = at, *stroke = d->block_first[j] + k;
                    }
                }
            }
        }
    }
    return best <= max_px ? best : -1.0f;
}

float gp_pick_px(const Scene* s, const Object* o, const View3D* v, int scene_frame, float mx, float my, float max_px) {
    return gp_pick_strokes(s, o, v, scene_frame, mx, my, max_px, false, NULL, NULL, NULL);
}
