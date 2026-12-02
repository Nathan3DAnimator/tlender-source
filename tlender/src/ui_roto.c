// The Rotoscoping editor (ED_ROTO): the clip of a mask (a scene image: a movie, a sequence or a still) at the current
// frame with the mask's shapes over it, the tools of the roto programs and Blender's mask editor:
//   - Select (W): click a point or a handle, Shift adds, drag moves; drag on the empty canvas: box (B too); Ctrl+click
//     on a shape inserts a point, elsewhere adds one to the active shape; Shift+drag on a point: its feather.
//   - Draw Bézier (P) / B-spline (Shift+P): clicks add points (drag: the handles), clicking the first point closes the
//     shape, Enter / right click ends it open.
//   - Feather (E): drag from a point outwards (or inwards) sets its feather.
//   - Recortar com pins (Alt+W, the Roto Brush key; the default tool): drag a box around the object and/or put pins on
//     it: a click is a circle that includes everything inside it (right click or Ctrl+click: excludes, the background;
//     right click on a pin removes it; the toolbar's Objeto / Fundo switch for touch screens), Ctrl+wheel its
//     radius, dragging a pin moves it, Shift+click removes it; a box keeps the frame's pins; the matte is computed at
//     once (the key's fine matte: roto_matte.h) and Ctrl+P / Shift+Ctrl+P propagates it.
//   The side panel opens on Recortar, the guided cut: 1 the clip (Abrir vídeo makes the automatic layer and picks the
//   pins), 2 the pins, 3 propagate, 4 the quality (Rápida / Boa / Máxima: quality_apply), 5 export the cutout (RGBA PNG
//   16) or the plane in the camera (ui_keyplane.c); Avançado holds the engines and the knobs. The canvas' top line says
//   the next step.
//   G / R / S / Alt+S transform the selection (Alt+S the feather), I keys the shape, Shift+I the selected points, Alt+I
//   removes the key, Ctrl+T tracks the layer's plane forward (Shift+Ctrl+T back, Alt+T one frame), Z switches the
//   mask display, N the side panel (mask, layers, shape, track, automatic, export).
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_update.h"
#include "comp_nodes.h"
#include "imageout.h"
#include "imagelib.h"
#include "io_common.h"
#include "mask.h"
#include "platform.h"
#include "mocap_models.h"
#include "roto_auto.h"
#include "roto_cutout.h"
#include "roto_matte.h"
#include "roto_sam.h"
#include "roto_track.h"
#include "tasks.h"
#include "ui.h"
#include "ui_keyplane.h"
#include "ui_numfield.h"
#include "video_in.h"
#include "viewtex.h"

typedef enum RotoTool { RT_SELECT = 0, RT_BEZIER, RT_BSPLINE, RT_FEATHER, RT_AUTO } RotoTool;
typedef enum RotoOverlay { RO_OUTLINE = 0, RO_TINT, RO_MATTE, RO_COUNT } RotoOverlay;
// The side panel's tabs: Recortar (the guided cut: clip, pins, propagate, quality, use) first and open by default.
enum { ROTO_TAB_CUT = 0, ROTO_TAB_MASK, ROTO_TAB_SHAPE, ROTO_TAB_TRACK };

typedef struct RotoView {
    int area;
    float cx, cy;  // clip pixel at the canvas center (y up)
    float zoom;    // screen pixels per clip pixel; 0: frame on the next draw
    int overlay;   // RotoOverlay
    SidePanelState side;
} RotoView;

#define ROTO_MAX_VIEWS 16
static RotoView s_views[ROTO_MAX_VIEWS];
static int s_view_count;
static int s_tool = RT_AUTO; // the pins: the guided cut is what the editor opens to (P draws a shape)

static float s_ox, s_oy, s_w, s_h; // the canvas being drawn

// A drag or a modal transform in progress
typedef enum DragKind { DK_NONE = 0, DK_POINTS, DK_HANDLE, DK_FEATHER, DK_BOX, DK_SEED_BOX, DK_MODAL, DK_PIN } DragKind;
typedef struct SelRef {
    int layer, spline, point;
    MaskPointValue orig; // the value at the frame (normalized) when the transform started
} SelRef;
static struct {
    int kind;        // DragKind
    int modal;       // 'G', 'R', 'S', 'F' (feather scale)
    int area;
    float mx0, my0;  // mouse at the start (screen)
    float px0, py0;  // pivot / start in clip pixels
    bool moved;
    int handle;      // DK_HANDLE: 1 or 2
    SelRef* sel;
    int nsel;
    bool box_add, box_sub;
} s_drag;

// The shape being drawn
static struct {
    bool active;
    int mask, layer, spline;
    bool dragging; // the last point's handles follow the mouse while the button is held
} s_draw;

// The mask's display (the overlay image)
typedef struct OverlayImage {
    TlImage img;
    uint64_t key;
} OverlayImage;
static OverlayImage s_ov[ROTO_MAX_VIEWS];

static RotoAutoParams s_auto_params;
static RotoTrackOptions s_track_opts;
static bool s_params_init;
static char s_export_path[MASK_PATH_LEN] = "//roto/recorte_####";
static int s_export_format = 3; // 0 PNG 8, 1 PNG 16, 2 EXR; the cutout (A2): 3 RGBA PNG 16 (the default), 4 RGBA EXR
static int s_spline_points = 48;
// The key's pins: the radius of a new pin (a fraction of the clip's larger side), a pin's radius changed by Ctrl+wheel
// (the frame runs again when Ctrl is let go)
static float s_pin_radius = 0.03f;
static bool s_pin_dirty;
// A click marks the background instead of the object (the touch screens' switch on the toolbar: no right button there)
static bool s_pin_exclude;

// The cut's quality as the user picks it: Rápida (SAM 2 + the soft edge), Boa (+ ViTMatte-S on the edge), Máxima
// (+ ViTMatte-B). The engine's presets (roto_auto_params_quality in roto_auto.h) turn it into the options.
enum { RQ_FAST = ROTO_QUALITY_FAST, RQ_GOOD = ROTO_QUALITY_GOOD, RQ_BEST = ROTO_QUALITY_MAX, RQ_COUNT };
static int s_quality = RQ_GOOD;
static void quality_apply(int q, RotoAutoParams* p) {
    p->engine = ROTO_ENGINE_AUTO;
    if (q != RQ_FAST) p->matting = ROTO_MATTING_AUTO;
    roto_auto_params_quality(p, (RotoQuality)q);
}
// The quality the options are at, -1 when they were changed by hand (Avançado).
static int quality_of(const RotoAutoParams* p) {
    if (p->engine != ROTO_ENGINE_AUTO || (p->matting != ROTO_MATTING_EDGE && p->matting != ROTO_MATTING_AUTO)) return -1;
    return (int)roto_auto_params_quality_of(p);
}

static void params_init(void) {
    if (s_params_init) return;
    roto_auto_params_default(&s_auto_params);
    roto_track_options_default(&s_track_opts);
    quality_apply(s_quality, &s_auto_params);
    s_params_init = true;
}

static RotoView* view_for(int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < ROTO_MAX_VIEWS ? s_view_count++ : ROTO_MAX_VIEWS - 1;
    RotoView* v = &s_views[i];
    memset(v, 0, sizeof *v);
    v->area = area;
    v->overlay = RO_TINT;
    v->side.open = true;
    return v;
}

// --- Masks and the clip ------------------------------------------------------------------------------------------------

static MaskSet* masks(App* app) { return app->scene.masks; }

static Mask* active_mask(App* app) { return mask_set_active(masks(app)); }

static MaskLayer* active_layer(Mask* m) {
    return m && m->active_layer >= 0 && m->active_layer < m->layer_count ? &m->layers[m->active_layer] : NULL;
}

static int clip_index(App* app, const Mask* m) { return m && m->clip[0] ? imagelib_find(&app->scene, m->clip) : -1; }

// The clip's frame at the scene frame (an image cache entry kept current by the app) and its size.
static const TlImage* clip_image(App* app, const Mask* m) {
    int i = clip_index(app, m);
    return i >= 0 ? imagelib_cache_get(&app->scene, i) : NULL;
}

// The mask's pixel size follows its clip.
static void sync_clip_size(App* app, Mask* m) {
    int i = clip_index(app, m);
    if (i < 0) return;
    const SceneImage* si = &app->scene.images[i];
    int kind = imagelib_video_kind(si), w = 0, h = 0;
    if (kind != VIDEO_NONE) {
        const VideoInfo* vi = video_info(si->path, kind);
        if (vi && vi->kind != VIDEO_NONE) w = vi->width, h = vi->height;
    } else {
        const TlImage* im = imagelib_cache_get(&app->scene, i);
        if (im && im->width > 0) w = im->width, h = im->height;
    }
    if (w > 0 && h > 0 && (w != m->width || h != m->height)) {
        m->width = w, m->height = h;
        mask_touch(m);
    }
}

static Mask* ensure_mask(App* app) {
    MaskSet* s = scene_masks(&app->scene);
    if (!s) return NULL;
    Mask* m = mask_set_active(s);
    if (m) return m;
    int i = mask_set_add(s, "Mask");
    if (i < 0) return NULL;
    m = &s->masks[i];
    m->frame_start = app->scene.frame_start, m->frame_end = app->scene.frame_end;
    m->width = app->scene.render.res_x, m->height = app->scene.render.res_y;
    return m;
}

// The clip's frame at a scene frame as RGBA8 rows top first (malloc'd): what the tracker and the automatic roto read.
static uint8_t* clip_rgba(App* app, const Mask* m, int frame, int* w, int* h) {
    int i = clip_index(app, m);
    if (i < 0) return NULL;
    const SceneImage* si = &app->scene.images[i];
    int kind = imagelib_video_kind(si);
    if (kind != VIDEO_NONE) return video_in_read_rgba(si->path, kind, image_user_frame(&si->user, frame), w, h);
    TlImage im;
    memset(&im, 0, sizeof im);
    if (!image_load_file(&im, si->path) || !im.texels) {
        image_data_free(&im);
        return NULL;
    }
    uint8_t* out = malloc((size_t)im.width * im.height * 4);
    if (out)
        for (int y = 0; y < im.height; y++) // texels bottom row first
            memcpy(out + (size_t)y * im.width * 4, im.texels + (size_t)(im.height - 1 - y) * im.width, (size_t)im.width * 4);
    *w = im.width, *h = im.height;
    image_data_free(&im);
    return out;
}

typedef struct ClipCtx {
    App* app;
    const Mask* m;
} ClipCtx;

static bool clip_gray(void* user, int frame, RotoGray* out) {
    ClipCtx* c = user;
    int w, h;
    uint8_t* px = clip_rgba(c->app, c->m, frame, &w, &h);
    if (!px) return false;
    bool ok = roto_gray_from_rgba(out, px, w, h);
    free(px);
    return ok;
}

static bool clip_color(void* user, int frame, RotoRGB* out) {
    ClipCtx* c = user;
    int w, h;
    uint8_t* px = clip_rgba(c->app, c->m, frame, &w, &h);
    if (!px) return false;
    bool ok = roto_rgb_from_rgba(out, px, w, h);
    free(px);
    return ok;
}

// --- Coordinates -------------------------------------------------------------------------------------------------------

static float to_sx(const RotoView* v, float px) { return s_ox + s_w * 0.5f + (px - v->cx) * v->zoom; }
static float to_sy(const RotoView* v, float py) { return s_oy + s_h * 0.5f - (py - v->cy) * v->zoom; }
static float to_px(const RotoView* v, float sx) { return v->cx + (sx - s_ox - s_w * 0.5f) / v->zoom; }
static float to_py(const RotoView* v, float sy) { return v->cy - (sy - s_oy - s_h * 0.5f) / v->zoom; }

static void layer_h(const MaskLayer* l, float frame, float h[9], float hi[9]) {
    mask_track_eval(&l->track, frame, h);
    if (!mat3_inverse(h, hi)) mat3_identity(hi);
}

// A normalized point of the layer -> clip pixels at the frame (through the track) and back.
static void norm_to_px(const Mask* m, const float h[9], const float* n, float* px, float* py) {
    float x, y;
    mask_to_pixels(m, n[0], n[1], &x, &y);
    mat3_apply(h, x, y, px, py);
}
static void px_to_norm(const Mask* m, const float hi[9], float px, float py, float* n) {
    float x, y;
    mat3_apply(hi, px, py, &x, &y);
    mask_from_pixels(m, x, y, &n[0], &n[1]);
}

static void frame_view(RotoView* v, const Mask* m) {
    float w = m && m->width > 0 ? (float)m->width : 1920.0f, h = m && m->height > 0 ? (float)m->height : 1080.0f;
    v->cx = w * 0.5f, v->cy = h * 0.5f;
    v->zoom = fminf((s_w - 30.0f) / w, (s_h - 30.0f) / h);
    if (v->zoom <= 0.0f) v->zoom = 0.1f;
}

static void zoom_at(RotoView* v, float f, float mx, float my) {
    float px = to_px(v, mx), py = to_py(v, my);
    v->zoom = clampf(v->zoom * f, 1.0f / 64.0f, 64.0f);
    v->cx += px - to_px(v, mx);
    v->cy += py - to_py(v, my);
}

// --- Selection ---------------------------------------------------------------------------------------------------------

static void select_all(Mask* m, int action) { // 0 deselect, 1 select, 2 invert
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        if (l->hide || l->locked) continue;
        for (int s = 0; s < l->spline_count; s++)
            for (int i = 0; i < l->splines[s].point_count; i++) {
                MaskPoint* p = &l->splines[s].points[i];
                if (action == 0) p->select = 0;
                else if (action == 1) p->select = MASK_SEL_POINT;
                else p->select = (p->select & MASK_SEL_POINT) ? 0 : MASK_SEL_POINT;
            }
    }
}

static int count_selected(const Mask* m) {
    int n = 0;
    for (int li = 0; li < m->layer_count; li++)
        for (int s = 0; s < m->layers[li].spline_count; s++)
            for (int i = 0; i < m->layers[li].splines[s].point_count; i++)
                n += (m->layers[li].splines[s].points[i].select & MASK_SEL_POINT) != 0;
    return n;
}

static void drag_free(void) {
    free(s_drag.sel);
    s_drag.sel = NULL;
    s_drag.nsel = 0;
}

// The selected points (with their values at the frame) into s_drag.sel; their median in clip pixels.
static int gather_selection(Mask* m, float frame, float* cx, float* cy) {
    drag_free();
    int n = count_selected(m);
    if (!n) return 0;
    s_drag.sel = malloc(sizeof *s_drag.sel * (size_t)n);
    if (!s_drag.sel) return 0;
    double sx = 0, sy = 0;
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        float h[9], hi[9];
        layer_h(l, frame, h, hi);
        for (int s = 0; s < l->spline_count; s++)
            for (int i = 0; i < l->splines[s].point_count; i++) {
                MaskPoint* p = &l->splines[s].points[i];
                if (!(p->select & MASK_SEL_POINT)) continue;
                SelRef* r = &s_drag.sel[s_drag.nsel++];
                r->layer = li, r->spline = s, r->point = i;
                mask_point_eval(p, frame, &r->orig);
                float px, py;
                norm_to_px(m, h, r->orig.co, &px, &py);
                sx += px, sy += py;
            }
    }
    *cx = (float)(sx / s_drag.nsel), *cy = (float)(sy / s_drag.nsel);
    return s_drag.nsel;
}

static void recalc_handles(Mask* m) {
    for (int li = 0; li < m->layer_count; li++)
        for (int s = 0; s < m->layers[li].spline_count; s++) {
            MaskSpline* sp = &m->layers[li].splines[s];
            bool any = false;
            for (int i = 0; i < sp->point_count && !any; i++)
                any = sp->points[i].handle == MASK_HANDLE_AUTO || sp->points[i].handle == MASK_HANDLE_VECTOR;
            if (any) mask_spline_calc_handles(sp);
        }
}

// Applies an affine map in clip pixels (2x2 + translation) around (cx, cy) to the gathered points at the frame; feather
// scaled by fs.
static void apply_transform(Mask* m, float frame, float a, float b, float c, float d, float tx, float ty, float cx, float cy,
                            float fs, bool feather_only) {
    for (int k = 0; k < s_drag.nsel; k++) {
        SelRef* r = &s_drag.sel[k];
        MaskLayer* l = &m->layers[r->layer];
        MaskPoint* p = &l->splines[r->spline].points[r->point];
        float h[9], hi[9];
        layer_h(l, frame, h, hi);
        MaskPointValue v = r->orig;
        if (!feather_only) {
            float* xy[3] = { v.co, v.h1, v.h2 };
            const float* oxy[3] = { r->orig.co, r->orig.h1, r->orig.h2 };
            for (int j = 0; j < 3; j++) {
                float px, py;
                norm_to_px(m, h, oxy[j], &px, &py);
                float dx = px - cx, dy = py - cy;
                float nx = cx + a * dx + b * dy + tx, ny = cy + c * dx + d * dy + ty;
                px_to_norm(m, hi, nx, ny, xy[j]);
            }
        } else {
            v.feather = r->orig.feather * fs;
        }
        mask_point_set(p, (int)lrintf(frame), &v);
    }
    recalc_handles(m);
    mask_touch(m);
}

static void restore_selection(Mask* m, float frame) {
    for (int k = 0; k < s_drag.nsel; k++) {
        SelRef* r = &s_drag.sel[k];
        MaskPoint* p = &m->layers[r->layer].splines[r->spline].points[r->point];
        mask_point_set(p, (int)lrintf(frame), &r->orig);
    }
    recalc_handles(m);
    mask_touch(m);
}

// --- Hit testing ---------------------------------------------------------------------------------------------------------

typedef struct Hit {
    int layer, spline, point, handle; // handle 0: the point, 1 / 2 the handles
    float d;
} Hit;

static bool hit_point(const RotoView* v, Mask* m, float frame, float mx, float my, Hit* out) {
    float best = 9.0f * ui_s();
    bool found = false;
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        if (l->hide || l->locked || l->kind != MASK_LAYER_SPLINES) continue;
        float h[9], hi[9];
        layer_h(l, frame, h, hi);
        for (int s = 0; s < l->spline_count; s++) {
            MaskSpline* sp = &l->splines[s];
            for (int i = 0; i < sp->point_count; i++) {
                MaskPointValue pv;
                mask_point_eval(&sp->points[i], frame, &pv);
                const float* xy[3] = { pv.co, pv.h1, pv.h2 };
                int nh = (sp->type == MASK_SPLINE_BEZIER && (sp->points[i].select & MASK_SEL_POINT)) ? 3 : 1;
                for (int k = 0; k < nh; k++) {
                    float px, py;
                    norm_to_px(m, h, xy[k], &px, &py);
                    float d = hypotf(to_sx(v, px) - mx, to_sy(v, py) - my);
                    if (k > 0) d -= 0.5f; // handles of the selected point win a tie
                    if (d < best) {
                        best = d;
                        out->layer = li, out->spline = s, out->point = i, out->handle = k, out->d = d;
                        found = true;
                    }
                }
            }
        }
    }
    return found;
}

// The nearest shape under the mouse: its segment and the parameter along it (for inserting a point).
static bool hit_curve(const RotoView* v, Mask* m, float frame, float mx, float my, int* layer, int* spline, int* seg,
                      float* t) {
    float best = 7.0f * ui_s();
    bool found = false;
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        if (l->hide || l->locked || l->kind != MASK_LAYER_SPLINES) continue;
        for (int s = 0; s < l->spline_count; s++) {
            MaskSpline* sp = &l->splines[s];
            int n;
            MaskPointValue* pv = mask_spline_eval(m, l, sp, frame, &n);
            if (!pv) continue;
            int segs = sp->cyclic ? n : n - 1;
            for (int g = 0; g < segs; g++) {
                const MaskPointValue *a = &pv[g], *b = &pv[(g + 1) % n];
                float prevx = 0, prevy = 0;
                for (int k = 0; k <= 24; k++) {
                    float u = (float)k / 24.0f, w = 1 - u, x, y;
                    if (sp->type == MASK_SPLINE_BEZIER) {
                        x = w * w * w * a->co[0] + 3 * w * w * u * a->h2[0] + 3 * w * u * u * b->h1[0] + u * u * u * b->co[0];
                        y = w * w * w * a->co[1] + 3 * w * w * u * a->h2[1] + 3 * w * u * u * b->h1[1] + u * u * u * b->co[1];
                    } else {
                        x = a->co[0] + (b->co[0] - a->co[0]) * u, y = a->co[1] + (b->co[1] - a->co[1]) * u;
                    }
                    float sx = to_sx(v, x), sy = to_sy(v, y);
                    if (k > 0) {
                        float dx = sx - prevx, dy = sy - prevy, l2 = dx * dx + dy * dy;
                        float q = l2 > 1e-9f ? ((mx - prevx) * dx + (my - prevy) * dy) / l2 : 0;
                        q = q < 0 ? 0 : (q > 1 ? 1 : q);
                        float d = hypotf(prevx + dx * q - mx, prevy + dy * q - my);
                        if (d < best) {
                            best = d;
                            *layer = li, *spline = s, *seg = g, *t = ((float)(k - 1) + q) / 24.0f;
                            found = true;
                        }
                    }
                    prevx = sx, prevy = sy;
                }
            }
            free(pv);
        }
    }
    return found;
}

// --- Editing operations --------------------------------------------------------------------------------------------------

// Inserts a point into segment seg of a Bézier spline at t without changing the curve (de Casteljau), keyed like the
// neighbors.
static void insert_point(Mask* m, int li, int si, int seg, float t, int frame) {
    MaskLayer* l = &m->layers[li];
    MaskSpline* sp = &l->splines[si];
    int n = sp->point_count;
    if (n < 2) return;
    int bidx = (seg + 1) % n;
    MaskPointValue a, b;
    mask_point_eval(&sp->points[seg], (float)frame, &a);
    mask_point_eval(&sp->points[bidx], (float)frame, &b);
    MaskPointValue nv;
    memset(&nv, 0, sizeof nv);
    for (int k = 0; k < 2; k++) {
        float p0 = a.co[k], p1 = sp->type == MASK_SPLINE_BEZIER ? a.h2[k] : a.co[k],
              p2 = sp->type == MASK_SPLINE_BEZIER ? b.h1[k] : b.co[k], p3 = b.co[k];
        float q0 = p0 + (p1 - p0) * t, q1 = p1 + (p2 - p1) * t, q2 = p2 + (p3 - p2) * t;
        float r0 = q0 + (q1 - q0) * t, r1 = q1 + (q2 - q1) * t;
        float s0 = r0 + (r1 - r0) * t;
        nv.co[k] = s0, nv.h1[k] = r0, nv.h2[k] = r1;
        if (sp->type == MASK_SPLINE_BEZIER) a.h2[k] = q0, b.h1[k] = q2;
    }
    nv.feather = a.feather + (b.feather - a.feather) * t;
    int at = mask_spline_add_point(sp, seg + 1, &nv, MASK_HANDLE_ALIGNED);
    if (at < 0) return;
    // the neighbors' handles shorten (the curve is unchanged)
    int ia = seg, ib = (at + 1) % sp->point_count;
    MaskPoint* pa = &sp->points[ia];
    MaskPoint* pb = &sp->points[ib];
    if (sp->type == MASK_SPLINE_BEZIER) {
        if (pa->handle == MASK_HANDLE_AUTO) pa->handle = MASK_HANDLE_ALIGNED;
        if (pb->handle == MASK_HANDLE_AUTO) pb->handle = MASK_HANDLE_ALIGNED;
        mask_point_set(pa, frame, &a);
        mask_point_set(pb, frame, &b);
    }
    mask_point_set(&sp->points[at], frame, &nv);
    select_all(m, 0);
    sp->points[at].select = MASK_SEL_POINT;
    mask_touch(m);
}

static void delete_selected(App* app, Mask* m) {
    int removed = 0;
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        if (l->locked) continue;
        for (int s = l->spline_count - 1; s >= 0; s--) {
            MaskSpline* sp = &l->splines[s];
            for (int i = sp->point_count - 1; i >= 0; i--)
                if (sp->points[i].select & MASK_SEL_POINT) {
                    mask_spline_remove_point(sp, i);
                    removed++;
                }
            if (sp->point_count == 0) mask_layer_remove_spline(l, s);
            else if (sp->point_count < 3) sp->cyclic = false;
        }
    }
    if (removed) {
        recalc_handles(m);
        mask_touch(m);
        undo_push(app, N_("Excluir pontos da máscara"));
    }
}

static void set_handle_type(App* app, Mask* m, int type) {
    int n = 0;
    for (int li = 0; li < m->layer_count; li++)
        for (int s = 0; s < m->layers[li].spline_count; s++)
            for (int i = 0; i < m->layers[li].splines[s].point_count; i++) {
                MaskPoint* p = &m->layers[li].splines[s].points[i];
                if (p->select & MASK_SEL_POINT) p->handle = (uint8_t)type, n++;
            }
    if (n) {
        recalc_handles(m);
        mask_touch(m);
        undo_push(app, N_("Tipo de alça"));
    }
}

static void toggle_cyclic(App* app, Mask* m) {
    bool any = false;
    for (int li = 0; li < m->layer_count; li++)
        for (int s = 0; s < m->layers[li].spline_count; s++) {
            MaskSpline* sp = &m->layers[li].splines[s];
            bool sel = false;
            for (int i = 0; i < sp->point_count && !sel; i++) sel = sp->points[i].select & MASK_SEL_POINT;
            if (sel && sp->point_count >= 3) sp->cyclic = !sp->cyclic, any = true;
        }
    if (any) {
        recalc_handles(m);
        mask_touch(m);
        undo_push(app, N_("Fechar / abrir a forma"));
    }
}

static void key_op(App* app, Mask* m, bool points_only, bool clear) {
    int f = app->scene.frame_current, n = 0;
    for (int li = 0; li < m->layer_count; li++) {
        MaskLayer* l = &m->layers[li];
        if (l->locked || l->kind != MASK_LAYER_SPLINES) continue;
        if (!points_only && li != m->active_layer) continue;
        n += clear ? mask_layer_unkey(l, f, points_only) : mask_layer_key(l, f, points_only, MASK_INTERP_SMOOTH);
    }
    if (n) {
        mask_touch(m);
        undo_push(app, clear ? N_("Apagar keyframe da máscara") : N_("Keyframe da máscara"));
        app_set_status(app, clear ? TR("Keyframe apagado em %d ponto(s)") : TR("Keyframe em %d ponto(s)"), n);
    }
}

// --- Long jobs: tracking and the automatic roto ----------------------------------------------------------------------------

typedef struct RotoJob {
    int kind; // 0 track, 1 auto run, 2 segment only, 3 to spline
    int from, to;
    bool resegment;
} RotoJob;
static RotoJob s_job;

static void run_job(App* app, void* user) {
    RotoJob* j = user;
    Mask* m = active_mask(app);
    if (!m) return;
    params_init();
    ClipCtx c = { app, m };
    char err[256] = "";
    int r = -1;
    double t0 = tl_time_seconds();
    if (j->kind == 0) {
        r = roto_track_layer(m, m->active_layer, j->from, j->to, clip_gray, &c, &s_track_opts, err, sizeof err);
        if (r >= 0) {
            undo_push(app, N_("Rastrear a camada"));
            if (err[0])
                app_set_status(app, "%s", err); // lost on the way: the frames before stay
            else
                app_set_status(app, TR("Rastreados %d quadro(s) em %.2f s"), r, tl_time_seconds() - t0);
            if (r > 0) app_set_frame(app, j->from + (j->to >= j->from ? r : -r));
        }
    } else if (j->kind == 1 || j->kind == 2) {
        r = roto_auto_run(m, m->active_layer, j->from, j->to, j->resegment, clip_color, &c, &s_auto_params, err, sizeof err);
        if (r >= 0) {
            undo_push(app, j->kind == 2 ? N_("Rotoscopia automática") : N_("Propagar a máscara"));
            const RotoAutoReport* rep = roto_auto_last_report();
            char fine[160] = ""; // who did the fine matte
            if (rep->matting == ROTO_MATTING_VITMATTE) snprintf(fine, sizeof fine, " · %s %s", TR("recorte fino:"), rep->matte_device);
            else if (rep->matting == ROTO_MATTING_OWN) snprintf(fine, sizeof fine, " · %s", TR("recorte fino próprio"));
            if (rep->sam)
                app_set_status(app, TR("Máscaras automáticas (SAM 2, %s): %d quadro(s) em %.2f s%s"), rep->device, r, tl_time_seconds() - t0, fine);
            else if (rep->note[0])
                app_set_status(app, TR("Máscaras automáticas (próprio: %s): %d quadro(s) em %.2f s%s"), rep->note, r, tl_time_seconds() - t0, fine);
            else
                app_set_status(app, TR("Máscaras automáticas: %d quadro(s) em %.2f s%s"), r, tl_time_seconds() - t0, fine);
            if (j->kind == 1 && r > 0) { // to the last frame the run reached (r leaves out a keyframe that was not redone)
                const MaskLayer* al = &m->layers[m->active_layer];
                int step = j->to >= j->from ? 1 : -1, last = j->from;
                while (last != j->to && mask_matte_has(al, last + step)) last += step;
                app_set_frame(app, last);
            }
        }
    } else if (j->kind == 3) {
        r = roto_auto_to_spline(m, m->active_layer, j->from, j->to, -1, s_spline_points, err, sizeof err);
        if (r >= 0) {
            m->active_layer = r;
            undo_push(app, N_("Converter em forma"));
            app_set_status(app, TR("Forma animada criada na camada \"%s\""), m->layers[r].name);
        }
    }
    if (r < 0 && err[0]) app_set_status(app, "%s", err);
}

static void job_busy(App* app, void* user) {
    static const char* const names[4] = { N_("Rastreando a forma"), N_("Rotoscopia automática"), N_("Rotoscopia automática"),
                                          N_("Convertendo em forma") };
    RotoJob* j = user;
    app_busy_run(app, names[j->kind], NULL, TASK_CANCELLABLE, run_job, user);
}

static void job_async(App* app, Mask* m, int kind, int from, int to, bool resegment);

bool app_open_external(const char* path_utf8); // app_shots_launch.c: a file or a folder in the system's own program

// An orange warning that wraps at the panel's width (igTextColored cut it at the edge).
static void warn_text(const char* s) {
    igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.6f, 0.3f, 1.0f));
    igTextWrapped("%s", s);
    igPopStyleColor(1);
}

// The panel's last result (an export that ended, a job cancelled): it stays under its step until the next action (a
// job, an export, another video) or its X, with the folder's button for an export (the status bar's went in seconds).
static char s_note[640], s_note_dir[1100];
static int s_note_step; // 3 propagate, 5 export; 0 none
static bool s_note_warn;

static void note_set(int step, bool warn, const char* dir, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_note, sizeof s_note, fmt, ap);
    va_end(ap);
    snprintf(s_note_dir, sizeof s_note_dir, "%s", dir ? dir : "");
    s_note_step = step, s_note_warn = warn;
}

static void note_clear(void) { s_note_step = 0; }

static void note_ui(int step) {
    if (s_note_step != step || !s_note[0]) return;
    float sc = ui_s();
    if (s_note_warn) warn_text(s_note);
    else {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(0.45f, 0.85f, 0.5f, 1.0f));
        igTextWrapped("%s", s_note);
        igPopStyleColor(1);
    }
    igPushID_Str("##roto_note");
#ifndef __ANDROID__
    if (s_note_dir[0]) {
        if (ui_button(TR("Abrir a pasta"), ICON_AS_FOLDER, igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc))
            app_open_external(s_note_dir);
        igSetItemTooltip("%s", s_note_dir);
        igSameLine(0, 4 * sc);
    }
#endif
    if (ui_icon_button("##close", ICON_CLOSE, false, TR("Fechar o aviso"))) note_clear();
    igPopID();
}

static void start_job(App* app, int kind, int from, int to, bool resegment) {
    Mask* m = active_mask(app);
    if (!m || clip_index(app, m) < 0) {
        if (kind != 3) {
            app_set_status(app, "%s", TR("Escolha o clipe da máscara (um vídeo, uma sequência ou uma imagem) no cabeçalho."));
            return;
        }
    }
    if (kind == 1 || kind == 2) { // the automatic roto: on its own thread (roto_job_*), the interface keeps going
        job_async(app, m, kind, from, to, resegment);
        return;
    }
    s_job.kind = kind, s_job.from = from, s_job.to = to, s_job.resegment = resegment;
    if (app_in_frame()) app_defer(app, job_busy, &s_job);
    else job_busy(app, &s_job);
}

// The automatic roto's job (roto_auto.h, roto_job_*): started here, polled every frame of the editor (job_poll): the
// frames it finished go into the layer, its progress to the status bar, Esc cancels it; at the end the undo step and the
// report. While it propagates the playhead follows the frames it makes, unless the user moved it.
static int s_follow = INT_MIN;
static double s_shown;
static int s_shown_pass = -1;

// The mask's clip readable from any thread (the job, the export). False without a clip.
static bool make_clip(App* app, const Mask* m, RotoClip* clip) {
    memset(clip, 0, sizeof *clip);
    int ci = m ? clip_index(app, (Mask*)m) : -1;
    if (ci < 0) return false;
    const SceneImage* si = &app->scene.images[ci];
    snprintf(clip->path, sizeof clip->path, "%s", si->path);
    clip->kind = imagelib_video_kind(si);
    clip->user = si->user;
    return true;
}

static void job_async(App* app, Mask* m, int kind, int from, int to, bool resegment) {
    params_init();
    RotoClip clip;
    if (!make_clip(app, m, &clip)) return;
    note_clear();
    char err[256] = "";
    if (!roto_job_start(m, m->active_layer, kind == 2 ? ROTO_JOB_SEGMENT : ROTO_JOB_PROPAGATE, from, to, resegment, &clip,
                        &s_auto_params, err, sizeof err))
        app_set_status(app, "%s", err);
    s_follow = app->scene.frame_current;
}

static RotoJobInfo s_ji; // the job's progress this frame (job_poll: the panel's progress and Cancelar)
static int s_ji_done, s_ji_total; // where the running job was (a cancel says it: "Cancelado em N/M")
static char s_ji_stage[96];

static void job_poll(App* app) {
    RotoJobInfo ji;
    int moved = roto_job_poll(masks(app), &ji);
    s_ji = ji;
    if (ji.kind == ROTO_JOB_PRELOAD) return;
    if (ji.running) {
        s_ji_done = ji.done, s_ji_total = ji.total;
        snprintf(s_ji_stage, sizeof s_ji_stage, "%s", ji.stage);
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) roto_job_cancel();
        if (ji.kind == ROTO_JOB_PROPAGATE && ji.pass == 1 && moved > 0 && app->scene.frame_current == s_follow) {
            app_set_frame(app, ji.frame);
            s_follow = ji.frame;
        }
        double now = tl_time_seconds(); // the progress once a second (each status goes to the log)
        if (now - s_shown > 1.0 || s_shown_pass != ji.pass) {
            app_set_status(app, "%s · %s %d/%d · Esc: %s", TR("Rotoscopia automática"), ji.stage, ji.done, ji.total, TR("Cancelar"));
            s_shown = now, s_shown_pass = ji.pass;
        }
    }
    if (!ji.finished) return;
    s_follow = INT_MIN, s_shown_pass = -1;
    if (ji.cancelled) { // Esc or Cancelar: where it stopped, in the panel until the next action (what it made stays)
        if (ji.made > 0) undo_push(app, ji.kind == ROTO_JOB_SEGMENT ? N_("Rotoscopia automática") : N_("Propagar a máscara"));
        int d = ji.total > 0 ? ji.done : s_ji_done, t = ji.total > 0 ? ji.total : s_ji_total;
        const char* st = ji.stage[0] ? ji.stage : s_ji_stage;
        if (st[0]) note_set(3, true, NULL, TR("Cancelado em %d/%d (%s); o que já foi feito fica."), d, t, st);
        else note_set(3, true, NULL, TR("Cancelado em %d/%d; o que já foi feito fica."), d, t);
        app_set_status(app, "%s", s_note);
        return;
    }
    if (ji.made < 0) {
        if (ji.err[0]) app_set_status(app, "%s", ji.err);
        return;
    }
    undo_push(app, ji.kind == ROTO_JOB_SEGMENT ? N_("Rotoscopia automática") : N_("Propagar a máscara"));
    const RotoAutoReport* rep = &ji.report;
    char fine[160] = ""; // who did the fine matte
    if (rep->matting == ROTO_MATTING_VITMATTE) snprintf(fine, sizeof fine, " · %s %s", TR("recorte fino:"), rep->matte_device);
    else if (rep->matting == ROTO_MATTING_OWN) snprintf(fine, sizeof fine, " · %s", TR("recorte fino próprio"));
    if (rep->sam)
        app_set_status(app, TR("Máscaras automáticas (SAM 2, %s): %d quadro(s) em %.2f s%s"), rep->device, ji.made, ji.seconds, fine);
    else if (rep->note[0])
        app_set_status(app, TR("Máscaras automáticas (próprio: %s): %d quadro(s) em %.2f s%s"), rep->note, ji.made, ji.seconds, fine);
    else
        app_set_status(app, TR("Máscaras automáticas: %d quadro(s) em %.2f s%s"), ji.made, ji.seconds, fine);
}

static int auto_layer(Mask* m) {
    MaskLayer* l = active_layer(m);
    if (l && l->kind == MASK_LAYER_MATTE) return m->active_layer;
    for (int i = 0; i < m->layer_count; i++)
        if (m->layers[i].kind == MASK_LAYER_MATTE) {
            m->active_layer = i;
            return i;
        }
    return mask_add_layer(m, TR("Automática"), MASK_LAYER_MATTE); // the name in the interface's language (it showed "Automática" in English)
}

static void track_op(App* app, int dir, bool one) {
    Mask* m = active_mask(app);
    MaskLayer* l = active_layer(m);
    if (!l || l->kind != MASK_LAYER_SPLINES) {
        app_set_status(app, "%s", TR("Escolha uma camada de formas para rastrear."));
        return;
    }
    int f = app->scene.frame_current;
    int to = one ? f + dir : (dir > 0 ? m->frame_end : m->frame_start);
    if (to == f) return;
    start_job(app, 0, f, to, false);
}

static void auto_op(App* app, int dir) {
    Mask* m = active_mask(app);
    if (!m) return;
    int li = auto_layer(m);
    if (li < 0) return;
    int f = app->scene.frame_current;
    start_job(app, 1, f, dir > 0 ? m->frame_end : m->frame_start, false);
}

// --- The overlay image (the rasterized mask) -----------------------------------------------------------------------------

static const TlImage* overlay_image(App* app, RotoView* v, Mask* m, int idx) {
    OverlayImage* o = &s_ov[idx];
    int w = m->width > 0 ? m->width : 1, h = m->height > 0 ? m->height : 1;
    float s = 1280.0f / (float)(w > h ? w : h);
    if (s > 1.0f) s = 1.0f;
    int ow = (int)lrintf(w * s), oh = (int)lrintf(h * s);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    float frame = (float)app->scene.frame_current;
    uint64_t key = mask_hash(m, frame) ^ ((uint64_t)ow << 40) ^ ((uint64_t)oh << 20) ^ (uint64_t)v->overlay * 7919u;
    for (int li = 0; li < m->layer_count; li++) key = key * 31 + (uint64_t)(m->layers[li].color[0] * 255) + li;
    if (o->img.texels && o->key == key && o->img.width == ow && o->img.height == oh) return &o->img;
    float* val = malloc(sizeof(float) * (size_t)ow * oh);
    if (!val) return o->img.texels ? &o->img : NULL;
    if (!o->img.texels || o->img.width != ow || o->img.height != oh) {
        free(o->img.texels);
        o->img.texels = malloc(sizeof(uint32_t) * (size_t)ow * oh);
        o->img.width = ow, o->img.height = oh;
    }
    snprintf(o->img.path, sizeof o->img.path, "roto:overlay:%d", v->area);
    MaskRasterOptions ro;
    mask_raster_options_default(&ro, ow, oh, frame);
    // The tint: each visible layer in its own color (the last one over the others), its alpha the combined mask's
    // where layers overlap; one layer alone is just the combined mask in its color.
    float* tint = NULL;
    int visible = 0;
    for (int li = 0; li < m->layer_count; li++) visible += !m->layers[li].hide;
    if (v->overlay != RO_MATTE && visible > 1) {
        tint = calloc((size_t)ow * oh * 4, sizeof(float));
        float* lv = tint ? malloc(sizeof(float) * (size_t)ow * oh) : NULL;
        for (int li = m->layer_count - 1; lv && li >= 0; li--) { // bottom of the list first
            const MaskLayer* l = &m->layers[li];
            if (l->hide || !mask_rasterize_layer(m, li, frame, ow, oh, true, lv)) continue;
            for (size_t p = 0; p < (size_t)ow * oh; p++) {
                float a = lv[p];
                if (a <= 0) continue;
                float* t = &tint[p * 4];
                for (int c = 0; c < 3; c++) t[c] = t[c] * (1 - a) + l->color[c] * a;
                t[3] = t[3] + a * (1 - t[3]);
            }
        }
        free(lv);
    }
    if (o->img.texels && mask_rasterize(m, &ro, val)) {
        MaskLayer* al = active_layer(m);
        float c[3] = { 1.0f, 0.55f, 0.1f };
        if (al) memcpy(c, al->color, sizeof c);
        for (size_t p = 0; p < (size_t)ow * oh; p++) {
            float a = val[p];
            uint32_t t;
            if (v->overlay == RO_MATTE) {
                uint32_t g = (uint32_t)lrintf(a * 255.0f);
                t = g | (g << 8) | (g << 16) | 0xFF000000u;
            } else {
                const float* cc = c;
                if (tint && tint[p * 4 + 3] > 0) {
                    float* tp = &tint[p * 4];
                    for (int k = 0; k < 3; k++) tp[k] /= tp[3]; // the colors without the coverage
                    cc = tp;
                }
                uint32_t al8 = (uint32_t)lrintf(a * 110.0f);
                t = (uint32_t)(cc[0] * 255) | ((uint32_t)(cc[1] * 255) << 8) | ((uint32_t)(cc[2] * 255) << 16) | (al8 << 24);
            }
            o->img.texels[p] = t; // bottom row first, like the mask's raster
        }
        o->img.has_alpha = v->overlay != RO_MATTE;
        o->img.revision++;
        o->key = key;
    }
    free(tint);
    free(val);
    return o->img.texels ? &o->img : NULL;
}

static void draw_texture(App* app, ImDrawList* dl, const TlImage* im, float x0, float y0, float x1, float y1) {
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, im, NULL, NULL);
    if (!set) return;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(dl, ref, V2(x0, y0), V2(x1, y1), V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
}

// --- Drawing the shapes ----------------------------------------------------------------------------------------------------

static ImU32 col_f(const float* c, float a) {
    return COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), (int)(a * 255));
}

static void draw_layer(App* app, RotoView* v, ImDrawList* dl, Mask* m, int li, bool active) {
    MaskLayer* l = &m->layers[li];
    float frame = (float)app->scene.frame_current;
    float sc = ui_s();
    float h[9], hi[9];
    layer_h(l, frame, h, hi);
    ImU32 line = col_f(l->color, active ? 1.0f : 0.6f), fea = col_f(l->color, 0.45f);
    for (int s = 0; s < l->spline_count; s++) {
        MaskSpline* sp = &l->splines[s];
        float *xy, *fe;
        int n = mask_spline_flatten(m, l, sp, frame, 0.6f / v->zoom, &xy, &fe);
        if (n <= 0) continue;
        ImVec2_c* pts = malloc(sizeof *pts * (size_t)n);
        ImVec2_c* fpts = malloc(sizeof *fpts * (size_t)n);
        if (pts && fpts) {
            float area = 0;
            for (int i = 0; i < n; i++) {
                int k = (i + 1) % n;
                area += xy[i * 2] * xy[k * 2 + 1] - xy[k * 2] * xy[i * 2 + 1];
            }
            float orient = area >= 0 ? 1.0f : -1.0f;
            bool has_feather = false;
            for (int i = 0; i < n; i++) {
                pts[i] = V2(to_sx(v, xy[i * 2]), to_sy(v, xy[i * 2 + 1]));
                int ip = sp->cyclic ? (i - 1 + n) % n : (i > 0 ? i - 1 : i), in = sp->cyclic ? (i + 1) % n : (i < n - 1 ? i + 1 : i);
                float dx = xy[in * 2] - xy[ip * 2], dy = xy[in * 2 + 1] - xy[ip * 2 + 1], dl2 = sqrtf(dx * dx + dy * dy);
                float nx = dl2 > 1e-9f ? dy / dl2 * orient : 0, ny = dl2 > 1e-9f ? -dx / dl2 * orient : 0;
                fpts[i] = V2(to_sx(v, xy[i * 2] + nx * fe[i]), to_sy(v, xy[i * 2 + 1] + ny * fe[i]));
                if (fabsf(fe[i]) * v->zoom > 0.5f) has_feather = true;
            }
            int flags = sp->cyclic ? ImDrawFlags_Closed : 0;
            ImDrawList_AddPolyline(dl, pts, n, COL32(0, 0, 0, 140), 3.0f * sc, flags);
            ImDrawList_AddPolyline(dl, pts, n, line, 1.5f * sc, flags);
            if (has_feather) ImDrawList_AddPolyline(dl, fpts, n, fea, 1.0f * sc, flags);
        }
        free(pts), free(fpts), free(xy), free(fe);
        // points and handles
        int f = app->scene.frame_current;
        for (int i = 0; i < sp->point_count; i++) {
            MaskPoint* p = &sp->points[i];
            MaskPointValue pv;
            mask_point_eval(p, frame, &pv);
            float px, py;
            norm_to_px(m, h, pv.co, &px, &py);
            float x = to_sx(v, px), y = to_sy(v, py);
            bool sel = p->select & MASK_SEL_POINT;
            if (sel && sp->type == MASK_SPLINE_BEZIER) {
                const float* hs[2] = { pv.h1, pv.h2 };
                for (int k = 0; k < 2; k++) {
                    float hx, hy;
                    norm_to_px(m, h, hs[k], &hx, &hy);
                    float sx = to_sx(v, hx), sy = to_sy(v, hy);
                    ImDrawList_AddLine(dl, V2(x, y), V2(sx, sy), COL32(220, 220, 220, 200), 1.0f * sc);
                    ImDrawList_AddCircleFilled(dl, V2(sx, sy), 3.5f * sc, COL32(255, 255, 255, 230), 10);
                    ImDrawList_AddCircle(dl, V2(sx, sy), 3.5f * sc, COL32(0, 0, 0, 200), 10, 1.0f);
                }
            }
            float r = (sel ? 4.5f : 3.5f) * sc;
            ImU32 fill = sel ? COL32(255, 255, 255, 255) : (active ? line : COL32(40, 40, 40, 230));
            if (mask_point_has_key(p, f)) { // keyed here: a diamond in yellow
                ImVec2_c d[4] = { V2(x, y - r * 1.4f), V2(x + r * 1.4f, y), V2(x, y + r * 1.4f), V2(x - r * 1.4f, y) };
                ImDrawList_AddConvexPolyFilled(dl, d, 4, COL32(0, 0, 0, 220));
                ImVec2_c e[4] = { V2(x, y - r), V2(x + r, y), V2(x, y + r), V2(x - r, y) };
                ImDrawList_AddConvexPolyFilled(dl, e, 4, sel ? COL32(255, 230, 80, 255) : COL32(230, 190, 40, 255));
            } else {
                ImDrawList_AddRectFilled(dl, V2(x - r - 1, y - r - 1), V2(x + r + 1, y + r + 1), COL32(0, 0, 0, 220), 0, 0);
                ImDrawList_AddRectFilled(dl, V2(x - r, y - r), V2(x + r, y + r), fill, 0, 0);
            }
        }
    }
}

static void draw_seed(App* app, RotoView* v, ImDrawList* dl, Mask* m) {
    MaskLayer* l = active_layer(m);
    if (!l || l->kind != MASK_LAYER_MATTE) return;
    const MaskSeed* sd = mask_seed_get(l, app->scene.frame_current);
    if (!sd) return;
    float sc = ui_s(), W = (float)m->width, H = (float)m->height;
    if (sd->box[2] > sd->box[0]) {
        float x0 = to_sx(v, sd->box[0] * W), y0 = to_sy(v, sd->box[3] * H), x1 = to_sx(v, sd->box[2] * W),
              y1 = to_sy(v, sd->box[1] * H);
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x1, y1), COL32(0, 0, 0, 160), 0, 3.0f * sc, 0);
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x1, y1), COL32(120, 220, 255, 230), 0, 1.5f * sc, 0);
    }
    float L = W > H ? W : H;
    for (int k = 0; k < sd->count; k++) { // the pins: their circle (what they include or exclude) and the center
        float x = to_sx(v, sd->pts[k][0] * W), y = to_sy(v, sd->pts[k][1] * H);
        bool fg = sd->pts[k][2] > 0.5f;
        float r = mask_seed_radius(sd, k) * L * v->zoom;
        ImU32 col = fg ? COL32(80, 230, 90, 255) : COL32(240, 70, 60, 255);
        if (r > 7.0f * sc) {
            ImDrawList_AddCircleFilled(dl, V2(x, y), r, fg ? COL32(80, 230, 90, 40) : COL32(240, 70, 60, 40), 48);
            ImDrawList_AddCircle(dl, V2(x, y), r, COL32(0, 0, 0, 160), 48, 3.0f * sc);
            ImDrawList_AddCircle(dl, V2(x, y), r, col, 48, 1.5f * sc);
        }
        ImDrawList_AddCircleFilled(dl, V2(x, y), 6.0f * sc, COL32(0, 0, 0, 200), 16);
        ImDrawList_AddCircleFilled(dl, V2(x, y), 4.5f * sc, col, 16);
    }
}

// The pin of the active matte layer under the mouse at the frame (inside its circle, or within 8 px of its center),
// -1 none.
static int hit_pin(App* app, RotoView* v, Mask* m, float mx, float my) {
    MaskLayer* l = active_layer(m);
    if (!l || l->kind != MASK_LAYER_MATTE) return -1;
    const MaskSeed* sd = mask_seed_get(l, app->scene.frame_current);
    if (!sd) return -1;
    float W = (float)m->width, H = (float)m->height, L = W > H ? W : H, best = 1e30f;
    int hit = -1;
    for (int k = 0; k < sd->count; k++) {
        float x = to_sx(v, sd->pts[k][0] * W), y = to_sy(v, sd->pts[k][1] * H);
        float d = hypotf(mx - x, my - y), r = fmaxf(mask_seed_radius(sd, k) * L * v->zoom, 8.0f * ui_s());
        if (d <= r && d < best) best = d, hit = k;
    }
    return hit;
}

// Changes the pins of the frame's seed: op 0 moves pin k to (nx, ny), 1 removes it, 2 sets its radius to r. The frame
// runs again unless `rerun` is false.
static void pin_edit(App* app, Mask* m, int k, int op, float nx, float ny, float r, bool rerun) {
    MaskLayer* l = active_layer(m);
    if (!l || l->kind != MASK_LAYER_MATTE) return;
    int f = app->scene.frame_current;
    const MaskSeed* old = mask_seed_get(l, f);
    if (!old || k < 0 || k >= old->count) return;
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = f;
    memcpy(sd.box, old->box, sizeof sd.box);
    sd.pts = malloc(sizeof *sd.pts * (size_t)old->count);
    sd.radius = malloc(sizeof *sd.radius * (size_t)old->count);
    if (!sd.pts || !sd.radius) {
        free(sd.pts), free(sd.radius);
        return;
    }
    for (int i = 0; i < old->count; i++) {
        if (op == 1 && i == k) continue;
        memcpy(sd.pts[sd.count], old->pts[i], sizeof sd.pts[0]);
        sd.radius[sd.count] = mask_seed_radius(old, i);
        if (i == k && op == 0) sd.pts[sd.count][0] = nx, sd.pts[sd.count][1] = ny;
        if (i == k && op == 2) sd.radius[sd.count] = r;
        sd.count++;
    }
    bool empty = sd.count == 0 && !(sd.box[2] > sd.box[0]);
    mask_seed_set(l, &sd);
    mask_seed_free(&sd);
    mask_touch(m);
    if (rerun && !empty) start_job(app, 2, f, f, true);
    else if (empty) undo_push(app, N_("Remover pin"));
}

// --- Input ----------------------------------------------------------------------------------------------------------------

static void begin_point_drag(App* app, Mask* m, int kind, float mx, float my) {
    float cx, cy;
    if (!gather_selection(m, (float)app->scene.frame_current, &cx, &cy)) return;
    s_drag.kind = kind;
    s_drag.mx0 = mx, s_drag.my0 = my;
    s_drag.px0 = cx, s_drag.py0 = cy;
    s_drag.moved = false;
}

static void seed_click(App* app, Mask* m, float nx, float ny, bool fg) {
    int li = auto_layer(m);
    if (li < 0) return;
    MaskLayer* l = &m->layers[li];
    int f = app->scene.frame_current;
    const MaskSeed* old = mask_seed_get(l, f);
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = f;
    sd.box[0] = 1, sd.box[2] = 0;
    if (old) memcpy(sd.box, old->box, sizeof sd.box);
    int n = old ? old->count : 0;
    sd.pts = malloc(sizeof *sd.pts * (size_t)(n + 1));
    sd.radius = malloc(sizeof *sd.radius * (size_t)(n + 1));
    if (!sd.pts || !sd.radius) {
        free(sd.pts), free(sd.radius);
        return;
    }
    if (n) memcpy(sd.pts, old->pts, sizeof *sd.pts * (size_t)n);
    for (int i = 0; i < n; i++) sd.radius[i] = mask_seed_radius(old, i);
    sd.pts[n][0] = nx, sd.pts[n][1] = ny, sd.pts[n][2] = fg ? 1.0f : 0.0f;
    sd.radius[n] = s_pin_radius;
    sd.count = n + 1;
    mask_seed_set(l, &sd);
    mask_seed_free(&sd);
    start_job(app, 2, f, f, true);
}

static void seed_box(App* app, Mask* m, float x0, float y0, float x1, float y1) {
    int li = auto_layer(m);
    if (li < 0) return;
    MaskLayer* l = &m->layers[li];
    int f = app->scene.frame_current;
    const MaskSeed* old = mask_seed_get(l, f);
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = f;
    sd.box[0] = fminf(x0, x1), sd.box[1] = fminf(y0, y1), sd.box[2] = fmaxf(x0, x1), sd.box[3] = fmaxf(y0, y1);
    // a new box replaces the old box only: the frame's pins stay (Limpar os pins starts over)
    int n = old ? old->count : 0;
    if (n) {
        sd.pts = malloc(sizeof *sd.pts * (size_t)n);
        sd.radius = malloc(sizeof *sd.radius * (size_t)n);
        if (sd.pts && sd.radius) {
            memcpy(sd.pts, old->pts, sizeof *sd.pts * (size_t)n);
            for (int i = 0; i < n; i++) sd.radius[i] = mask_seed_radius(old, i);
            sd.count = n;
        }
    }
    mask_seed_set(l, &sd);
    mask_seed_free(&sd);
    start_job(app, 2, f, f, true);
}

static void canvas_input(App* app, RotoView* v, Mask* m, bool hovered) {
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    int frame = app->scene.frame_current;
    float fr = (float)frame;
    MaskLayer* al = active_layer(m);
    // a drag / modal in progress (also with the mouse outside)
    if (s_drag.kind != DK_NONE && s_drag.area == v->area) {
        float dx = (mx - s_drag.mx0) / v->zoom, dy = -(my - s_drag.my0) / v->zoom;
        if (fabsf(mx - s_drag.mx0) + fabsf(my - s_drag.my0) > 3.0f) s_drag.moved = true;
        bool release = s_drag.kind == DK_MODAL ? (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false))
                                               : !igIsMouseDown_Nil(ImGuiMouseButton_Left);
        bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
        if (s_drag.kind == DK_POINTS || (s_drag.kind == DK_MODAL && s_drag.modal == 'G')) {
            if (s_drag.moved || s_drag.kind == DK_MODAL) apply_transform(m, fr, 1, 0, 0, 1, dx, dy, s_drag.px0, s_drag.py0, 1, false);
        } else if (s_drag.kind == DK_MODAL && (s_drag.modal == 'R' || s_drag.modal == 'S' || s_drag.modal == 'F')) {
            float cx = to_sx(v, s_drag.px0), cy = to_sy(v, s_drag.py0);
            float a0 = atan2f(s_drag.my0 - cy, s_drag.mx0 - cx), a1 = atan2f(my - cy, mx - cx);
            float d0 = hypotf(s_drag.mx0 - cx, s_drag.my0 - cy), d1 = hypotf(mx - cx, my - cy);
            if (s_drag.modal == 'R') {
                float ang = -(a1 - a0); // screen y down
                float c = cosf(ang), s = sinf(ang);
                apply_transform(m, fr, c, -s, s, c, 0, 0, s_drag.px0, s_drag.py0, 1, false);
            } else {
                float k = d0 > 1 ? d1 / d0 : 1;
                if (s_drag.modal == 'S') apply_transform(m, fr, k, 0, 0, k, 0, 0, s_drag.px0, s_drag.py0, 1, false);
                else apply_transform(m, fr, 1, 0, 0, 1, 0, 0, 0, 0, k, true);
            }
        } else if (s_drag.kind == DK_HANDLE && s_drag.nsel == 1) {
            SelRef* r = &s_drag.sel[0];
            MaskLayer* l = &m->layers[r->layer];
            MaskPoint* p = &l->splines[r->spline].points[r->point];
            float h[9], hi[9];
            layer_h(l, fr, h, hi);
            MaskPointValue nv = r->orig;
            float* hs = s_drag.handle == 1 ? nv.h1 : nv.h2;
            float* ot = s_drag.handle == 1 ? nv.h2 : nv.h1;
            px_to_norm(m, hi, to_px(v, mx), to_py(v, my), hs);
            if (p->handle == MASK_HANDLE_AUTO || p->handle == MASK_HANDLE_VECTOR) p->handle = MASK_HANDLE_ALIGNED;
            if (p->handle == MASK_HANDLE_ALIGNED) { // the other handle stays opposite, its length kept
                float ox = r->orig.co[0], oy = r->orig.co[1];
                float* o2 = s_drag.handle == 1 ? r->orig.h2 : r->orig.h1;
                float len = hypotf(o2[0] - ox, o2[1] - oy), ddx = hs[0] - ox, ddy = hs[1] - oy, dl2 = hypotf(ddx, ddy);
                if (dl2 > 1e-9f) ot[0] = ox - ddx / dl2 * len, ot[1] = oy - ddy / dl2 * len;
            }
            mask_point_set(p, frame, &nv);
            mask_touch(m);
        } else if (s_drag.kind == DK_FEATHER && s_drag.nsel >= 1) {
            // the feather of the dragged point: the distance along its outward normal
            SelRef* r = &s_drag.sel[0];
            MaskLayer* l = &m->layers[r->layer];
            MaskSpline* sp = &l->splines[r->spline];
            float h[9], hi[9];
            layer_h(l, fr, h, hi);
            int n;
            MaskPointValue* pv = mask_spline_eval(m, l, sp, fr, &n);
            if (pv && n >= 2) {
                int i = r->point, ip = sp->cyclic ? (i - 1 + n) % n : (i > 0 ? i - 1 : i), in = sp->cyclic ? (i + 1) % n : (i < n - 1 ? i + 1 : i);
                float area = 0;
                for (int k = 0; k < n; k++) {
                    int q = (k + 1) % n;
                    area += pv[k].co[0] * pv[q].co[1] - pv[q].co[0] * pv[k].co[1];
                }
                float tx = pv[in].co[0] - pv[ip].co[0], ty = pv[in].co[1] - pv[ip].co[1], tl = hypotf(tx, ty);
                float o = area >= 0 ? 1.0f : -1.0f;
                float nx = tl > 1e-9f ? ty / tl * o : 0, ny = tl > 1e-9f ? -tx / tl * o : 1;
                float dist = (to_px(v, mx) - pv[i].co[0]) * nx + (to_py(v, my) - pv[i].co[1]) * ny;
                MaskPointValue nv = r->orig;
                nv.feather = dist / mask_feather_scale(m);
                for (int k = 0; k < s_drag.nsel; k++) { // the other selected points get the same feather
                    SelRef* q = &s_drag.sel[k];
                    MaskPointValue qv = q->orig;
                    qv.feather = nv.feather;
                    mask_point_set(&m->layers[q->layer].splines[q->spline].points[q->point], frame, &qv);
                }
                mask_touch(m);
            }
            free(pv);
        }
        if (cancel && s_drag.kind != DK_BOX && s_drag.kind != DK_SEED_BOX && s_drag.kind != DK_PIN) {
            restore_selection(m, fr);
            s_drag.kind = DK_NONE;
            drag_free();
            return;
        }
        if (release || cancel) {
            if (s_drag.kind == DK_BOX && !cancel) {
                float x0 = fminf(s_drag.mx0, mx), x1 = fmaxf(s_drag.mx0, mx), y0 = fminf(s_drag.my0, my), y1 = fmaxf(s_drag.my0, my);
                if (!s_drag.box_add && !s_drag.box_sub) select_all(m, 0);
                for (int li = 0; li < m->layer_count; li++) {
                    MaskLayer* l = &m->layers[li];
                    if (l->hide || l->locked) continue;
                    float h[9], hi[9];
                    layer_h(l, fr, h, hi);
                    for (int s = 0; s < l->spline_count; s++)
                        for (int i = 0; i < l->splines[s].point_count; i++) {
                            MaskPoint* p = &l->splines[s].points[i];
                            MaskPointValue pv;
                            mask_point_eval(p, fr, &pv);
                            float px, py;
                            norm_to_px(m, h, pv.co, &px, &py);
                            float sx = to_sx(v, px), sy = to_sy(v, py);
                            if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1)
                                p->select = s_drag.box_sub ? 0 : MASK_SEL_POINT;
                        }
                }
            } else if (s_drag.kind == DK_PIN && !cancel) {
                if (s_drag.moved)
                    pin_edit(app, m, s_drag.handle, 0, to_px(v, mx) / (float)m->width, to_py(v, my) / (float)m->height, 0, true);
            } else if (s_drag.kind == DK_SEED_BOX && !cancel) {
                if (s_drag.moved) {
                    float ax = to_px(v, s_drag.mx0) / (float)m->width, ay = to_py(v, s_drag.my0) / (float)m->height;
                    float bx = to_px(v, mx) / (float)m->width, by = to_py(v, my) / (float)m->height;
                    seed_box(app, m, ax, ay, bx, by);
                } else {
                    seed_click(app, m, to_px(v, mx) / (float)m->width, to_py(v, my) / (float)m->height,
                               (io->KeyCtrl || io->KeyAlt) == s_pin_exclude);
                }
            } else if (s_drag.moved || s_drag.kind == DK_MODAL) {
                static const char* const labels[] = { N_("Mover pontos da máscara"), N_("Mover alça"), N_("Pluma"),
                                                      N_("Transformar a máscara") };
                int li = s_drag.kind == DK_POINTS ? 0 : s_drag.kind == DK_HANDLE ? 1 : s_drag.kind == DK_FEATHER ? 2 : 3;
                undo_push(app, labels[li]);
            }
            s_drag.kind = DK_NONE;
            drag_free();
        }
        return;
    }
    if (!hovered) return;
    // drawing a shape
    bool lclick = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    if (s_draw.active && s_draw.mask == masks(app)->active) {
        MaskLayer* l = s_draw.layer < m->layer_count ? &m->layers[s_draw.layer] : NULL;
        MaskSpline* sp = l && s_draw.spline < l->spline_count ? &l->splines[s_draw.spline] : NULL;
        if (!sp) {
            s_draw.active = false;
        } else {
            float h[9], hi[9];
            layer_h(l, fr, h, hi);
            if (s_draw.dragging && igIsMouseDown_Nil(ImGuiMouseButton_Left) && sp->point_count && sp->type == MASK_SPLINE_BEZIER) {
                MaskPoint* p = &sp->points[sp->point_count - 1];
                MaskPointValue pv;
                mask_point_eval(p, fr, &pv);
                float hn[2];
                px_to_norm(m, hi, to_px(v, mx), to_py(v, my), hn);
                if (hypotf(hn[0] - pv.co[0], hn[1] - pv.co[1]) * (float)m->width * v->zoom > 3.0f) {
                    pv.h2[0] = hn[0], pv.h2[1] = hn[1];
                    pv.h1[0] = 2 * pv.co[0] - hn[0], pv.h1[1] = 2 * pv.co[1] - hn[1];
                    p->handle = MASK_HANDLE_ALIGNED;
                    mask_point_set(p, frame, &pv);
                    mask_touch(m);
                }
            }
            if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) s_draw.dragging = false;
            bool end_open = igIsKeyPressed_Bool(ImGuiKey_Enter, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false);
            bool cancel = igIsKeyPressed_Bool(ImGuiKey_Escape, false);
            if (lclick) {
                // the first point closes the shape
                if (sp->point_count >= 3) {
                    MaskPointValue p0;
                    mask_point_eval(&sp->points[0], fr, &p0);
                    float px, py;
                    norm_to_px(m, h, p0.co, &px, &py);
                    if (hypotf(to_sx(v, px) - mx, to_sy(v, py) - my) < 9.0f * ui_s()) {
                        sp->cyclic = true;
                        recalc_handles(m);
                        mask_touch(m);
                        s_draw.active = false;
                        undo_push(app, N_("Desenhar forma"));
                        return;
                    }
                }
                MaskPointValue nv;
                memset(&nv, 0, sizeof nv);
                px_to_norm(m, hi, to_px(v, mx), to_py(v, my), nv.co);
                memcpy(nv.h1, nv.co, sizeof nv.co), memcpy(nv.h2, nv.co, sizeof nv.co);
                select_all(m, 0);
                int at = mask_spline_add_point(sp, -1, &nv, MASK_HANDLE_AUTO);
                if (at >= 0) {
                    sp->points[at].select = MASK_SEL_POINT;
                    if (sp->points[at].key_count) mask_point_set(&sp->points[at], frame, &nv);
                }
                recalc_handles(m);
                mask_touch(m);
                s_draw.dragging = true;
            } else if (end_open || cancel) {
                if (cancel && sp->point_count < 2) mask_layer_remove_spline(l, s_draw.spline);
                s_draw.active = false;
                if (!cancel || sp->point_count >= 2) undo_push(app, N_("Desenhar forma"));
                mask_touch(m);
            }
            return;
        }
    }
    // the pins' right click: on a pin removes it, elsewhere a pin that excludes (the background)
    if (s_tool == RT_AUTO && !lclick && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        int pin = hit_pin(app, v, m, mx, my);
        if (pin >= 0) pin_edit(app, m, pin, 1, 0, 0, 0, true);
        else seed_click(app, m, to_px(v, mx) / (float)m->width, to_py(v, my) / (float)m->height, false);
        return;
    }
    if (!lclick) return;
    Hit hit;
    bool on_point = s_tool != RT_AUTO && hit_point(v, m, fr, mx, my, &hit);
    if (s_tool == RT_AUTO) {
        int pin = hit_pin(app, v, m, mx, my);
        if (pin >= 0 && igGetIO_Nil()->KeyShift) { // Shift+click on a pin: removes it
            pin_edit(app, m, pin, 1, 0, 0, 0, true);
            return;
        }
        if (pin >= 0) { // drag a pin: moves it
            s_drag.kind = DK_PIN, s_drag.area = v->area, s_drag.mx0 = mx, s_drag.my0 = my, s_drag.moved = false;
            s_drag.handle = pin;
            return;
        }
        s_drag.kind = DK_SEED_BOX, s_drag.area = v->area, s_drag.mx0 = mx, s_drag.my0 = my, s_drag.moved = false;
        return;
    }
    if (s_tool == RT_BEZIER || s_tool == RT_BSPLINE) {
        if (!al || al->kind != MASK_LAYER_SPLINES || al->locked) {
            int li = mask_add_layer(m, "MaskLayer", MASK_LAYER_SPLINES);
            if (li < 0) return;
            al = &m->layers[li];
        }
        int si = mask_layer_add_spline(al, s_tool == RT_BEZIER ? MASK_SPLINE_BEZIER : MASK_SPLINE_BSPLINE);
        if (si < 0) return;
        s_draw.active = true, s_draw.mask = masks(app)->active, s_draw.layer = m->active_layer, s_draw.spline = si;
        s_draw.dragging = false;
        // the first point right away (the same click)
        float h[9], hi[9];
        layer_h(al, fr, h, hi);
        MaskPointValue nv;
        memset(&nv, 0, sizeof nv);
        px_to_norm(m, hi, to_px(v, mx), to_py(v, my), nv.co);
        memcpy(nv.h1, nv.co, sizeof nv.co), memcpy(nv.h2, nv.co, sizeof nv.co);
        select_all(m, 0);
        int at = mask_spline_add_point(&al->splines[si], -1, &nv, MASK_HANDLE_AUTO);
        if (at >= 0) al->splines[si].points[at].select = MASK_SEL_POINT;
        s_draw.dragging = true;
        mask_touch(m);
        return;
    }
    if (io->KeyCtrl && s_tool == RT_SELECT) { // add a point: on a shape (inserted) or at the active shape's end
        int li, si, seg;
        float t;
        if (hit_curve(v, m, fr, mx, my, &li, &si, &seg, &t)) {
            insert_point(m, li, si, seg, t, frame);
            m->active_layer = li;
            undo_push(app, N_("Inserir ponto"));
            begin_point_drag(app, m, DK_POINTS, mx, my);
            s_drag.area = v->area;
            return;
        }
        if (al && al->kind == MASK_LAYER_SPLINES && al->active_spline >= 0 && al->active_spline < al->spline_count &&
            !al->splines[al->active_spline].cyclic) {
            MaskSpline* sp = &al->splines[al->active_spline];
            float h[9], hi[9];
            layer_h(al, fr, h, hi);
            MaskPointValue nv;
            memset(&nv, 0, sizeof nv);
            px_to_norm(m, hi, to_px(v, mx), to_py(v, my), nv.co);
            memcpy(nv.h1, nv.co, sizeof nv.co), memcpy(nv.h2, nv.co, sizeof nv.co);
            select_all(m, 0);
            int at = mask_spline_add_point(sp, -1, &nv, MASK_HANDLE_AUTO);
            if (at >= 0) {
                sp->points[at].select = MASK_SEL_POINT;
                if (sp->points[at].key_count) mask_point_set(&sp->points[at], frame, &nv);
            }
            recalc_handles(m);
            mask_touch(m);
            undo_push(app, N_("Adicionar ponto"));
            return;
        }
    }
    if (on_point) {
        MaskPoint* p = &m->layers[hit.layer].splines[hit.spline].points[hit.point];
        m->active_layer = hit.layer;
        m->layers[hit.layer].active_spline = hit.spline;
        if (hit.handle > 0) { // a handle of a selected point
            drag_free();
            s_drag.sel = malloc(sizeof *s_drag.sel);
            if (!s_drag.sel) return;
            s_drag.nsel = 1;
            s_drag.sel[0].layer = hit.layer, s_drag.sel[0].spline = hit.spline, s_drag.sel[0].point = hit.point;
            mask_point_eval(p, fr, &s_drag.sel[0].orig);
            s_drag.kind = DK_HANDLE, s_drag.handle = hit.handle, s_drag.area = v->area;
            s_drag.mx0 = mx, s_drag.my0 = my, s_drag.moved = false;
            return;
        }
        if (io->KeyShift && s_tool == RT_SELECT && !(p->select & MASK_SEL_POINT)) {
            p->select = MASK_SEL_POINT;
        } else if (io->KeyShift && s_tool == RT_SELECT) {
            // Shift on a selected point: Blender's feather slide
            begin_point_drag(app, m, DK_FEATHER, mx, my);
            s_drag.area = v->area;
            // the dragged point first
            for (int k = 0; k < s_drag.nsel; k++)
                if (s_drag.sel[k].layer == hit.layer && s_drag.sel[k].spline == hit.spline && s_drag.sel[k].point == hit.point) {
                    SelRef t = s_drag.sel[0];
                    s_drag.sel[0] = s_drag.sel[k];
                    s_drag.sel[k] = t;
                }
            return;
        } else if (!(p->select & MASK_SEL_POINT)) {
            select_all(m, 0);
            p->select = MASK_SEL_POINT;
        }
        begin_point_drag(app, m, s_tool == RT_FEATHER ? DK_FEATHER : DK_POINTS, mx, my);
        s_drag.area = v->area;
        if (s_drag.kind == DK_FEATHER)
            for (int k = 0; k < s_drag.nsel; k++)
                if (s_drag.sel[k].layer == hit.layer && s_drag.sel[k].spline == hit.spline && s_drag.sel[k].point == hit.point) {
                    SelRef t = s_drag.sel[0];
                    s_drag.sel[0] = s_drag.sel[k];
                    s_drag.sel[k] = t;
                }
        return;
    }
    // the empty canvas: a box
    s_drag.kind = DK_BOX, s_drag.area = v->area, s_drag.mx0 = mx, s_drag.my0 = my, s_drag.moved = false;
    s_drag.box_add = io->KeyShift, s_drag.box_sub = io->KeyCtrl;
}

static void start_modal(App* app, RotoView* v, Mask* m, int modal) {
    ImGuiIO* io = igGetIO_Nil();
    float cx, cy;
    if (!gather_selection(m, (float)app->scene.frame_current, &cx, &cy)) return;
    s_drag.kind = DK_MODAL, s_drag.modal = modal, s_drag.area = v->area;
    s_drag.mx0 = io->MousePos.x, s_drag.my0 = io->MousePos.y;
    s_drag.px0 = cx, s_drag.py0 = cy;
    s_drag.moved = true;
}

static void keys_input(App* app, RotoView* v, Mask* m) {
    ImGuiIO* io = igGetIO_Nil();
    if (io->WantTextInput || ui_menu_open() || app->keymap_capturing || s_drag.kind != DK_NONE) return;
    if (input_action(app, KM_ROTO_FRAME_ALL)) v->zoom = 0;
    if (input_action(app, KM_ROTO_SIDEBAR)) v->side.open = !v->side.open;
    if (input_action(app, KM_ROTO_OVERLAY)) v->overlay = (v->overlay + 1) % RO_COUNT;
    if (input_action(app, KM_ROTO_TOOL_SELECT)) s_tool = RT_SELECT;
    if (input_action(app, KM_ROTO_TOOL_BEZIER)) s_tool = RT_BEZIER;
    if (input_action(app, KM_ROTO_TOOL_BSPLINE)) s_tool = RT_BSPLINE;
    if (input_action(app, KM_ROTO_TOOL_FEATHER)) s_tool = RT_FEATHER;
    if (input_action(app, KM_ROTO_TOOL_AUTO)) s_tool = RT_AUTO;
    if (!m) return;
    if (input_action(app, KM_ROTO_SELECT_ALL)) select_all(m, 1);
    if (input_action(app, KM_ROTO_DESELECT_ALL)) select_all(m, 0);
    if (input_action(app, KM_ROTO_SELECT_INVERT)) select_all(m, 2);
    if (input_action(app, KM_ROTO_SELECT_LINKED)) { // the shapes with a selected point, whole
        for (int li = 0; li < m->layer_count; li++)
            for (int s = 0; s < m->layers[li].spline_count; s++) {
                MaskSpline* sp = &m->layers[li].splines[s];
                bool any = false;
                for (int i = 0; i < sp->point_count && !any; i++) any = sp->points[i].select & MASK_SEL_POINT;
                if (any)
                    for (int i = 0; i < sp->point_count; i++) sp->points[i].select = MASK_SEL_POINT;
            }
    }
    if (input_action(app, KM_ROTO_DELETE)) delete_selected(app, m);
    if (input_action(app, KM_ROTO_GRAB)) start_modal(app, v, m, 'G');
    if (input_action(app, KM_ROTO_ROTATE)) start_modal(app, v, m, 'R');
    if (input_action(app, KM_ROTO_SCALE)) start_modal(app, v, m, 'S');
    if (input_action(app, KM_ROTO_FEATHER_SCALE)) start_modal(app, v, m, 'F');
    if (input_action(app, KM_ROTO_KEY_SHAPE)) key_op(app, m, false, false);
    if (input_action(app, KM_ROTO_KEY_POINTS)) key_op(app, m, true, false);
    if (input_action(app, KM_ROTO_KEY_CLEAR)) key_op(app, m, count_selected(m) > 0, true);
    if (input_action(app, KM_ROTO_CYCLIC)) toggle_cyclic(app, m);
    if (input_action(app, KM_ROTO_HANDLE_TYPE)) igOpenPopup_Str("##roto_handle_type", 0);
    if (input_action(app, KM_ROTO_TRACK_FWD)) track_op(app, 1, false);
    if (input_action(app, KM_ROTO_TRACK_BACK)) track_op(app, -1, false);
    if (input_action(app, KM_ROTO_TRACK_STEP)) track_op(app, io->KeyShift ? -1 : 1, true);
    if (input_action(app, KM_ROTO_AUTO_FWD)) auto_op(app, 1);
    if (input_action(app, KM_ROTO_AUTO_BACK)) auto_op(app, -1);
    if (input_action(app, KM_ROTO_FRAME_SELECTED)) {
        float cx, cy;
        if (gather_selection(m, (float)app->scene.frame_current, &cx, &cy)) v->cx = cx, v->cy = cy;
        drag_free();
    }
}

// --- Header, side panel ----------------------------------------------------------------------------------------------------

static bool header_menu(const char* label, const char* popup) {
    ImVec2_c ts = igCalcTextSize(label, NULL, false, -1);
    float pad = 8 * ui_s();
    ImVec2_c pos = igGetCursorScreenPos();
    if (igSelectable_Bool(label, false, 0, V2(ts.x + pad, 0))) igOpenPopup_Str(popup, 0);
    igSameLine(0, 2 * ui_s());
    igSetNextWindowPos(V2(pos.x, pos.y + igGetFrameHeight()), ImGuiCond_Appearing, V2(0, 0));
    return igBeginPopup(popup, 0);
}

static const char* const k_blend_names[MASK_BLEND_COUNT] = {
    N_("Somar"), N_("Subtrair"), N_("Clarear"), N_("Escurecer"), N_("Multiplicar"), N_("Substituir"), N_("Diferença"),
    N_("Unir (somar)"), N_("Unir (subtrair)") };
static const int k_falloff_values[7] = { MASK_FALLOFF_SMOOTH, MASK_FALLOFF_SPHERE, MASK_FALLOFF_ROOT, MASK_FALLOFF_INVSQUARE,
                                         MASK_FALLOFF_SHARP, MASK_FALLOFF_LINEAR, MASK_FALLOFF_CONSTANT };
static const char* const k_falloff_names[7] = { N_("Suave"), N_("Esfera"), N_("Raiz"), N_("Quadrado inverso"), N_("Aguda"),
                                                N_("Linear"), N_("Constante") };

static void menu_mask(App* app, Mask* m) {
    if (ui_menu_item(ICON_ADD, TR("Nova máscara"), -1, false, true)) {
        MaskSet* s = scene_masks(&app->scene);
        if (s && mask_set_add(s, "Mask") >= 0) {
            Mask* nm = mask_set_active(s);
            nm->frame_start = app->scene.frame_start, nm->frame_end = app->scene.frame_end;
            if (m) snprintf(nm->clip, sizeof nm->clip, "%s", m->clip), nm->width = m->width, nm->height = m->height;
            undo_push(app, N_("Nova máscara"));
        }
    }
    if (ui_menu_item(ICON_ADD, TR("Nova camada de formas"), -1, false, m != NULL) && m) {
        mask_add_layer(m, "MaskLayer", MASK_LAYER_SPLINES);
        undo_push(app, N_("Nova camada"));
    }
    if (ui_menu_item(ICON_ROTO_AUTO, TR("Nova camada automática"), -1, false, m != NULL) && m) {
        mask_add_layer(m, TR("Automática"), MASK_LAYER_MATTE);
        undo_push(app, N_("Nova camada"));
    }
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir a máscara"), -1, false, m != NULL) && m) {
        mask_set_remove(masks(app), masks(app)->active);
        undo_push(app, N_("Excluir máscara"));
    }
}

static void menu_shape(App* app, Mask* m) {
    bool any = m && count_selected(m) > 0;
    if (ui_menu_item(ICON_ROTO_KEY, TR("Keyframe da forma"), KM_ROTO_KEY_SHAPE, false, m != NULL)) key_op(app, m, false, false);
    if (ui_menu_item(ICON_ROTO_KEY, TR("Keyframe dos pontos selecionados"), KM_ROTO_KEY_POINTS, false, any)) key_op(app, m, true, false);
    if (ui_menu_item(ICON_NONE, TR("Apagar o keyframe"), KM_ROTO_KEY_CLEAR, false, m != NULL)) key_op(app, m, any, true);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Fechar / abrir a forma"), KM_ROTO_CYCLIC, false, any)) toggle_cyclic(app, m);
    if (ui_begin_menu(ICON_NONE, TR("Tipo de alça"), any)) {
        static const char* const ht[4] = { N_("Livre"), N_("Automática"), N_("Vetor"), N_("Alinhada") };
        for (int t = 0; t < 4; t++)
            if (ui_menu_item(ICON_NONE, TR(ht[t]), -1, false, true)) set_handle_type(app, m, t);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_TRASH, TR("Excluir pontos"), KM_ROTO_DELETE, false, any)) delete_selected(app, m);
}

static void menu_track(App* app, Mask* m) {
    MaskLayer* l = active_layer(m);
    bool ok = l && l->kind == MASK_LAYER_SPLINES;
    if (ui_menu_item(ICON_ROTO_TRACK, TR("Rastrear para a frente"), KM_ROTO_TRACK_FWD, false, ok)) track_op(app, 1, false);
    if (ui_menu_item(ICON_ROTO_TRACK, TR("Rastrear para trás"), KM_ROTO_TRACK_BACK, false, ok)) track_op(app, -1, false);
    if (ui_menu_item(ICON_ROTO_TRACK, TR("Rastrear um quadro"), KM_ROTO_TRACK_STEP, false, ok)) track_op(app, 1, true);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Referência neste quadro"), -1, false, ok && l->track.count)) {
        roto_track_rebase(m, m->active_layer, app->scene.frame_current);
        undo_push(app, N_("Referência do rastreio"));
    }
    if (ui_menu_item(ICON_TRASH, TR("Apagar o rastreio"), -1, false, ok && l->track.count)) {
        mask_track_clear(&l->track);
        l->track.enabled = false;
        mask_touch(m);
        undo_push(app, N_("Apagar o rastreio"));
    }
}

static void menu_auto(App* app, Mask* m) {
    if (ui_menu_item(ICON_ROTO_AUTO, TR("Segmentar este quadro de novo"), -1, false, m != NULL) && m) {
        int li = auto_layer(m);
        if (li >= 0) start_job(app, 2, app->scene.frame_current, app->scene.frame_current, true);
    }
    if (ui_menu_item(ICON_ROTO_AUTO, TR("Propagar para a frente"), KM_ROTO_AUTO_FWD, false, m != NULL)) auto_op(app, 1);
    if (ui_menu_item(ICON_ROTO_AUTO, TR("Propagar para trás"), KM_ROTO_AUTO_BACK, false, m != NULL)) auto_op(app, -1);
    igSeparator();
    MaskLayer* l = active_layer(m);
    bool matte = l && l->kind == MASK_LAYER_MATTE && mask_matte_frames(l);
    if (ui_menu_item(ICON_ROTO, TR("Converter em forma animada"), -1, false, matte))
        start_job(app, 3, l->matte.first, l->matte.first + l->matte.count - 1, false);
    if (ui_menu_item(ICON_TRASH, TR("Apagar as máscaras automáticas"), -1, false, matte)) {
        MaskSeed* keep = NULL;
        (void)keep;
        for (int i = 0; i < l->matte.count; i++) {
            mask_matte_frame_release(l->matte.frames[i]);
            l->matte.frames[i] = NULL;
        }
        mask_touch(m);
        undo_push(app, N_("Apagar as máscaras automáticas"));
    }
}

// The export (roto_auto.h, roto_export_*): on threads of its own, the frames the mask and its clip both have; its progress
// to the status bar and the panel (Cancelar, Esc), at the end where it went and the frames that had no cut.
static void export_start(App* app) {
    Mask* m = active_mask(app);
    if (!m) return;
    note_clear();
    char path[MASK_PATH_LEN];
    if (s_export_path[0] == '/' && s_export_path[1] == '/') {
        char dir[TL_PATH_MAX];
        app_output_base_dir(app, dir, sizeof dir);
        snprintf(path, sizeof path, "%s/%s", dir, s_export_path + 2);
    } else {
        snprintf(path, sizeof path, "%s", s_export_path);
    }
    if (m->width <= 0 || m->height <= 0)
        m->width = app->scene.render.res_x, m->height = app->scene.render.res_y;
    RotoClip clip;
    bool have = make_clip(app, m, &clip);
    int first, last;
    char err[256] = "";
    if (!roto_export_range(m, have ? &clip : NULL, &first, &last)) {
        app_set_status(app, "%s", TR("Nada para exportar."));
        return;
    }
    RotoCutoutParams cp;
    roto_cutout_params_default(&cp);
    cp.screen = s_auto_params.key_screen, cp.despill = s_auto_params.key_despill;
    for (int k = 0; k < 3; k++) cp.screen_rgb[k] = s_auto_params.key_screen_rgb[k];
    if (!roto_export_start(m, have ? &clip : NULL, first, last, path, s_export_format, &cp, err, sizeof err))
        app_set_status(app, "%s", err);
}

static RotoExportInfo s_xi; // the export's progress this frame (export_poll)
static bool s_used;         // an export of the cut ended well (the guide's step 5)

static void export_poll(App* app) {
    RotoExportInfo xi;
    roto_export_poll(&xi);
    s_xi = xi;
    static double s_said;
    if (xi.running) {
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) roto_export_cancel();
        double now = tl_time_seconds();
        if (now - s_said > 1.0) {
            app_set_status(app, "%s %d/%d · Esc: %s", TR("Exportando o recorte"), xi.done, xi.total, TR("Cancelar"));
            s_said = now;
        }
        return;
    }
    if (!xi.finished) return;
    s_said = 0;
    char dir[1100];
    snprintf(dir, sizeof dir, "%s", xi.file);
    char* sl = strrchr(dir, '/');
    char* bs = strrchr(dir, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (sl) *sl = '\0';
    if (xi.written > 0 && !xi.cancelled) s_used = true;
    // the panel keeps the result until the next action (with Abrir a pasta); the status bar says it too
    if (xi.written < 0) note_set(5, true, NULL, "%s", xi.err);
    else if (xi.cancelled)
        note_set(5, true, dir, TR("Exportação cancelada: %d imagem(ns) ficaram em %s"), xi.written, dir);
    else if (xi.uncut > 0)
        note_set(5, true, dir, TR("Recorte exportado: %d imagem(ns) em %s (quadros %d a %d; %d sem recorte saíram vazios)"), xi.written,
                 dir, xi.first, xi.last, xi.uncut);
    else
        note_set(5, false, dir, TR("Recorte exportado: %d imagem(ns) em %s (quadros %d a %d)"), xi.written, dir, xi.first, xi.last);
    app_set_status(app, "%s", s_note);
}

// What the export will write: the frames of the mask and its clip, and how many have no cut yet (they come out empty).
static void export_range_note(App* app, Mask* m) {
    RotoClip clip;
    bool have = make_clip(app, m, &clip);
    int first, last;
    if (!roto_export_range(m, have ? &clip : NULL, &first, &last)) return;
    int uncut = roto_export_uncut(m, first, last), n = last - first + 1;
    igTextDisabled(TR("Exporta os quadros %d a %d (%d)"), first, last, n);
    if (uncut > 0) {
        char buf[256];
        snprintf(buf, sizeof buf, TR("%d de %d quadro(s) ainda sem recorte: eles saem vazios (propague antes)."), uncut, n);
        warn_text(buf);
    }
}

// The export's button, or while it runs its progress and Cancelar (the same height: the panel does not move).
static void export_button(App* app, const char* label) {
    const RotoExportInfo xi = s_xi; // export_poll's, this frame
    if (xi.running) {
        float sc = ui_s(), bw = igGetContentRegionAvail().x;
        char buf[64];
        snprintf(buf, sizeof buf, "%d/%d", xi.done, xi.total);
        igProgressBar(xi.total ? (float)xi.done / (float)xi.total : 0.0f, V2(bw * 0.62f, igGetFrameHeight()), buf);
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Cancelar"), ICON_CLOSE, -1)) roto_export_cancel();
        return;
    }
    if (ui_button(label, ICON_EXPORT, -1)) export_start(app);
    note_ui(5);
}

static void layer_list(App* app, Mask* m) {
    float sc = ui_s();
    for (int li = m->layer_count - 1; li >= 0; li--) { // the top layer first, like Blender's list
        MaskLayer* l = &m->layers[li];
        igPushID_Int(li);
        bool sel = li == m->active_layer;
        ImVec4_c c = { l->color[0], l->color[1], l->color[2], 1 };
        igColorButton("##c", c, ImGuiColorEditFlags_NoTooltip, V2(10 * sc, igGetFrameHeight()));
        igSameLine(0, 4 * sc);
        ui_icon(l->kind == MASK_LAYER_MATTE ? ICON_ROTO_AUTO : ICON_ROTO, g_theme.text);
        igSameLine(0, 4 * sc);
        float avail = igGetContentRegionAvail().x - 3 * (igGetFrameHeight() + 2 * sc);
        if (igSelectable_Bool(l->name, sel, 0, V2(avail, 0))) m->active_layer = li;
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##hide", l->hide ? ICON_EYE_CLOSED : ICON_EYE_OPEN, false, TR("Mostrar na vista"))) {
            l->hide = !l->hide;
            mask_touch(m);
            undo_push(app, N_("Mostrar camada"));
        }
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##render", l->hide_render ? ICON_RENDER_OFF : ICON_RENDER_ON, false,
                           TR("Mostrar no render (node Máscara)"))) {
            l->hide_render = !l->hide_render;
            mask_touch(m);
            undo_push(app, N_("Mostrar camada no render"));
        }
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##lock", l->locked ? ICON_LOCKED : ICON_UNLOCKED, false, TR("Travar"))) {
            l->locked = !l->locked;
            undo_push(app, N_("Travar camada"));
        }
        igPopID();
    }
    float bw = (igGetContentRegionAvail().x - 8 * sc) / 3.0f;
    if (ui_button(TR("Formas"), ICON_ADD, bw)) {
        mask_add_layer(m, "MaskLayer", MASK_LAYER_SPLINES);
        undo_push(app, N_("Nova camada"));
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Automática"), ICON_ADD, bw)) {
        mask_add_layer(m, TR("Automática"), MASK_LAYER_MATTE);
        undo_push(app, N_("Nova camada"));
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Excluir"), ICON_TRASH, bw) && m->active_layer >= 0) {
        mask_remove_layer(m, m->active_layer);
        undo_push(app, N_("Excluir camada"));
    }
    if (m->active_layer > 0 && ui_button(TR("Descer"), ICON_NONE, bw)) {
        mask_move_layer(m, m->active_layer, m->active_layer - 1);
        undo_push(app, N_("Mover camada"));
    }
    if (m->active_layer >= 0 && m->active_layer < m->layer_count - 1) {
        if (m->active_layer > 0) igSameLine(0, 4 * sc);
        if (ui_button(TR("Subir"), ICON_NONE, bw)) {
            mask_move_layer(m, m->active_layer, m->active_layer + 1);
            undo_push(app, N_("Mover camada"));
        }
    }
}

// --- The guided cut (the Recortar tab and the canvas' next step) -----------------------------------------------------------

// The mask got its clip: an automatic layer when it has none, the pins' tool, the Recortar tab.
// The automatic layer is the mask's own (an old one is picked again; shapes drawn by hand stay in their layers), so the
// first click already places a pin (it asked for "Usar a camada automática" when a shape layer was active).
static void clip_opened(RotoView* v, Mask* m) {
    auto_layer(m);
    s_tool = RT_AUTO;
    note_clear();
    if (v) v->side.open = true, v->side.tab = ROTO_TAB_CUT;
}

// Abrir vídeo: the file dialog, the clip into the scene's images and onto the active mask (made when there is none).
static void open_clip(App* app, RotoView* v) {
    Mask* cur = active_mask(app);
    int i = ui_image_open_dialog(app, cur ? cur->clip : "");
    if (i < 0) return;
    Mask* m = ensure_mask(app);
    if (!m) return;
    snprintf(m->clip, sizeof m->clip, "%s", app->scene.images[i].path);
    sync_clip_size(app, m);
    // the range follows the clip (a 243-frame video exported 250 frames, the scene's range)
    RotoClip clip;
    int first, last;
    Mask whole = *m;
    whole.frame_start = INT_MIN / 2, whole.frame_end = INT_MAX / 2;
    if (make_clip(app, m, &clip) && (clip.kind == VIDEO_MOVIE || clip.kind == VIDEO_SEQUENCE) &&
        roto_export_range(&whole, &clip, &first, &last) && last - first < 1000000)
        m->frame_start = first, m->frame_end = last;
    mask_touch(m);
    v->zoom = 0;
    clip_opened(v, m);
    undo_push(app, N_("Clipe da máscara"));
}

// The quality's models (cached a second): SAM 2 there, the fine edge's ViTMatte missing for the quality chosen.
static bool s_q_sam, s_q_mat_s, s_q_mat_b;
static char s_q_sam_why[512];
static void quality_files(void) {
#ifndef __ANDROID__
    static double s_t = -10;
    double now = tl_time_seconds();
    if (now - s_t <= 1.0) return;
    s_q_sam = roto_sam_loaded() || roto_sam_available(s_q_sam_why, sizeof s_q_sam_why);
    const MocapModelInfo* ms = mocap_model_find("matte-vitmatte-s");
    const MocapModelInfo* mb = mocap_model_find("matte-vitmatte-b");
    s_q_mat_s = roto_matte_available(false, NULL, 0) && ms && mocap_model_installed(ms);
    s_q_mat_b = roto_matte_available(true, NULL, 0) && mb && mocap_model_installed(mb);
    s_t = now;
#endif
}

// The quality chosen can run as it says (Rápida always; Boa / Máxima with their ViTMatte; the phone: its own path).
static bool quality_ready(void) {
#ifdef __ANDROID__
    return true;
#else
    quality_files();
    bool fine = s_auto_params.matting != ROTO_MATTING_EDGE && s_auto_params.matting != ROTO_MATTING_OWN;
    return !fine || (s_auto_params.key_hq ? s_q_mat_b : s_q_mat_s);
#endif
}


// The guide's state of the active mask (roto_guide); false when the active layer is a shape layer (the shapes' own work).
static bool guide_of(Mask* m, RotoGuide* g) {
    MaskLayer* l = m ? active_layer(m) : NULL;
    if (l && l->kind != MASK_LAYER_MATTE) return false;
    roto_guide(m && m->clip[0], l ? l->matte.seed_count : 0, l ? mask_matte_frames(l) : 0, quality_ready(), s_used, g);
    return true;
}

// The canvas' line: the next step, numbered as the Recortar tab's five.
static void draw_next_step(ImDrawList* dl, Mask* m) {
    RotoGuide g;
    if (!guide_of(m, &g)) return;
    const char* msg;
    switch (g.next) {
    case 1: msg = TR("abra o vídeo (Recortar > Abrir vídeo)."); break;
    case 2:
        msg = s_tool == RT_AUTO ? TR("clique no objeto para marcá-lo (botão direito marca o fundo; arrastar faz uma caixa).")
                                : TR("escolha a ferramenta Recortar com pins e clique no objeto.");
        break;
    case 3: msg = TR("confira o recorte e clique em Propagar >> para levá-lo aos outros quadros."); break;
    case 4: msg = TR("falta o modelo da qualidade escolhida: baixe-o em Recortar > Qualidade ou use a Rápida."); break;
    default: msg = TR("confira os quadros (corrija com pins e propague de novo dali); depois Exportar recorte ou Plano na câmera."); break;
    }
    char buf[512];
    snprintf(buf, sizeof buf, TR("Passo %d de %d: %s"), g.next, ROTO_GUIDE_STEPS, msg);
    float sc = ui_s(), pad = 6 * sc, wrap = fmaxf(s_w - 140 * sc, 120 * sc);
    ImVec2_c ts = igCalcTextSize(buf, NULL, false, wrap);
    float x = s_ox + (s_w - ts.x) * 0.5f, y = s_oy + 8 * sc;
    ImDrawList_AddRectFilled(dl, V2(x - pad, y - pad * 0.6f), V2(x + ts.x + pad, y + ts.y + pad * 0.6f), COL32(15, 15, 15, 215), 5 * sc, 0);
    ImDrawList_AddText_FontPtr(dl, NULL, 0.0f, V2(x, y), COL32(235, 235, 235, 255), buf, NULL, wrap, NULL);
}

// A step's title and, when done, a check mark drawn with lines (the interface's font has no U+2713: it showed a box).
static void step_title(int n, const char* title, bool done) {
    igSeparator();
    ImVec4 col = done ? V4(0.45f, 0.85f, 0.5f, 1.0f) : igGetStyle()->Colors[ImGuiCol_Text];
    igTextColored(col, "%d. %s", n, title);
    if (!done) return;
    float sc = ui_s(), s = igGetTextLineHeight();
    igSameLine(0, 6 * sc);
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 c = COL32(115, 217, 128, 255);
    ImDrawList_AddLine(dl, V2(p.x + s * 0.1f, p.y + s * 0.55f), V2(p.x + s * 0.4f, p.y + s * 0.85f), c, 2.0f * sc);
    ImDrawList_AddLine(dl, V2(p.x + s * 0.4f, p.y + s * 0.85f), V2(p.x + s * 0.95f, p.y + s * 0.2f), c, 2.0f * sc);
    igDummy(V2(s, s));
}

// The export's path, a folder button and the format (shared by Recortar and the Máscara tab's Exportar).
static void export_ui(App* app) {
    ui_prop_text(TR("Caminho"), s_export_path, sizeof s_export_path);
    igSetItemTooltip("%s", TR("Um arquivo por quadro do intervalo da máscara; # vira o número do quadro; // é a pasta do arquivo .tlend."));
    if (ui_button(TR("Escolher a pasta..."), ICON_AS_FOLDER, -1)) {
        char dir[TL_PATH_MAX];
        if (s_export_path[0] == '/' && s_export_path[1] == '/') {
            char base[TL_PATH_MAX];
            app_output_base_dir(app, base, sizeof base);
            snprintf(dir, sizeof dir, "%s/%s", base, s_export_path + 2);
        } else {
            snprintf(dir, sizeof dir, "%s", s_export_path);
        }
        const char* name = s_export_path;
        for (const char* p = s_export_path; *p; p++)
            if (*p == '/' || *p == '\\') name = p + 1;
        char keep[MASK_PATH_LEN];
        snprintf(keep, sizeof keep, "%s", name[0] ? name : "recorte_####");
        if (platform_folder_dialog(app->window, TR("A pasta do recorte"), dir, sizeof dir) && dir[0]) {
            size_t dl = strlen(dir);
            bool sep = dir[dl - 1] == '/' || dir[dl - 1] == '\\';
            snprintf(s_export_path, sizeof s_export_path, "%s%s%s", dir, sep ? "" : "/", keep);
        }
    }
    const char* const fm[5] = { TR("Só o alfa: PNG 8 bits"), TR("Só o alfa: PNG 16 bits"), TR("Só o alfa: OpenEXR (float)"),
                                TR("Recorte RGBA: PNG 16 bits"), TR("Recorte RGBA: OpenEXR (pré-multiplicado)") };
    ui_prop_combo(TR("Formato"), &s_export_format, fm, 5);
}

// Who does the quality's work and what is missing (with the button that gets it): SAM 2 segments and follows the
// object, ViTMatte does the fine edge at Boa (S) and Máxima (B).
static void quality_models_ui(void) {
#ifdef __ANDROID__
    igPushStyleColor_Vec4(ImGuiCol_Text, igGetStyle()->Colors[ImGuiCol_TextDisabled]);
    igTextWrapped("%s", TR("No celular o recorte usa o caminho próprio (sem SAM 2 e sem ViTMatte)."));
    igPopStyleColor(1);
#else
    quality_files(); // the files once a second
    bool s_sam = s_q_sam, s_mat_s = s_q_mat_s, s_mat_b = s_q_mat_b;
    const char* s_sam_why = s_q_sam_why;
    if (!s_sam) {
        warn_text(TR("Sem o SAM 2: o recorte usa o caminho próprio, mais lento e menos preciso."));
        igPushStyleColor_Vec4(ImGuiCol_Text, igGetStyle()->Colors[ImGuiCol_TextDisabled]);
        igTextWrapped("%s", s_sam_why);
        igPopStyleColor(1);
    }
    bool fine = s_auto_params.matting != ROTO_MATTING_EDGE && s_auto_params.matting != ROTO_MATTING_OWN;
    bool hq = s_auto_params.key_hq;
    bool missing = fine && (hq ? !s_mat_b : !s_mat_s);
    if (!missing) return;
    const MocapModelsJob* job = mocap_models_job();
    if (tl_atomic_load((volatile int32_t*)&job->running) != 0) {
        igTextDisabled("%s", TR("Baixando o modelo da borda..."));
        igProgressBar(job->total ? (float)((double)job->done / (double)job->total) : 0.0f, V2(-1, 0), NULL);
        return;
    }
    int set = hq ? MOCAP_SET_KEY_HQ : MOCAP_SET_KEY;
    bool can = mocap_model_count() > 0 && mocap_model_set(set, (const MocapModelInfo*[1]){ 0 }, 1) > 0;
    if (hq && s_mat_s)
        warn_text(TR("Máxima usa o ViTMatte-B (370 MB), que falta: por enquanto o recorte usa o ViTMatte-S."));
    else
        warn_text(hq ? TR("Falta o ViTMatte-B (370 MB) para o cabelo e as bordas: sem ele o recorte usa a borda própria, pior no cabelo.")
                                     : TR("Falta o ViTMatte (100 MB) para o cabelo e as bordas: sem ele o recorte usa a borda própria, pior no cabelo."));
    float bw = (igGetContentRegionAvail().x - 4 * ui_s()) / 2;
    if (can) {
        if (ui_button(TR("Baixar"), ICON_IMPORT, bw)) mocap_models_start(set);
        igSetItemTooltip("%s", TR("Só da fonte oficial, conferido pelo SHA-256 (também em Preferências > IA > Modelos do recorte)"));
        igSameLine(0, 4 * ui_s());
    }
    if (ui_button(TR("Usar a Rápida"), ICON_NONE, -1)) {
        s_quality = RQ_FAST;
        quality_apply(s_quality, &s_auto_params);
    }
    if (job->error[0]) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(0.95f, 0.45f, 0.4f, 1.0f));
        igTextWrapped("%s", job->error);
        igPopStyleColor(1);
    }
#endif
}

static void cut_advanced(App* app, Mask* m, MaskLayer* l);

// The Recortar tab: the five steps of the cut, top to bottom, each marked done when it is.
static void cut_tab(App* app, RotoView* v, Mask* m) {
    float sc = ui_s();
    MaskLayer* l = m ? active_layer(m) : NULL;
    bool matte = l && l->kind == MASK_LAYER_MATTE;
    RotoGuide g;
    roto_guide(m && m->clip[0], matte ? l->matte.seed_count : 0, matte ? mask_matte_frames(l) : 0, quality_ready(), s_used, &g);
    int frames = matte ? mask_matte_frames(l) : 0;
    // 1. the clip
    step_title(1, TR("Vídeo"), g.done[1]);
    if (m && m->clip[0]) {
        const char* name = m->clip;
        for (const char* p = m->clip; *p; p++)
            if (*p == '/' || *p == '\\') name = p + 1;
        igTextWrapped("%s  (%d x %d)", name, m->width, m->height);
    }
    if (ui_button(m && m->clip[0] ? TR("Trocar o vídeo...") : TR("Abrir vídeo..."), ICON_FILE_OPEN, -1)) open_clip(app, v);
    igSetItemTooltip("%s", TR("Um vídeo, uma sequência de imagens ou uma imagem"));
    if (!m || !m->clip[0]) return;
    if (l && !matte) {
        igSeparator();
        igTextWrapped("%s", TR("A camada ativa é de formas (desenhadas à mão). Para recortar com pins:"));
        if (ui_button(TR("Usar a camada automática"), ICON_ROTO_AUTO, -1)) {
            auto_layer(m);
            s_tool = RT_AUTO;
        }
        return;
    }
    // 2. the pins
    const MaskSeed* sd = matte ? mask_seed_get(l, app->scene.frame_current) : NULL;
    step_title(2, TR("Marcar o objeto"), g.done[2]);
    if (s_tool != RT_AUTO && ui_button(TR("Recortar com pins"), ICON_ROTO_AUTO, -1)) s_tool = RT_AUTO;
    float bw = (igGetContentRegionAvail().x - 4 * sc) / 2;
    if (ui_button(TR("Objeto"), ICON_ADD, bw)) s_pin_exclude = false;
    if (!s_pin_exclude) ImDrawList_AddRect(igGetWindowDrawList(), igGetItemRectMin(), igGetItemRectMax(), COL32(80, 230, 90, 255), 3 * sc, 2 * sc, 0);
    igSetItemTooltip("%s", TR("O clique marca o objeto (verde)"));
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Fundo"), ICON_CLOSE, bw)) s_pin_exclude = true;
    if (s_pin_exclude) ImDrawList_AddRect(igGetWindowDrawList(), igGetItemRectMin(), igGetItemRectMax(), COL32(240, 70, 60, 255), 3 * sc, 2 * sc, 0);
    igSetItemTooltip("%s", TR("O clique marca o fundo (vermelho), o que não é o objeto"));
    float pr = s_pin_radius * 100.0f;
    if (ui_prop_float(TR("Tamanho do pin (%)"), &pr, 0.1f, 0.2f, 50.0f, "%.1f")) s_pin_radius = pr / 100.0f;
    igPushStyleColor_Vec4(ImGuiCol_Text, igGetStyle()->Colors[ImGuiCol_TextDisabled]);
#ifdef __ANDROID__
    igTextWrapped("%s", TR("Toque no objeto para pôr um pin (um círculo: tudo dentro dele conta). Arraste um pin para movê-lo; arraste no vazio para uma caixa."));
#else
    igTextWrapped("%s", TR("Clique no objeto para pôr um pin (um círculo: tudo dentro dele conta); botão direito marca o fundo ou apaga o pin sob o mouse. Ctrl+roda muda o tamanho, arrastar move o pin, arrastar no vazio faz uma caixa."));
#endif
    igPopStyleColor(1);
    // always the same two lines (with or without pins at this frame): while propagating the playhead walks over frames
    // with and without them, and the panel jumped under the mouse
    igText(TR("Neste quadro: %d pin(s)%s"), sd ? sd->count : 0, sd && sd->box[2] > sd->box[0] ? TR(" e a caixa") : "");
    igBeginDisabled(!sd);
    bool clear = ui_button(TR("Limpar os pins deste quadro"), ICON_TRASH, -1);
    igEndDisabled();
    if (sd && clear) {
        MaskSeed e;
        memset(&e, 0, sizeof e);
        e.frame = app->scene.frame_current;
        e.box[0] = 1, e.box[2] = 0;
        mask_seed_set(l, &e);
        mask_touch(m);
        undo_push(app, N_("Limpar os pins"));
    }
    // 3. propagate: the buttons, or while the job runs its progress and Cancelar in the same row (the panel keeps its
    // layout under the mouse)
    step_title(3, TR("Propagar pelo vídeo"), g.done[3]);
    bw = (igGetContentRegionAvail().x - 4 * sc) / 2;
    if (s_ji.running && s_ji.kind == ROTO_JOB_PROPAGATE) {
        char buf[96];
        snprintf(buf, sizeof buf, "%s %d/%d", s_ji.stage, s_ji.done, s_ji.total);
        igProgressBar(s_ji.total ? (float)s_ji.done / (float)s_ji.total : 0.0f, V2(bw, igGetFrameHeight()), buf);
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Cancelar"), ICON_CLOSE, bw)) roto_job_cancel();
        igSetItemTooltip("%s", TR("Para a propagação (Esc); o que já foi feito fica"));
    } else {
        if (ui_button(TR("<< Propagar"), ICON_NONE, bw)) auto_op(app, -1);
        igSetItemTooltip("%s", TR("Até o início do intervalo da máscara"));
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Propagar >>"), ICON_NONE, bw)) auto_op(app, 1);
        igSetItemTooltip("%s", TR("Até o fim do intervalo da máscara"));
    }
    int range = m->frame_end >= m->frame_start ? m->frame_end - m->frame_start + 1 : 0;
    igTextDisabled(TR("%d de %d quadro(s) recortados (intervalo %d a %d)"), frames, range, m->frame_start, m->frame_end);
    note_ui(3);
    // 4. quality
    step_title(4, TR("Qualidade"), g.done[4]);
    const char* const qn[RQ_COUNT] = { TR("Rápida"), TR("Boa"), TR("Máxima") };
    int q = quality_of(&s_auto_params);
    ui_prop_label(TR("Qualidade"));
    igSetNextItemWidth(-1);
    if (igBeginCombo("##roto_quality", q >= 0 ? qn[q] : TR("Personalizada (Avançado)"), 0)) {
        static const char* const tips[RQ_COUNT] = {
            N_("Só a segmentação e a borda suave: a mais rápida, para conferir o movimento"),
            N_("Borda fina com o ViTMatte-S: cabelo e bordas bons (o padrão)"),
            N_("Borda fina com o ViTMatte-B: o melhor cabelo, mais lenta") };
        for (int k = 0; k < RQ_COUNT; k++) {
            if (igSelectable_Bool(qn[k], q == k, 0, V2(0, 0))) s_quality = k, quality_apply(k, &s_auto_params);
            igSetItemTooltip("%s", TR(tips[k]));
        }
        igEndCombo();
    }
    quality_models_ui();
    // 5. use it
    step_title(5, TR("Usar o recorte"), g.done[5]);
    export_ui(app);
    export_range_note(app, m);
    export_button(app, TR("Exportar recorte"));
    ui_keyplane_panel(app);
    // the rest, closed
    cut_advanced(app, m, l);
}

// Avançado: the engines by name, the soft edge, the own path's knobs (only what the engine in use reads) and the
// shape from the cut.
static void cut_advanced(App* app, Mask* m, MaskLayer* l) {
    igSeparator();
    if (ui_panel_begin("roto_auto_opts", TR("Avançado"), false, NULL)) {
        static const char* const engines[3] = { N_("Automático (SAM 2 se instalado)"), N_("SAM 2"), N_("Próprio (sem modelo)") };
        ui_prop_label(TR("Segmentação"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##roto_engine", TR(engines[s_auto_params.engine]), 0)) {
            for (int k = 0; k < 3; k++)
                if (igSelectable_Bool(TR(engines[k]), s_auto_params.engine == k, 0, V2(0, 0))) s_auto_params.engine = k;
            igEndCombo();
        }
        const RotoSam* sam = roto_sam_loaded();
        if (sam) igTextDisabled("%s · %s", roto_sam_model(sam), roto_sam_device(sam));
        static const char* const mattings[4] = { N_("Automático (ViTMatte se instalado)"), N_("ViTMatte"),
                                                 N_("Próprio (sem modelo)"), N_("Desligado (só a borda suave)") };
        ui_prop_label(TR("Borda fina"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##roto_matting", TR(mattings[s_auto_params.matting]), 0)) {
            for (int k = 0; k < 4; k++)
                if (igSelectable_Bool(TR(mattings[k]), s_auto_params.matting == k, 0, V2(0, 0))) s_auto_params.matting = k;
            igEndCombo();
        }
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Depois da segmentação: uma faixa de incerteza em volta da borda (larga onde há cabelo ou detalhe) e o alfa contínuo dentro dela, em 16 bits."));
        const RotoMatteNet* net = roto_matte_loaded();
        if (net) igTextDisabled("%s · %s", roto_matte_model(net), roto_matte_device(net));
        if (s_auto_params.matting != ROTO_MATTING_EDGE && s_auto_params.matting != ROTO_MATTING_OWN)
            ui_prop_check(TR("Alta qualidade (ViTMatte-B, se instalado)"), &s_auto_params.key_hq);
        // the own path's segmentation knobs: only when it may run (SAM 2 ignores them)
        static double s_t = -10;
        static bool s_have;
        if (tl_time_seconds() - s_t > 1.0) s_have = roto_sam_available(NULL, 0), s_t = tl_time_seconds();
        bool own = s_auto_params.engine == ROTO_ENGINE_OWN || (s_auto_params.engine == ROTO_ENGINE_AUTO && !sam && !s_have);
        if (own) {
            ui_prop_int(TR("Resolução de trabalho"), &s_auto_params.work_size, 16, 128, 4096, "%d");
            ui_prop_int(TR("Iterações"), &s_auto_params.iterations, 1, 1, 20, "%d");
            ui_prop_float(TR("Suavidade"), &s_auto_params.smoothness, 1, 1, 500, "%.0f");
            ui_prop_float(TR("Peso do quadro anterior"), &s_auto_params.prior, 0.05f, 0, 10, "%.2f");
            ui_prop_int(TR("Faixa de busca"), &s_auto_params.band, 1, 2, 100, "%d");
            ui_prop_int(TR("Faixa de refino"), &s_auto_params.refine_band, 1, 1, 64, "%d");
        }
        ui_prop_int(TR("Raio das bordas suaves"), &s_auto_params.matting_radius, 1, 0, 32, "%d");
        ui_prop_float(TR("Detalhe das bordas"), &s_auto_params.matting_eps, 0.0001f, 1e-6f, 0.1f, "%.4f");
        if (s_auto_params.matting != ROTO_MATTING_EDGE) {
            float band = s_auto_params.key_band * 100.0f;
            if (ui_prop_float(TR("Faixa do recorte fino (%)"), &band, 0.01f, 0.05f, 5.0f, "%.2f")) s_auto_params.key_band = band / 100.0f;
            ui_prop_float(TR("Alcance do detalhe (faixas)"), &s_auto_params.key_detail, 0.5f, 1.0f, 60.0f, "%.0f");
        }
        ui_prop_float(TR("Estabilidade no tempo"), &s_auto_params.key_temporal, 0.01f, 0.0f, 1.0f, "%.2f");
        static const char* const scr[3] = { N_("Sem tela"), N_("Tela verde"), N_("Tela azul") };
        const char* sn[3] = { TR(scr[0]), TR(scr[1]), TR(scr[2]) };
        ui_prop_combo(TR("Fundo"), &s_auto_params.key_screen, sn, 3);
        if (s_auto_params.key_screen != ROTO_SCREEN_NONE) {
            bool autoc = s_auto_params.key_screen_rgb[0] < 0;
            if (ui_prop_check(TR("Cor da tela automática"), &autoc)) {
                if (autoc) s_auto_params.key_screen_rgb[0] = -1.0f;
                else if (s_auto_params.key_screen == ROTO_SCREEN_GREEN)
                    s_auto_params.key_screen_rgb[0] = 0.1f, s_auto_params.key_screen_rgb[1] = 0.7f, s_auto_params.key_screen_rgb[2] = 0.2f;
                else
                    s_auto_params.key_screen_rgb[0] = 0.1f, s_auto_params.key_screen_rgb[1] = 0.25f, s_auto_params.key_screen_rgb[2] = 0.8f;
            }
            if (!autoc) ui_prop_color(TR("Cor da tela"), s_auto_params.key_screen_rgb);
            ui_prop_float(TR("Peso da tela no alfa"), &s_auto_params.key_screen_weight, 0.01f, 0.0f, 1.0f, "%.2f");
            ui_prop_float(TR("Despill"), &s_auto_params.key_despill, 0.01f, 0.0f, 1.0f, "%.2f");
        }
    }
    ui_panel_end();
    if (l && l->kind == MASK_LAYER_MATTE) {
        if (ui_panel_begin("roto_auto_shape", TR("Forma a partir do recorte"), false, NULL)) {
            igTextWrapped("%s", TR("Transforma as máscaras em uma forma Bézier com keyframes em cada quadro, para ajustar à mão."));
            ui_prop_int(TR("Pontos da forma"), &s_spline_points, 1, 4, 512, "%d");
            if (ui_button(TR("Converter em forma animada"), ICON_ROTO, -1) && mask_matte_frames(l))
                start_job(app, 3, l->matte.first, l->matte.first + l->matte.count - 1, false);
        }
        ui_panel_end();
    }
    (void)m;
}

static void sidebar(App* app, RotoView* v, Mask* m) {
    if (v->side.tab == ROTO_TAB_CUT) {
        cut_tab(app, v, m);
        return;
    }
    if (!m) {
        igTextWrapped("%s", TR("Nenhuma máscara: escolha o clipe no cabeçalho ou crie uma máscara."));
        return;
    }
    MaskLayer* l = active_layer(m);
    bool changed = false;
    switch (v->side.tab) {
    case ROTO_TAB_MASK: {
        if (ui_panel_begin("roto_mask", TR("Máscara"), true, NULL)) {
            char name[MASK_NAME_LEN];
            snprintf(name, sizeof name, "%s", m->name);
            if (ui_prop_text(TR("Nome"), name, sizeof name) && name[0]) {
                mask_set_rename(masks(app), masks(app)->active, name);
                undo_push(app, N_("Renomear máscara"));
            }
            changed |= ui_prop_int(TR("Início"), &m->frame_start, 1, -100000, 1000000, "%d");
            changed |= ui_prop_int(TR("Fim"), &m->frame_end, 1, -100000, 1000000, "%d");
            ui_prop_label(TR("Tamanho"));
            igText("%d x %d", m->width, m->height);
        }
        ui_panel_end();
        if (ui_panel_begin("roto_layers", TR("Camadas"), true, NULL)) layer_list(app, m);
        ui_panel_end();
        if (l && ui_panel_begin("roto_layer", TR("Camada ativa"), true, NULL)) {
            char name[MASK_NAME_LEN];
            snprintf(name, sizeof name, "%s", l->name);
            if (ui_prop_text(TR("Nome"), name, sizeof name) && name[0]) {
                snprintf(l->name, sizeof l->name, "%s", name);
                undo_push(app, N_("Renomear camada"));
            }
            changed |= ui_prop_slider_float(TR("Opacidade"), &l->alpha, 0, 1, "%.3f");
            const char* bn[MASK_BLEND_COUNT];
            for (int i = 0; i < MASK_BLEND_COUNT; i++) bn[i] = TR(k_blend_names[i]);
            changed |= ui_prop_combo(TR("Mistura"), &l->blend, bn, MASK_BLEND_COUNT);
            int fi = 0;
            for (int i = 0; i < 7; i++)
                if (k_falloff_values[i] == l->falloff) fi = i;
            const char* fn[7];
            for (int i = 0; i < 7; i++) fn[i] = TR(k_falloff_names[i]);
            if (ui_prop_combo(TR("Decaimento"), &fi, fn, 7)) l->falloff = k_falloff_values[fi], changed = true;
            changed |= ui_prop_check(TR("Inverter"), &l->invert);
            changed |= ui_prop_check(TR("Furos (sobreposição)"), &l->holes);
            changed |= ui_prop_color(TR("Cor"), l->color);
        }
        if (l) ui_panel_end();
        if (ui_panel_begin("roto_export", TR("Exportar"), true, NULL)) {
            export_ui(app);
            export_button(app, TR("Exportar a sequência"));
            igTextWrapped("%s", TR("Um arquivo por quadro do intervalo da máscara; # vira o número do quadro."));
            if (s_export_format >= 3)
                igTextWrapped("%s", TR("O recorte leva a cor do próprio objeto na borda (sem o fundo misturado); com tela verde ou azul, também sem o despill."));
        }
        ui_panel_end();
        break;
    }
    case ROTO_TAB_SHAPE: {
        if (!l || l->kind != MASK_LAYER_SPLINES) {
            igTextWrapped("%s", TR("A camada ativa não tem formas."));
            break;
        }
        MaskSpline* sp = l->active_spline >= 0 && l->active_spline < l->spline_count ? &l->splines[l->active_spline] : NULL;
        if (sp && ui_panel_begin("roto_spline", TR("Forma ativa"), true, NULL)) {
            static const char* const types[2] = { "Bézier", "B-spline" };
            changed |= ui_prop_combo(TR("Tipo"), &sp->type, types, 2);
            changed |= ui_prop_check(TR("Fechada"), &sp->cyclic);
            changed |= ui_prop_check(TR("Preenchida"), &sp->fill);
            changed |= ui_prop_int(TR("Resolução"), &sp->resolution, 1, 0, 256, sp->resolution ? "%d" : TR("Automática"));
            if (!sp->cyclic || !sp->fill) changed |= ui_prop_float(TR("Espessura do traço"), &sp->stroke, 0.0005f, 0, 1, "%.4f");
        }
        if (sp) ui_panel_end();
        if (ui_panel_begin("roto_points", TR("Pontos selecionados"), true, NULL)) {
            int n = count_selected(m);
            if (!n) igTextDisabled("%s", TR("Nenhum ponto selecionado"));
            else {
                // the first selected point's feather, written to all of them
                MaskPoint* first = NULL;
                for (int li = 0; li < m->layer_count && !first; li++)
                    for (int s = 0; s < m->layers[li].spline_count && !first; s++)
                        for (int i = 0; i < m->layers[li].splines[s].point_count && !first; i++)
                            if (m->layers[li].splines[s].points[i].select & MASK_SEL_POINT) first = &m->layers[li].splines[s].points[i];
                MaskPointValue pv;
                mask_point_eval(first, (float)app->scene.frame_current, &pv);
                float fpx = pv.feather * mask_feather_scale(m);
                if (ui_prop_float(TR("Pluma (pixels)"), &fpx, 0.25f, -10000, 10000, "%.2f")) {
                    for (int li = 0; li < m->layer_count; li++)
                        for (int s = 0; s < m->layers[li].spline_count; s++)
                            for (int i = 0; i < m->layers[li].splines[s].point_count; i++) {
                                MaskPoint* p = &m->layers[li].splines[s].points[i];
                                if (!(p->select & MASK_SEL_POINT)) continue;
                                MaskPointValue q;
                                mask_point_eval(p, (float)app->scene.frame_current, &q);
                                q.feather = fpx / mask_feather_scale(m);
                                mask_point_set(p, app->scene.frame_current, &q);
                            }
                    changed = true;
                }
                static const char* const ht[4] = { N_("Livre"), N_("Automática"), N_("Vetor"), N_("Alinhada") };
                const char* hn[4];
                for (int i = 0; i < 4; i++) hn[i] = TR(ht[i]);
                int h = first->handle;
                if (ui_prop_combo(TR("Alça"), &h, hn, 4)) set_handle_type(app, m, h);
                igText(TR("%d ponto(s), keys: %d"), n, first->key_count);
            }
        }
        ui_panel_end();
        if (ui_panel_begin("roto_keys", TR("Keyframes"), true, NULL)) {
            if (ui_button(TR("Forma"), ICON_ROTO_KEY, (igGetContentRegionAvail().x - 4 * ui_s()) / 2)) key_op(app, m, false, false);
            igSameLine(0, 4 * ui_s());
            if (ui_button(TR("Pontos"), ICON_ROTO_KEY, -1)) key_op(app, m, true, false);
            if (ui_button(TR("Apagar o keyframe"), ICON_TRASH, -1)) key_op(app, m, count_selected(m) > 0, true);
        }
        ui_panel_end();
        break;
    }
    case ROTO_TAB_TRACK: {
        if (!l || l->kind != MASK_LAYER_SPLINES) {
            igTextWrapped("%s", TR("Escolha uma camada de formas: o rastreio segue o plano dentro das formas dela."));
            break;
        }
        if (ui_panel_begin("roto_track", TR("Rastreio planar"), true, NULL)) {
            bool en = l->track.enabled;
            if (ui_prop_check(TR("Usar o rastreio"), &en)) l->track.enabled = en, changed = true;
            int tracked = 0;
            for (int i = 0; i < l->track.count; i++) tracked += l->track.valid[i] != 0;
            ui_prop_label(TR("Quadros"));
            igText("%d", tracked);
            ui_prop_label(TR("Referência"));
            igText("%d", l->track.ref_frame);
            float bw = (igGetContentRegionAvail().x - 8 * ui_s()) / 3;
            if (ui_button("<<", ICON_NONE, bw)) track_op(app, -1, false);
            igSetItemTooltip("%s", TR("Rastrear para trás (Shift+Ctrl+T)"));
            igSameLine(0, 4 * ui_s());
            if (ui_button(">", ICON_NONE, bw)) track_op(app, 1, true);
            igSetItemTooltip("%s", TR("Rastrear um quadro (Alt+T)"));
            igSameLine(0, 4 * ui_s());
            if (ui_button(">>", ICON_NONE, bw)) track_op(app, 1, false);
            igSetItemTooltip("%s", TR("Rastrear para a frente (Ctrl+T)"));
            if (ui_button(TR("Referência neste quadro"), ICON_NONE, -1) && l->track.count) {
                roto_track_rebase(m, m->active_layer, app->scene.frame_current);
                undo_push(app, N_("Referência do rastreio"));
            }
            if (ui_button(TR("Apagar o rastreio"), ICON_TRASH, -1)) {
                mask_track_clear(&l->track);
                l->track.enabled = false;
                changed = true;
            }
        }
        ui_panel_end();
        if (ui_panel_begin("roto_track_opts", TR("Ajustes do rastreio"), false, NULL)) {
            params_init();
            ui_prop_check(TR("Luz variável"), &s_track_opts.photometric);
            ui_prop_check(TR("Corrigir pela referência"), &s_track_opts.refine_ref);
            ui_prop_float(TR("Busca (pixels)"), &s_track_opts.search, 0.5f, 0, 64, "%.0f");
            ui_prop_int(TR("Iterações"), &s_track_opts.iterations, 1, 1, 200, "%d");
        }
        ui_panel_end();
        break;
    }
    default: break;
    }
    if (changed) {
        mask_touch(m);
        if (!igIsAnyItemActive()) undo_push(app, N_("Ajuste da máscara"));
    }
}

static bool mask_combo(App* app, const char* id, char* name, size_t cap, float width) {
    MaskSet* s = masks(app);
    bool changed = false;
    igSetNextItemWidth(width);
    if (igBeginCombo(id, name[0] ? name : TR("(nenhuma)"), 0)) {
        for (int i = 0; s && i < s->count; i++)
            if (igSelectable_Bool(s->masks[i].name, strcmp(name, s->masks[i].name) == 0, 0, V2(0, 0))) {
                snprintf(name, cap, "%s", s->masks[i].name);
                changed = true;
            }
        if (igSelectable_Bool(TR("Nova máscara"), false, 0, V2(0, 0))) {
            MaskSet* ms = scene_masks(&app->scene);
            int i = ms ? mask_set_add(ms, "Mask") : -1;
            if (i >= 0) {
                ms->masks[i].frame_start = app->scene.frame_start, ms->masks[i].frame_end = app->scene.frame_end;
                ms->masks[i].width = app->scene.render.res_x, ms->masks[i].height = app->scene.render.res_y;
                snprintf(name, cap, "%s", ms->masks[i].name);
                changed = true;
            }
        }
        igEndCombo();
    }
    return changed;
}

bool node_mask_widget(App* app, Node* node, float width) {
    bool ch = mask_combo(app, "##masknode", node->image, sizeof node->image, width > 0 ? width : -1.0f);
    if (ch) undo_push(app, N_("Máscara do node"));
    return ch;
}

// --- The editor ---------------------------------------------------------------------------------------------------------

void ui_draw_roto(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Rotoscopia"), "roto_editor", x, y, w, h, wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    params_init();
    job_poll(app); // the automatic roto's frames made on its thread
    export_poll(app); // the export's progress and end
    int area = ui_current_area();
    RotoView* v = view_for(area);
    int vidx = (int)(v - s_views);
    Mask* m = active_mask(app);
    if (m) sync_clip_size(app, m);

    // Header
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (header_menu(TR("Exibir"), "roto_view_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Enquadrar o clipe"), KM_ROTO_FRAME_ALL, false, true)) v->zoom = 0;
        static const char* const ov[RO_COUNT] = { N_("Contornos"), N_("Contornos e máscara"), N_("Máscara (preto e branco)") };
        for (int i = 0; i < RO_COUNT; i++)
            if (ui_menu_item(ICON_NONE, TR(ov[i]), i == v->overlay ? KM_ROTO_OVERLAY : -1, v->overlay == i, true)) v->overlay = i;
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Painel lateral"), KM_ROTO_SIDEBAR, v->side.open, true)) v->side.open = !v->side.open;
        igEndPopup();
    }
    if (header_menu(TR("Máscara"), "roto_mask_menu")) {
        menu_mask(app, m);
        igEndPopup();
    }
    if (header_menu(TR("Forma"), "roto_shape_menu")) {
        menu_shape(app, m);
        igEndPopup();
    }
    if (header_menu(TR("Rastrear"), "roto_track_menu")) {
        menu_track(app, m);
        igEndPopup();
    }
    if (header_menu(TR("Automático"), "roto_auto_menu")) {
        menu_auto(app, m);
        igEndPopup();
    }
    igSameLine(0, 10 * sc);
    {
        char name[MASK_NAME_LEN];
        snprintf(name, sizeof name, "%s", m ? m->name : "");
        if (mask_combo(app, "##rotomask", name, sizeof name, 150 * sc)) {
            MaskSet* s = masks(app);
            int i = mask_set_find(s, name);
            if (i >= 0) s->active = i;
            v->zoom = 0;
            undo_push(app, N_("Máscara ativa"));
        }
        igSetItemTooltip("%s", TR("A máscara editada"));
        m = active_mask(app);
    }
    igSameLine(0, 8 * sc);
    {
        int index = -1;
        float tw = fmaxf(fminf(igGetContentRegionAvail().x - 10 * sc, 300 * sc), 120 * sc);
        int ev = ui_image_template(app, "rotoclip", m ? m->clip : "", tw, true, &index);
        if (ev != UIIMG_NONE) {
            Mask* mm = ensure_mask(app);
            if (mm) {
                if (ev == UIIMG_CLEARED || index < 0) mm->clip[0] = '\0';
                else snprintf(mm->clip, sizeof mm->clip, "%s", app->scene.images[index].path);
                sync_clip_size(app, mm);
                mask_touch(mm);
                v->zoom = 0;
                if (mm->clip[0]) clip_opened(v, mm);
                undo_push(app, N_("Clipe da máscara"));
            }
            m = active_mask(app);
        }
        igSetItemTooltip("%s", TR("O clipe sob a máscara: um vídeo, uma sequência de imagens ou uma imagem"));
    }
    if (igBeginPopup("##roto_handle_type", 0)) {
        static const char* const ht[4] = { N_("Livre"), N_("Automática"), N_("Vetor"), N_("Alinhada") };
        for (int t = 0; t < 4; t++)
            if (ui_menu_item(ICON_NONE, TR(ht[t]), -1, false, true) && m) set_handle_type(app, m, t);
        igEndPopup();
    }

    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float footer = igGetFrameHeight();
    ImVec2_c canvas = V2(avail.x, avail.y - footer);
    igBeginChild_Str("##rotocanvas", canvas, ImGuiChildFlags_None,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    s_ox = c0.x, s_oy = c0.y, s_w = canvas.x, s_h = canvas.y;
    if (v->zoom <= 0) frame_view(v, m);
    float mx = io->MousePos.x, my = io->MousePos.y, x1 = s_ox + s_w, y1 = s_oy + s_h;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   mx >= s_ox && mx < x1 && my >= s_oy && my < y1;
    ImDrawList_AddRectFilled(dl, V2(s_ox, s_oy), V2(x1, y1), g_theme.node_bg, 0, 0);
    ImDrawList_PushClipRect(dl, V2(s_ox, s_oy), V2(x1, y1), true);
    if (m) {
        float W = m->width > 0 ? (float)m->width : 1, H = m->height > 0 ? (float)m->height : 1;
        float ix0 = to_sx(v, 0), iy0 = to_sy(v, H), ix1 = to_sx(v, W), iy1 = to_sy(v, 0);
        const TlImage* clip = clip_image(app, m);
        if (clip && clip->texels && v->overlay != RO_MATTE) draw_texture(app, dl, clip, ix0, iy0, ix1, iy1);
        else ImDrawList_AddRectFilled(dl, V2(ix0, iy0), V2(ix1, iy1), COL32(30, 30, 30, 255), 0, 0);
        if (v->overlay != RO_OUTLINE) {
            const TlImage* ov = overlay_image(app, v, m, vidx);
            if (ov) draw_texture(app, dl, ov, ix0, iy0, ix1, iy1);
        }
        ImDrawList_AddRect(dl, V2(ix0 - 1, iy0 - 1), V2(ix1 + 1, iy1 + 1), COL32(0, 0, 0, 200), 0, 1.0f, 0);
        if (v->overlay != RO_MATTE) {
            for (int li = 0; li < m->layer_count; li++)
                if (!m->layers[li].hide && m->layers[li].kind == MASK_LAYER_SPLINES) draw_layer(app, v, dl, m, li, li == m->active_layer);
            draw_seed(app, v, dl, m);
        }
        if (s_tool == RT_AUTO && hovered && (s_drag.kind == DK_NONE || (s_drag.kind == DK_SEED_BOX && !s_drag.moved) ||
                                             s_drag.kind == DK_PIN)) { // the pin a click would place (or the one dragged)
            float L = (float)(m->width > m->height ? m->width : m->height);
            float r = s_pin_radius * L * v->zoom;
            if (s_drag.kind == DK_PIN) {
                const MaskSeed* sd = active_layer(m) ? mask_seed_get(active_layer(m), app->scene.frame_current) : NULL;
                if (sd && s_drag.handle < sd->count) r = mask_seed_radius(sd, s_drag.handle) * L * v->zoom;
            }
            ImDrawList_AddCircle(dl, V2(mx, my), r, COL32(255, 255, 255, 150), 48, 1.0f * sc);
        }
        if (s_drag.kind == DK_BOX || (s_drag.kind == DK_SEED_BOX && s_drag.moved)) {
            ImDrawList_AddRectFilled(dl, V2(fminf(s_drag.mx0, mx), fminf(s_drag.my0, my)), V2(fmaxf(s_drag.mx0, mx), fmaxf(s_drag.my0, my)),
                                     COL32(255, 255, 255, 25), 0, 0);
            ImDrawList_AddRect(dl, V2(fminf(s_drag.mx0, mx), fminf(s_drag.my0, my)), V2(fmaxf(s_drag.mx0, mx), fmaxf(s_drag.my0, my)),
                               COL32(255, 255, 255, 200), 0, 1.0f, 0);
        }
        if (!clip && !m->clip[0]) {
            const char* msg = TR("Abra o vídeo no painel Recortar (ou no seletor do cabeçalho) e clique no objeto; P desenha formas à mão.");
            ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
            ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + s_h * 0.5f), g_theme.text_dim, msg, NULL);
        }
    } else {
        const char* msg = TR("Abra o vídeo no painel Recortar (ou no seletor do cabeçalho) para começar; P desenha formas à mão.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + s_h * 0.5f), g_theme.text_dim, msg, NULL);
    }
    if (s_tool == RT_AUTO || (m && active_layer(m) && active_layer(m)->kind == MASK_LAYER_MATTE)) draw_next_step(dl, m);
    ImDrawList_PopClipRect(dl);

    // Toolbar
    ui_toolbar_dock(s_ox + 6 * sc, s_oy + 6 * sc, s_oy + s_h - 8 * sc);
    if (ui_toolbar_begin("roto_tools", 1)) {
        if (ui_toolbar_button("rt_sel", ICON_TOOL_SELECT, s_tool == RT_SELECT, TR("Selecionar"),
                              TR("Clique, Shift soma, arraste move; caixa no vazio; Ctrl+clique adiciona um ponto"), KM_ROTO_TOOL_SELECT, false))
            s_tool = RT_SELECT;
        ui_toolbar_group();
        if (ui_toolbar_button("rt_bez", ICON_ROTO_BEZIER, s_tool == RT_BEZIER, TR("Desenhar Bézier"),
                              TR("Cliques adicionam pontos (arrastar: alças); clique no primeiro ponto fecha"), KM_ROTO_TOOL_BEZIER, false))
            s_tool = RT_BEZIER;
        if (ui_toolbar_button("rt_bsp", ICON_ROTO_BSPLINE, s_tool == RT_BSPLINE, TR("Desenhar B-spline"),
                              TR("Pontos de controle de uma curva suave"), KM_ROTO_TOOL_BSPLINE, false))
            s_tool = RT_BSPLINE;
        if (ui_toolbar_button("rt_fea", ICON_ROTO_FEATHER, s_tool == RT_FEATHER, TR("Pluma"),
                              TR("Arraste de um ponto para fora (ou para dentro) para suavizar a borda ali"), KM_ROTO_TOOL_FEATHER, false))
            s_tool = RT_FEATHER;
        ui_toolbar_group();
        if (ui_toolbar_button("rt_auto", ICON_ROTO_AUTO, s_tool == RT_AUTO, TR("Recortar com pins"),
                              TR("Clique no objeto (botão direito: o fundo) ou arraste uma caixa em volta dele; depois Propagar (Ctrl+P)"), KM_ROTO_TOOL_AUTO, false))
            s_tool = RT_AUTO;
        if (s_tool == RT_AUTO) { // what a click marks: the object or the background (the touch screens have no right button)
            if (ui_toolbar_button("rt_pin_in", ICON_ADD, !s_pin_exclude, TR("Objeto"), TR("O clique marca o objeto (verde)"), -1, false))
                s_pin_exclude = false;
            if (ui_toolbar_button("rt_pin_out", ICON_CLOSE, s_pin_exclude, TR("Fundo"), TR("O clique marca o fundo (vermelho), o que não é o objeto"), -1, false))
                s_pin_exclude = true;
        }
        if (ui_toolbar_button("rt_track", ICON_ROTO_TRACK, false, TR("Rastrear o plano"),
                              TR("Segue a textura dentro das formas da camada ativa para a frente"), KM_ROTO_TRACK_FWD, false))
            track_op(app, 1, false);
    }
    ui_toolbar_end();

    // Input
    static UiNav2D s_nav;
    float ndx, ndy, nz, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered, true, &ndx, &ndy, &nz, &nax, &nay);
    if (nav == UI_NAV_PAN) v->cx -= ndx / v->zoom, v->cy += ndy / v->zoom;
    else if (nav == UI_NAV_ZOOM) zoom_at(v, nz, nax, nay);
    bool over_ui = igIsAnyItemHovered() || ui_menu_open() || ui_nav2d_active(&s_nav);
    if (hovered && io->MouseWheel != 0.0f && s_tool == RT_AUTO && io->KeyCtrl) { // Ctrl+wheel: the pin's radius
        float k = powf(1.15f, io->MouseWheel);
        int pin = m ? hit_pin(app, v, m, mx, my) : -1;
        if (pin >= 0) {
            const MaskSeed* sd = mask_seed_get(active_layer(m), app->scene.frame_current);
            float r = fminf(fmaxf(mask_seed_radius(sd, pin) * k, 0.002f), 0.5f);
            pin_edit(app, m, pin, 2, 0, 0, r, false);
            s_pin_radius = r, s_pin_dirty = true;
        } else {
            s_pin_radius = fminf(fmaxf(s_pin_radius * k, 0.002f), 0.5f);
        }
    } else if (hovered && io->MouseWheel != 0.0f) {
        zoom_at(v, powf(1.25f, io->MouseWheel), mx, my);
    }
    if (s_pin_dirty && !io->KeyCtrl) { // a pin's radius changed: the frame again once Ctrl is let go
        s_pin_dirty = false;
        if (m) start_job(app, 2, app->scene.frame_current, app->scene.frame_current, true);
    }
    // the click that closes the splash (open this frame or the one before) is not a pin
    static bool s_splash_was;
    if (!roto_click_gate(&s_splash_was, ui_splash_is_open())) over_ui = true;
    Mask* em = m;
    if (!em && hovered && !over_ui && (s_tool == RT_BEZIER || s_tool == RT_BSPLINE || s_tool == RT_AUTO) &&
        igIsMouseClicked_Bool(ImGuiMouseButton_Left, false))
        em = ensure_mask(app);
    if (em) canvas_input(app, v, em, hovered && !over_ui);
    if (hovered) keys_input(app, v, em);
    igEndChild();
    {
        UiSidebarTab tabs[4] = { { ROTO_TAB_CUT, TR("Recortar") }, { ROTO_TAB_MASK, TR("Máscara") },
                                 { ROTO_TAB_SHAPE, TR("Forma") }, { ROTO_TAB_TRACK, TR("Rastreio") } };
        if (ui_sidebar_begin("roto_side", &v->side, c0.x, c0.y, c0.x + canvas.x, c0.y + canvas.y, tabs, 4, KM_ROTO_SIDEBAR))
            sidebar(app, v, active_mask(app));
        ui_sidebar_end();
    }

    // Footer: the frame, the active layer's keys, the mouse in clip pixels
    igSetCursorScreenPos(V2(c0.x, c0.y + canvas.y));
    igAlignTextToFramePadding();
    m = active_mask(app);
    if (m) {
        MaskLayer* l = active_layer(m);
        char info[256];
        int n = snprintf(info, sizeof info, TR("Quadro %d   %d x %d   %.0f%%"), app->scene.frame_current, m->width, m->height, v->zoom * 100.0f);
        if (hovered && n > 0 && n < (int)sizeof info)
            snprintf(info + n, sizeof info - (size_t)n, "   X: %.1f  Y: %.1f", to_px(v, mx), to_py(v, my));
        igTextUnformatted(info, NULL);
        if (l) { // the keys of the active layer on a strip over the mask's frame range
            igSameLine(0, 16 * sc);
            ImVec2_c p = igGetCursorScreenPos();
            float sw = igGetContentRegionAvail().x - 4 * sc, sh = igGetFrameHeight();
            if (sw > 40) {
                ImDrawList* fdl = igGetWindowDrawList();
                ImDrawList_AddRectFilled(fdl, V2(p.x, p.y + 3), V2(p.x + sw, p.y + sh - 3), COL32(25, 25, 25, 255), 3, 0);
                int f0 = m->frame_start, f1 = m->frame_end > m->frame_start ? m->frame_end : m->frame_start + 1;
                int keys[1024];
                int nk = l->kind == MASK_LAYER_SPLINES ? mask_layer_key_frames(l, keys, 1024) : 0;
                for (int k = 0; k < nk; k++) {
                    float t = (float)(keys[k] - f0) / (float)(f1 - f0);
                    if (t < 0 || t > 1) continue;
                    float kx = p.x + t * sw;
                    ImVec2_c d[4] = { V2(kx, p.y + 4), V2(kx + 4, p.y + sh * 0.5f), V2(kx, p.y + sh - 4), V2(kx - 4, p.y + sh * 0.5f) };
                    ImDrawList_AddConvexPolyFilled(fdl, d, 4, COL32(230, 190, 40, 255));
                }
                if (l->kind == MASK_LAYER_MATTE) // the frames with a matte: a green band
                    for (int i = 0; i < l->matte.count; i++)
                        if (l->matte.frames[i]) {
                            float t0 = (float)(l->matte.first + i - f0) / (float)(f1 - f0), t1 = (float)(l->matte.first + i + 1 - f0) / (float)(f1 - f0);
                            ImDrawList_AddRectFilled(fdl, V2(p.x + fmaxf(t0, 0) * sw, p.y + sh - 7), V2(p.x + fminf(t1, 1) * sw, p.y + sh - 4),
                                                     COL32(80, 200, 90, 255), 0, 0);
                        }
                for (int i = 0; i < l->track.count; i++) // tracked frames: a blue band
                    if (l->track.valid[i]) {
                        float t0 = (float)(l->track.first + i - f0) / (float)(f1 - f0), t1 = (float)(l->track.first + i + 1 - f0) / (float)(f1 - f0);
                        ImDrawList_AddRectFilled(fdl, V2(p.x + fmaxf(t0, 0) * sw, p.y + 3), V2(p.x + fminf(t1, 1) * sw, p.y + 6),
                                                 COL32(90, 150, 255, 255), 0, 0);
                    }
                float t = (float)(app->scene.frame_current - f0) / (float)(f1 - f0);
                if (t >= 0 && t <= 1)
                    ImDrawList_AddLine(fdl, V2(p.x + t * sw, p.y + 2), V2(p.x + t * sw, p.y + sh - 2), COL32(90, 160, 255, 255), 2.0f);
                igInvisibleButton("##rotokeys", V2(sw, sh), 0);
                if (igIsItemActive()) { // scrubbing on the strip
                    int f = f0 + (int)lrintf((io->MousePos.x - p.x) / sw * (float)(f1 - f0));
                    if (f != app->scene.frame_current) app_set_frame(app, f);
                }
            }
        }
    }
    ui_area_end();
    igPopStyleVar(1);
}
