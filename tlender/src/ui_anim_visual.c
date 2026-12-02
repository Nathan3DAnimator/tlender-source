// The animator's visualization tools in the interface (ui_anim_visual.h).
#include "ui_anim_visual.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "anim_visual.h"
#include "drawover.h"
#include "platform.h"
#include "rig.h"
#include "trail_tools.h"
#include "ui.h"

static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static int skip_deform(App* app) {
    Object* mo = app_mode_object(app); // the edited mesh shows undeformed, as app_evaluate
    return app->mode == MODE_EDIT && mo && mo->type == OBJ_MESH ? app->edit_object : -1;
}

// =====================================================================================================================
// 2D drawing over the view
// =====================================================================================================================

static struct {
    bool armed;
    int tool;
    float color[4];
    float width_px; // at the frame's height of 1080 (scaled with the frame)
    int space;      // DrawSpace asked for (camera only works through the camera)
    int hold;       // new keys: frames shown (0: until the next key)
    float eraser_px;
    // the stroke being drawn
    bool stroking, erasing, erased;
    int st_space;
    float* pts;
    float* prs;
    int n, cap;
    bool has_pressure;
    // the text tool
    bool text_open;
    float text_fx, text_fy;
    int text_space;
    char text[DRAWOVER_TEXT_LEN];
    bool text_focus;
    int drawn;
} g_dr = { .tool = AV_PENCIL, .color = { 1.0f, 0.25f, 0.2f, 1.0f }, .width_px = 4.0f, .space = DRAW_SPACE_CAMERA, .hold = 0, .eraser_px = 18.0f };

bool ui_av_draw_armed(const App* app) {
    (void)app;
    return g_dr.armed;
}
void ui_av_draw_arm(App* app, bool on) {
    if (!on && g_dr.stroking) ui_av_draw_end(app, true);
    g_dr.armed = on;
    g_dr.text_open = false;
    if (on) app_set_status(app, TR("Desenho 2D: arraste na vista para desenhar no quadro atual; Esc sai da ferramenta"));
}
void ui_av_draw_set(int tool, const float color[4], float width_px, int space, int hold) {
    g_dr.tool = tool >= 0 && tool < AV_TOOL_COUNT ? tool : AV_PENCIL;
    if (color) memcpy(g_dr.color, color, sizeof g_dr.color);
    if (width_px > 0.0f) g_dr.width_px = width_px;
    g_dr.space = space;
    g_dr.hold = hold < 0 ? 0 : hold;
}
bool ui_av_draw_stroking(void) { return g_dr.stroking; }
int ui_av_draw_strokes_drawn(void) { return g_dr.drawn; }

// The rectangle a space maps to on the screen now: the camera's frame through the camera, else the view.
static int effective_space(const App* app, int space) {
    const View3D* v = &app->view;
    return space == DRAW_SPACE_CAMERA && v->camera_view && v->frame_w > 1.0f && v->frame_h > 1.0f ? DRAW_SPACE_CAMERA : DRAW_SPACE_VIEW;
}
static void space_rect(const App* app, int space, float* x0, float* y0, float* w, float* h) {
    const View3D* v = &app->view;
    if (effective_space(app, space) == DRAW_SPACE_CAMERA) {
        *w = v->frame_w, *h = v->frame_h;
        *x0 = v->frame_cx - v->frame_w * 0.5f, *y0 = v->frame_cy - v->frame_h * 0.5f;
    } else {
        *x0 = v->x, *y0 = v->y, *w = v->w, *h = v->h;
    }
}

static Drawover* drawover_get(App* app, bool create) {
    Scene* s = &app->scene;
    if (!s->drawover && create) {
        s->drawover = malloc(sizeof *s->drawover);
        if (s->drawover) drawover_init(s->drawover);
    }
    return s->drawover;
}

static void stroke_push(float fx, float fy, float pr) {
    if (g_dr.n == g_dr.cap) {
        int cap = g_dr.cap ? g_dr.cap * 2 : 256;
        float* np = realloc(g_dr.pts, sizeof *np * 2 * (size_t)cap);
        if (!np) return;
        g_dr.pts = np;
        float* nr = realloc(g_dr.prs, sizeof *nr * (size_t)cap);
        if (!nr) return;
        g_dr.prs = nr;
        g_dr.cap = cap;
    }
    g_dr.pts[g_dr.n * 2] = fx, g_dr.pts[g_dr.n * 2 + 1] = fy;
    g_dr.prs[g_dr.n] = pr;
    g_dr.n++;
}

static bool layer_editable(App* app, Drawover* d) {
    if (d->layers[d->layer_active].lock) {
        app_set_status(app, TR("A camada de desenho '%s' está travada"), d->layers[d->layer_active].name);
        return false;
    }
    return true;
}

bool ui_av_draw_begin(App* app, float mx, float my) {
    if (!g_dr.armed || g_dr.stroking) return false;
    if (g_dr.tool == AV_TEXT) {
        float x0, y0, w, h;
        g_dr.text_space = effective_space(app, g_dr.space);
        space_rect(app, g_dr.text_space, &x0, &y0, &w, &h);
        g_dr.text_fx = (mx - x0) / w, g_dr.text_fy = (my - y0) / h;
        g_dr.text_open = true;
        g_dr.text_focus = true;
        g_dr.text[0] = 0;
        return true;
    }
    Drawover* d = drawover_get(app, true);
    if (!d || !layer_editable(app, d)) return d != NULL;
    g_dr.stroking = true;
    g_dr.erasing = g_dr.tool == AV_ERASER;
    g_dr.erased = false;
    g_dr.st_space = effective_space(app, g_dr.space);
    g_dr.n = 0;
    float pr = platform_pen_pressure();
    g_dr.has_pressure = pr >= 0.0f;
    float x0, y0, w, h;
    space_rect(app, g_dr.st_space, &x0, &y0, &w, &h);
    if (!g_dr.erasing) {
        stroke_push((mx - x0) / w, (my - y0) / h, pr >= 0.0f ? pr : 1.0f);
        if (g_dr.tool != AV_PENCIL) stroke_push((mx - x0) / w, (my - y0) / h, 1.0f);
    }
    ui_av_draw_update(app, mx, my);
    return true;
}

void ui_av_draw_update(App* app, float mx, float my) {
    if (!g_dr.stroking) return;
    float x0, y0, w, h;
    space_rect(app, g_dr.st_space, &x0, &y0, &w, &h);
    float fx = (mx - x0) / w, fy = (my - y0) / h;
    if (g_dr.erasing) {
        Drawover* d = drawover_get(app, false);
        if (!d) return;
        float r = g_dr.eraser_px * app->ui_scale / h;
        if (drawover_erase(d, d->layer_active, app->scene.frame_current, fx, fy, r, w / h)) g_dr.erased = true;
        return;
    }
    if (g_dr.tool == AV_PENCIL) {
        float lx = g_dr.pts[(g_dr.n - 1) * 2] * w, ly = g_dr.pts[(g_dr.n - 1) * 2 + 1] * h;
        if (hypotf(fx * w - lx, fy * h - ly) < 1.5f * app->ui_scale) return;
        float pr = platform_pen_pressure();
        stroke_push(fx, fy, pr >= 0.0f ? pr : 1.0f);
    } else if (g_dr.n >= 2) { // line and arrow: the second point follows
        g_dr.pts[2] = fx, g_dr.pts[3] = fy;
    }
}

void ui_av_draw_end(App* app, bool confirm) {
    if (!g_dr.stroking) return;
    g_dr.stroking = false;
    if (g_dr.erasing) {
        if (g_dr.erased) undo_push(app, N_("Apagar desenho 2D"));
        return;
    }
    if (!confirm || g_dr.n < 1) return;
    if (g_dr.tool != AV_PENCIL && g_dr.n >= 2 && hypotf(g_dr.pts[2] - g_dr.pts[0], g_dr.pts[3] - g_dr.pts[1]) < 1e-4f) return; // a click
    Drawover* d = drawover_get(app, true);
    if (!d) return;
    int key = drawover_key_for_drawing(d, d->layer_active, app->scene.frame_current, g_dr.hold);
    int kind = g_dr.tool == AV_LINE ? DRAW_LINE : g_dr.tool == AV_ARROW ? DRAW_ARROW : DRAW_FREEHAND;
    float width = g_dr.width_px / 1080.0f;
    if (key >= 0 && drawover_stroke_add(d, key, kind, g_dr.st_space, g_dr.color, width, g_dr.pts, g_dr.has_pressure ? g_dr.prs : NULL,
                                        kind == DRAW_FREEHAND ? g_dr.n : 2, NULL) >= 0)
        undo_push(app, N_("Desenho 2D"));
}

bool ui_av_draw_text(App* app, float mx, float my, const char* text) {
    if (!text || !text[0]) return false;
    Drawover* d = drawover_get(app, true);
    if (!d || !layer_editable(app, d)) return false;
    int space = effective_space(app, g_dr.space);
    float x0, y0, w, h;
    space_rect(app, space, &x0, &y0, &w, &h);
    float p[2] = { (mx - x0) / w, (my - y0) / h };
    int key = drawover_key_for_drawing(d, d->layer_active, app->scene.frame_current, g_dr.hold);
    // the text's height: 6 times the line's width (24 px of a 1080 frame by default)
    if (key < 0 || drawover_stroke_add(d, key, DRAW_TEXT, space, g_dr.color, g_dr.width_px * 6.0f / 1080.0f, p, NULL, 1, text) < 0) return false;
    undo_push(app, N_("Texto 2D"));
    return true;
}

bool ui_av_draw_input(App* app, float mx, float my, bool hover) {
    if (!g_dr.armed) return false;
    if (g_dr.stroking) {
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) ui_av_draw_end(app, false);
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) ui_av_draw_end(app, true);
        else ui_av_draw_update(app, mx, my);
        return true;
    }
    if (g_dr.text_open) return hover && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    if (!hover) return false;
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        ui_av_draw_arm(app, false);
        return true;
    }
    // navigation (middle button, Alt) stays the view's; the left button draws
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !igGetIO_Nil()->KeyAlt) return ui_av_draw_begin(app, mx, my);
    return false;
}

// --- Drawing the strokes over the view ---------------------------------------------------------------------------------

typedef struct DrawCtx {
    App* app;
    ImDrawList* dl;
    float tint[3]; // onion: the color replaced (alpha < 0 none)
    bool tinted;
    float alpha;
} DrawCtx;

static void draw_stroke_view(const DrawStroke* st, float opacity, void* user) {
    DrawCtx* c = user;
    float x0, y0, w, h;
    space_rect(c->app, st->space, &x0, &y0, &w, &h);
    float a = st->color[3] * opacity * c->alpha;
    ImU32 col = c->tinted ? igColorConvertFloat4ToU32(V4(c->tint[0], c->tint[1], c->tint[2], a))
                          : igColorConvertFloat4ToU32(V4(st->color[0], st->color[1], st->color[2], a));
    float th = fmaxf(st->width * h, 1.0f);
    g_dr.drawn++;
    if (st->kind == DRAW_TEXT) {
        ImDrawList_AddText_FontPtr(c->dl, igGetFont(), fmaxf(st->width * h, 6.0f), V2(x0 + st->pts[0] * w, y0 + st->pts[1] * h), col, st->text,
                                   NULL, 0.0f, NULL);
        return;
    }
    for (int i = 0; i + 1 < st->count; i++) {
        float pa = st->pressure ? fmaxf(st->pressure[i], 0.1f) : 1.0f;
        ImDrawList_AddLine(c->dl, V2(x0 + st->pts[i * 2] * w, y0 + st->pts[i * 2 + 1] * h), V2(x0 + st->pts[i * 2 + 2] * w, y0 + st->pts[i * 2 + 3] * h),
                           col, th * pa);
        if (th * pa > 3.0f) ImDrawList_AddCircleFilled(c->dl, V2(x0 + st->pts[i * 2 + 2] * w, y0 + st->pts[i * 2 + 3] * h), th * pa * 0.5f, col, 10);
    }
    if (st->count == 1) ImDrawList_AddCircleFilled(c->dl, V2(x0 + st->pts[0] * w, y0 + st->pts[1] * h), th * 0.5f, col, 10);
    if (st->kind == DRAW_ARROW && st->count >= 2) {
        float ax = x0 + st->pts[0] * w, ay = y0 + st->pts[1] * h, bx = x0 + st->pts[2] * w, by = y0 + st->pts[3] * h;
        float dx = bx - ax, dy = by - ay, len = hypotf(dx, dy);
        if (len > 1e-3f) {
            dx /= len, dy /= len;
            float hl = fminf(len * 0.35f, fmaxf(th * 6.0f, 12.0f));
            for (int s = -1; s <= 1; s += 2) {
                float cs = 0.866f, sn = 0.5f * (float)s;
                float hx = -(dx * cs - dy * sn), hy = -(dx * sn + dy * cs);
                ImDrawList_AddLine(c->dl, V2(bx, by), V2(bx + hx * hl, by + hy * hl), col, th);
            }
        }
    }
}

static void draw_key_strokes(DrawCtx* c, const Drawover* d, int layer, int frame) {
    for (int i = 0; i < d->stroke_count; i++)
        if (d->strokes[i].layer == layer && d->strokes[i].frame == frame) draw_stroke_view(&d->strokes[i], d->layers[layer].opacity, c);
}

static void draw_drawover(App* app, ImDrawList* dl) {
    const Drawover* d = app->scene.drawover;
    int cur = app->scene.frame_current;
    DrawCtx c = { app, dl, { 0 }, false, 1.0f };
    if (d && d->onion) { // the neighboring drawings, faded: red before, green after (the onion skin's colors)
        const GhostUi* gu = ui_av_ghost_settings();
        for (int l = 0; l < d->layer_count; l++) {
            if (d->layers[l].hide) continue;
            int vis = drawover_key_visible(d, l, cur);
            int from = vis >= 0 ? d->keys[vis].frame : cur;
            int fr[8];
            int nb = drawover_key_neighbors(d, l, vis >= 0 ? from : cur + 1, -1, fr, d->onion_before < 8 ? d->onion_before : 8);
            for (int k = 0; k < nb; k++) {
                c.tinted = true;
                memcpy(c.tint, gu->color_before, sizeof c.tint);
                c.alpha = 0.35f / (float)(k + 1);
                draw_key_strokes(&c, d, l, fr[k]);
            }
            int na = drawover_key_neighbors(d, l, vis >= 0 ? from : cur, 1, fr, d->onion_after < 8 ? d->onion_after : 8);
            for (int k = 0; k < na; k++) {
                c.tinted = true;
                memcpy(c.tint, gu->color_after, sizeof c.tint);
                c.alpha = 0.35f / (float)(k + 1);
                draw_key_strokes(&c, d, l, fr[k]);
            }
        }
    }
    c.tinted = false;
    c.alpha = 1.0f;
    if (d) drawover_each_visible(d, cur, draw_stroke_view, &c);
    // the stroke being drawn
    if (g_dr.stroking && !g_dr.erasing && g_dr.n >= 1) {
        DrawStroke st;
        memset(&st, 0, sizeof st);
        st.kind = (uint8_t)(g_dr.tool == AV_LINE ? DRAW_LINE : g_dr.tool == AV_ARROW ? DRAW_ARROW : DRAW_FREEHAND);
        st.space = (uint8_t)g_dr.st_space;
        memcpy(st.color, g_dr.color, sizeof st.color);
        st.width = g_dr.width_px / 1080.0f;
        st.count = st.kind == DRAW_FREEHAND ? g_dr.n : 2;
        st.pts = g_dr.pts;
        st.pressure = g_dr.has_pressure ? g_dr.prs : NULL;
        draw_stroke_view(&st, 1.0f, &c);
    }
    // the eraser's circle
    if (g_dr.armed && g_dr.tool == AV_ERASER) {
        ImGuiIO* io = igGetIO_Nil();
        if (view3d_contains(&app->view, io->MousePos.x, io->MousePos.y))
            ImDrawList_AddCircle(dl, io->MousePos, g_dr.eraser_px * app->ui_scale, COL32(255, 255, 255, 200), 32, 1.5f * app->ui_scale);
    }
}

// =====================================================================================================================
// Ghosting (the onion skin's ghosts, moved here from ui_rig.c and extended: colors and opacity per side, a range, only
// keyed frames, several objects; mesh ghosts reuse the frames already built and the playback cache)
// =====================================================================================================================

static GhostUi g_gu = { .mode = GHOST_STEP, .range_start = 1, .range_end = 250, .color_before = { 1.0f, 0.35f, 0.3f },
                        .color_after = { 0.35f, 1.0f, 0.45f }, .opacity_before = 1.0f, .opacity_after = 1.0f };

GhostUi* ui_av_ghost_settings(void) { return &g_gu; }

void ui_av_ghost_clear_targets(void) { g_gu.target_count = 0; }

void ui_av_ghost_add_selected(App* app) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count && g_gu.target_count < 8; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || (o->type != OBJ_ARMATURE && o->type != OBJ_MESH)) continue;
        bool dup = false;
        for (int k = 0; k < g_gu.target_count; k++) dup = dup || g_gu.targets[k] == i;
        if (!dup) g_gu.targets[g_gu.target_count++] = i;
    }
}

static GhostSettings ghost_settings(App* app) {
    GhostSettings g;
    memset(&g, 0, sizeof g);
    g.mode = g_gu.mode;
    g.only_keys = app->onion_keys;
    g.before = app->onion_before, g.after = app->onion_after, g.step = app->onion_step;
    g.range_start = g_gu.range_start, g.range_end = g_gu.range_end;
    return g;
}
static bool settings_same(const GhostSettings* a, const GhostSettings* b) {
    return a->mode == b->mode && a->only_keys == b->only_keys && a->before == b->before && a->after == b->after && a->step == b->step &&
           a->range_start == b->range_start && a->range_end == b->range_end;
}

// The objects that get ghosts this frame: the targets, else the posed armature / the active object.
static int ghost_targets(App* app, int* out) {
    Scene* s = &app->scene;
    int n = 0;
    for (int k = 0; k < g_gu.target_count; k++) {
        int i = g_gu.targets[k];
        if (i >= 0 && i < s->object_count && (s->objects[i].type == OBJ_ARMATURE || s->objects[i].type == OBJ_MESH)) out[n++] = i;
    }
    if (n) return n;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj >= 0 && obj < s->object_count && (s->objects[obj].type == OBJ_ARMATURE || s->objects[obj].type == OBJ_MESH)) out[n++] = obj;
    return n;
}

#define AV_MAX_GHOSTS 64
typedef struct BoneGhosts {
    int object;
    unsigned serial;
    int frame;
    GhostSettings gs;
    bool valid;
    int count, bones;
    float offset[AV_MAX_GHOSTS];
    vec3* seg;
} BoneGhosts;
typedef struct MeshGhostSet {
    int object;
    unsigned serial;
    bool valid;
    int frame;
    GhostSettings gs;
    int count;
    int frames[AV_MAX_GHOSTS];
    float offset[AV_MAX_GHOSTS];
    MeshGhost g[AV_MAX_GHOSTS]; // by frame; reused while the edits stay
    int stride;
} MeshGhostSet;
static BoneGhosts s_bg[8];
static MeshGhostSet s_mg[8];
static int s_mesh_ghost_drawn, s_mesh_ghost_tris, s_bone_ghosts_drawn;

void ui_mesh_ghost_stats(int* ghosts, int* tris) {
    *ghosts = s_mesh_ghost_drawn;
    *tris = s_mesh_ghost_tris;
}
int ui_av_bone_ghosts_drawn(void) { return s_bone_ghosts_drawn; }

static bool things_move(App* app) { return app->playing || app->view.modal != MODAL_NONE || app->pose_slider || app_trail_dragging(app); }

static void bone_ghosts_update(App* app, BoneGhosts* g, int object) {
    Scene* s = &app->scene;
    GhostSettings gs = ghost_settings(app);
    if (g->valid && g->object == object && g->serial == app->edit_serial && g->frame == s->frame_current && settings_same(&g->gs, &gs)) return;
    if (g->valid && g->object == object && things_move(app)) return; // keep the old ghosts while things move
    Armature* a = anim_object_armature(s, object);
    free(g->seg);
    memset(g, 0, sizeof *g);
    g->valid = true;
    g->object = object;
    g->serial = app->edit_serial;
    g->frame = s->frame_current;
    g->gs = gs;
    if (!a || s->objects[object].type != OBJ_ARMATURE) return;
    int frames[AV_MAX_GHOSTS];
    int n = ghost_frames_compute(s, object, &gs, s->frame_current, frames, g->offset, AV_MAX_GHOSTS);
    if (!n) return;
    int nb = a->bone_count;
    g->seg = malloc(sizeof *g->seg * 2 * (size_t)nb * (size_t)n);
    if (!g->seg) return;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return;
    for (int i = 0; i < n; i++) {
        anim_evaluate_scene(s, (float)frames[i]);
        scene_update_world(s);
        mat4 m = object_matrix(&s->objects[object]);
        for (int b = 0; b < nb; b++) {
            g->seg[(i * nb + b) * 2] = mat4_mul_point(m, bone_pose_head(&a->bones[b]));
            g->seg[(i * nb + b) * 2 + 1] = mat4_mul_point(m, bone_pose_tail(&a->bones[b]));
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    g->count = n;
    g->bones = nb;
}

static void mesh_ghosts_update(App* app, MeshGhostSet* c, int object) {
    Scene* s = &app->scene;
    GhostSettings gs = ghost_settings(app);
    if (c->valid && c->object == object && c->serial == app->edit_serial && c->frame == s->frame_current && settings_same(&c->gs, &gs)) return;
    if (c->valid && c->object == object && things_move(app)) return;
    int frames[AV_MAX_GHOSTS];
    float offs[AV_MAX_GHOSTS];
    int n = ghost_frames_compute(s, object, &gs, s->frame_current, frames, offs, AV_MAX_GHOSTS);
    bool reuse = c->valid && c->object == object && c->serial == app->edit_serial; // the same edits: frames built stay
    MeshGhost keep[AV_MAX_GHOSTS];
    int nkeep = 0;
    memset(keep, 0, sizeof keep);
    for (int i = 0; i < c->count; i++) {
        bool wanted = false;
        for (int k = 0; k < n && reuse; k++) wanted = wanted || frames[k] == c->g[i].frame;
        if (wanted) keep[nkeep++] = c->g[i];
        else free(c->g[i].tri);
    }
    c->valid = true;
    c->object = object;
    c->serial = app->edit_serial;
    c->frame = s->frame_current;
    c->gs = gs;
    c->count = 0;
    int missing[AV_MAX_GHOSTS], nm = 0;
    for (int k = 0; k < n; k++) {
        bool have = false;
        for (int i = 0; i < nkeep; i++) have = have || keep[i].frame == frames[k];
        if (!have) missing[nm++] = frames[k];
    }
    MeshGhosts built;
    memset(&built, 0, sizeof built);
    if (nm) {
        // the playback cache (cache-de-reproducao.md): the rig's results remembered per frame serve the ghosts too
        bool memo = app->prefs.cached_playback && !rig_memo_enabled(s);
        if (memo) rig_memo_enable(s, true);
        mesh_ghosts_build(s, object, missing, nm, 20000, skip_deform(app), &built);
        if (memo) rig_memo_enable(s, false);
        c->stride = built.stride;
    }
    for (int k = 0; k < n; k++) {
        MeshGhost gh;
        memset(&gh, 0, sizeof gh);
        bool found = false;
        for (int i = 0; i < nkeep && !found; i++)
            if (keep[i].frame == frames[k]) gh = keep[i], keep[i].tri = NULL, found = true;
        for (int i = 0; i < built.count && !found; i++)
            if (built.ghosts[i].frame == frames[k]) gh = built.ghosts[i], built.ghosts[i].tri = NULL, found = true;
        if (!found) continue;
        c->g[c->count] = gh;
        c->frames[c->count] = frames[k];
        c->offset[c->count] = offs[k];
        c->count++;
    }
    for (int i = 0; i < nkeep; i++) free(keep[i].tri);
    mesh_ghosts_free(&built);
}

static void ghost_color(bool past, float alpha, float shade, ImU32* out) {
    const float* c = past ? g_gu.color_before : g_gu.color_after;
    float a = alpha * (past ? g_gu.opacity_before : g_gu.opacity_after);
    *out = igColorConvertFloat4ToU32(V4(c[0] * shade, c[1] * shade, c[2] * shade, clamp01(a)));
}

static void draw_mesh_ghosts(App* app, ImDrawList* dl, const MeshGhostSet* c) {
    View3D* v = &app->view;
    if (!c->count) return;
    vec3 eye, fwd, eye2, fwd2;
    view3d_ray(v, v->x + v->w * 0.5f, v->y + v->h * 0.5f, &eye, &fwd);
    view3d_ray(v, v->x + v->w * 0.25f, v->y + v->h * 0.25f, &eye2, &fwd2);
    bool ortho = v3_len(v3_sub(fwd, fwd2)) < 1e-5f;
    ImDrawListFlags keepf = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill; // plain triangles: a third of the vertices
    ImDrawList_PushClipRect(dl, V2(v->x, v->y), V2(v->x + v->w, v->y + v->h), true);
    float maxd = 1.0f;
    for (int i = 0; i < c->count; i++) maxd = fmaxf(maxd, fabsf(c->offset[i]));
    for (int i = 0; i < c->count; i++) {
        const MeshGhost* gh = &c->g[i];
        float t = 1.0f - fabsf(c->offset[i]) / (maxd + 1.0f);
        // both sides of the mesh are drawn (no culling: mirrored objects flip their faces), so each takes half
        float alpha = app->onion_opacity * (0.35f + 0.65f * t) * 0.5f;
        bool past = c->offset[i] < 0;
        for (int k = 0; k < gh->tri_count; k++) {
            const vec3* p = &gh->tri[k * 3];
            float x0, y0, x1, y1, x2, y2;
            if (!view3d_project(v, p[0], &x0, &y0) || !view3d_project(v, p[1], &x1, &y1) || !view3d_project(v, p[2], &x2, &y2)) continue;
            vec3 nrm = v3_norm(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0])));
            vec3 dir = ortho ? fwd : v3_norm(v3_sub(p[0], eye));
            ImU32 col;
            ghost_color(past, alpha, 0.45f + 0.55f * fabsf(v3_dot(nrm, dir)), &col);
            ImDrawList_AddTriangleFilled(dl, V2(x0, y0), V2(x1, y1), V2(x2, y2), col);
            s_mesh_ghost_tris++;
        }
        s_mesh_ghost_drawn++;
    }
    ImDrawList_PopClipRect(dl);
    dl->Flags = keepf;
}

static void draw_ghosts(App* app, ImDrawList* dl) {
    s_mesh_ghost_drawn = s_mesh_ghost_tris = s_bone_ghosts_drawn = 0;
    if (!app->onion_on) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    int targets[8];
    int nt = ghost_targets(app, targets);
    if (app->onion_mesh) // under the bone ghosts
        for (int t = 0; t < nt; t++) {
            mesh_ghosts_update(app, &s_mg[t], targets[t]);
            draw_mesh_ghosts(app, dl, &s_mg[t]);
        }
    for (int t = 0; t < nt; t++) {
        if (app->scene.objects[targets[t]].type != OBJ_ARMATURE) continue;
        BoneGhosts* g = &s_bg[t];
        bone_ghosts_update(app, g, targets[t]);
        float maxd = 1.0f;
        for (int i = 0; i < g->count; i++) maxd = fmaxf(maxd, fabsf(g->offset[i]));
        for (int i = 0; i < g->count; i++) {
            float tt = 1.0f - fabsf(g->offset[i]) / (maxd + 1.0f);
            ImU32 col;
            ghost_color(g->offset[i] < 0, app->onion_opacity * (0.35f + 0.65f * tt), 1.0f, &col);
            for (int b = 0; b < g->bones; b++) {
                float x0, y0, x1, y1;
                if (!view3d_project(v, g->seg[(i * g->bones + b) * 2], &x0, &y0) || !view3d_project(v, g->seg[(i * g->bones + b) * 2 + 1], &x1, &y1))
                    continue;
                ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), col, 2.5f * sc);
                ImDrawList_AddCircleFilled(dl, V2(x0, y0), 2.5f * sc, col, 8);
            }
            s_bone_ghosts_drawn++;
        }
    }
}

// =====================================================================================================================
// Arc tracker: the path of a vertex of the deformed mesh
// =====================================================================================================================

typedef struct ArcDrag {
    int frame, target, bone, layer;
    vec3 start, drv_start, plane_n;
    float dx, dy;
    bool had_action, moved;
    Action saved;
} ArcDrag;

static struct {
    bool on, picking;
    int object, vertex;
    // cache
    bool valid;
    unsigned serial;
    int f0, f1, cobj, cvert;
    vec3* pts;
    uint8_t* keyed;
    int target, bone;
    int drawn;
    ArcDrag* drag;
} g_arc = { .object = -1, .vertex = -1 };

bool ui_av_arc_on(void) { return g_arc.on; }
bool ui_av_arc_picking(void) { return g_arc.picking; }
int ui_av_arc_points(void) { return g_arc.drawn; }
bool ui_av_arc_dragging(void) { return g_arc.drag != NULL; }

void ui_av_arc_set(App* app, bool on, int object, int vertex) {
    g_arc.on = on;
    g_arc.object = object;
    g_arc.vertex = vertex;
    g_arc.picking = on && object < 0;
    g_arc.valid = false;
    if (g_arc.picking) app_set_status(app, TR("Rastreador de arcos: clique num ponto da malha para seguir aquele vértice"));
}

static void arc_range(App* app, int* f0, int* f1) {
    Scene* s = &app->scene;
    if (app->paths_before > 0 || app->paths_after > 0) {
        *f0 = s->frame_current - app->paths_before;
        *f1 = s->frame_current + app->paths_after;
    } else {
        *f0 = s->frame_start;
        *f1 = s->frame_end;
    }
    if (*f1 - *f0 > 2000) *f1 = *f0 + 2000;
}

static void arc_update(App* app) {
    Scene* s = &app->scene;
    int f0, f1;
    arc_range(app, &f0, &f1);
    if (g_arc.valid && g_arc.serial == app->edit_serial && g_arc.f0 == f0 && g_arc.f1 == f1 && g_arc.cobj == g_arc.object && g_arc.cvert == g_arc.vertex)
        return;
    if (g_arc.valid && (app->playing || app->view.modal != MODAL_NONE) && !g_arc.drag) return;
    free(g_arc.pts);
    free(g_arc.keyed);
    g_arc.pts = NULL;
    g_arc.keyed = NULL;
    g_arc.valid = true;
    g_arc.serial = app->edit_serial;
    g_arc.f0 = f0, g_arc.f1 = f1, g_arc.cobj = g_arc.object, g_arc.cvert = g_arc.vertex;
    int n = f1 - f0 + 1;
    if (g_arc.object < 0 || g_arc.vertex < 0 || n <= 0) return;
    g_arc.pts = malloc(sizeof *g_arc.pts * (size_t)n);
    g_arc.keyed = calloc((size_t)n, 1);
    if (!g_arc.pts || !g_arc.keyed || !arc_vertex_track(s, g_arc.object, g_arc.vertex, f0, f1, skip_deform(app), g_arc.pts)) {
        free(g_arc.pts);
        free(g_arc.keyed);
        g_arc.pts = NULL;
        g_arc.keyed = NULL;
        return;
    }
    if (!arc_vertex_driver(s, g_arc.object, g_arc.vertex, &g_arc.target, &g_arc.bone)) g_arc.target = g_arc.object, g_arc.bone = -1;
    int frames[512];
    for (int l = 0; l < s->layer_count; l++) {
        int nk = trail_keyed_frames(s, g_arc.target, g_arc.bone, l, frames, 512);
        for (int k = 0; k < nk; k++)
            if (frames[k] >= f0 && frames[k] <= f1) g_arc.keyed[frames[k] - f0] = 1;
    }
}

// The visible mesh objects a click can pick a vertex of: the selected meshes, those the posed / active armature
// deforms, or every visible mesh.
bool ui_av_arc_pick_at(App* app, float mx, float my) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    float best = 14.0f * app->ui_scale, best_depth = 1e30f;
    int bo = -1, bv = -1;
    vec3 eye, fwd;
    view3d_ray(v, mx, my, &eye, &fwd);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || o->hide) continue;
        const Mesh* m = object_eval_mesh(s, o);
        if (!m) continue;
        mat4 w = object_matrix(o);
        for (uint32_t k = 0; k < m->vert_count; k++) {
            vec3 p = mat4_mul_point(w, m->co[k]);
            float sx, sy;
            if (!view3d_project(v, p, &sx, &sy)) continue;
            float d = hypotf(sx - mx, sy - my);
            if (d > best + 3.0f * app->ui_scale) continue;
            float depth = v3_dot(v3_sub(p, eye), fwd);
            // the nearest to the camera among the close ones (the front of the mesh), then the nearest on screen
            if (d < best - 3.0f * app->ui_scale || depth < best_depth) {
                best = fminf(best, d);
                best_depth = depth;
                bo = i, bv = (int)k;
            }
        }
    }
    if (bo < 0) return false;
    g_arc.object = bo;
    g_arc.vertex = bv;
    g_arc.picking = false;
    g_arc.on = true;
    g_arc.valid = false;
    app_set_status(app, TR("Rastreador de arcos: vértice %d de %s"), bv, s->objects[bo].name);
    return true;
}

static bool arc_pick_key(App* app, float mx, float my, int* frame) {
    if (!g_arc.pts) return false;
    float best = 9.0f * app->ui_scale;
    bool hit = false;
    for (int i = 0; i <= g_arc.f1 - g_arc.f0; i++) {
        if (!g_arc.keyed[i]) continue;
        float sx, sy;
        if (!view3d_project(&app->view, g_arc.pts[i], &sx, &sy)) continue;
        float d = hypotf(sx - mx, sy - my);
        if (d > best) continue;
        best = d;
        *frame = g_arc.f0 + i;
        hit = true;
    }
    return hit;
}

bool ui_av_arc_drag_begin(App* app, float mx, float my) {
    if (!g_arc.on || g_arc.drag) return false;
    arc_update(app);
    int frame;
    if (!arc_pick_key(app, mx, my, &frame)) return false;
    Scene* s = &app->scene;
    if (s->layers[s->layer_active].lock) {
        app_set_status(app, TR("A camada '%s' está travada"), s->layers[s->layer_active].name);
        return true;
    }
    ArcDrag* d = calloc(1, sizeof *d);
    if (!d) return false;
    d->frame = frame;
    d->target = g_arc.target, d->bone = g_arc.bone;
    d->layer = s->layer_active;
    d->start = g_arc.pts[frame - g_arc.f0];
    AnimStateSave st;
    if (anim_state_save(s, &st)) {
        anim_evaluate_scene(s, (float)frame);
        scene_update_world(s);
        d->drv_start = motion_trail_point(s, d->target, d->bone);
        anim_evaluate_scene(s, (float)s->frame_current);
        anim_state_restore(s, &st);
    }
    vec3 o0, d0;
    view3d_ray(&app->view, app->view.x + app->view.w * 0.5f, app->view.y + app->view.h * 0.5f, &o0, &d0);
    d->plane_n = v3_norm(d0);
    float sx = mx, sy = my;
    view3d_project(&app->view, d->start, &sx, &sy);
    d->dx = mx - sx, d->dy = my - sy;
    const Action* act = anim_object_action(s, d->target, d->layer, false);
    d->had_action = act != NULL && action_copy(&d->saved, act);
    g_arc.drag = d;
    return true;
}

void ui_av_arc_drag_update(App* app, float mx, float my) {
    ArcDrag* d = g_arc.drag;
    if (!d) return;
    vec3 ro, rd;
    view3d_ray(&app->view, mx - d->dx, my - d->dy, &ro, &rd);
    float den = v3_dot(rd, d->plane_n);
    if (fabsf(den) < 1e-6f) return;
    float t = v3_dot(v3_sub(d->start, ro), d->plane_n) / den;
    vec3 world = v3(ro.x + rd.x * t, ro.y + rd.y * t, ro.z + rd.z * t);
    vec3 delta = v3_sub(world, d->start);
    if (motion_trail_move_key(&app->scene, d->target, d->bone, d->frame, v3_add(d->drv_start, delta), d->layer) == TRAIL_MOVE_NONE) return;
    d->moved = true;
    g_arc.valid = false;
    app_motion_paths_invalidate(app);
    app_anim_changed(app);
}

void ui_av_arc_drag_end(App* app, bool confirm) {
    ArcDrag* d = g_arc.drag;
    if (!d) return;
    Scene* s = &app->scene;
    g_arc.drag = NULL;
    if (confirm && d->moved) {
        if (d->had_action) action_free(&d->saved);
        undo_push(app, N_("Mover ponto do arco"));
        app_set_status(app, TR("Arco: key do quadro %d alterada"), d->frame);
    } else if (d->moved) {
        Action* act = anim_object_action(s, d->target, d->layer, false);
        if (act && d->had_action) {
            uint32_t rev = act->revision;
            action_free(act);
            *act = d->saved;
            act->revision = rev;
            action_touch(act);
        } else if (act) {
            while (act->curve_count) action_remove_curve(act, act->curve_count - 1);
            action_touch(act);
        }
        app_anim_changed(app);
    } else if (d->had_action) {
        action_free(&d->saved);
    }
    g_arc.valid = false;
    free(d);
}

static void draw_arc(App* app, ImDrawList* dl) {
    g_arc.drawn = 0;
    if (!g_arc.on || g_arc.object < 0) return;
    if (g_arc.object >= app->scene.object_count) {
        g_arc.object = -1;
        return;
    }
    arc_update(app);
    if (!g_arc.pts) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    int cur = app->scene.frame_current;
    int n = g_arc.f1 - g_arc.f0 + 1;
    float px = 0, py = 0;
    bool has_prev = false;
    for (int i = 0; i < n; i++) {
        float sx, sy;
        if (!view3d_project(v, g_arc.pts[i], &sx, &sy)) {
            has_prev = false;
            continue;
        }
        int f = g_arc.f0 + i;
        const float* c = f < cur ? g_gu.color_before : g_gu.color_after;
        ImU32 lc = igColorConvertFloat4ToU32(V4(c[0], c[1], c[2], 0.85f));
        if (has_prev) ImDrawList_AddLine(dl, V2(px, py), V2(sx, sy), lc, 2.0f * sc);
        // a tick across the path at every frame: the spacing reads at a glance (close ticks: slow, far apart: fast)
        float tx = 0, ty = 0;
        float nx = 0, ny = 0;
        if (i + 1 < n && view3d_project(v, g_arc.pts[i + 1], &tx, &ty)) nx = ty - sy, ny = -(tx - sx);
        else if (has_prev) nx = sy - py, ny = -(sx - px);
        float nl = hypotf(nx, ny);
        if (nl > 1e-3f) {
            nx /= nl, ny /= nl;
            float tl = (g_arc.keyed[i] ? 7.0f : 4.5f) * sc;
            ImDrawList_AddLine(dl, V2(sx - nx * tl, sy - ny * tl), V2(sx + nx * tl, sy + ny * tl), g_arc.keyed[i] ? COL32(255, 210, 90, 255) : lc,
                               (g_arc.keyed[i] ? 2.0f : 1.2f) * sc);
        }
        if (f == cur) ImDrawList_AddCircleFilled(dl, V2(sx, sy), 5.0f * sc, COL32(255, 255, 255, 255), 14);
        if (g_arc.keyed[i]) {
            ImDrawList_AddCircleFilled(dl, V2(sx, sy), 4.0f * sc, COL32(255, 210, 90, 255), 12);
            char lbl[16];
            snprintf(lbl, sizeof lbl, "%d", f);
            ImDrawList_AddText_Vec2(dl, V2(sx + 6 * sc, sy - 15 * sc), COL32(255, 220, 140, 220), lbl, NULL);
        }
        px = sx, py = sy;
        has_prev = true;
        g_arc.drawn++;
    }
    if (g_arc.drag) {
        float sx, sy;
        if (view3d_project(v, g_arc.pts[g_arc.drag->frame - g_arc.f0], &sx, &sy))
            ImDrawList_AddCircle(dl, V2(sx, sy), 8.0f * sc, COL32(255, 255, 255, 255), 16, 1.5f * sc);
    }
}

// =====================================================================================================================
// Spacing chart
// =====================================================================================================================

static struct {
    bool open;
    int rows;
    // the drag of a mark
    bool dragging;
    Action* act;
    int curve, key;
    float frame;
    FCurve saved;
    bool changed;
} g_sp;

bool* ui_av_spacing_open(void) { return &g_sp.open; }
int ui_av_spacing_rows(void) { return g_sp.rows; }

typedef struct SpRow {
    Action* act;
    int curve, key;
    int object, bone;
} SpRow;
typedef struct SpCollect {
    SpRow rows[16];
    int n;
} SpCollect;

static void sp_collect(Scene* s, const AnimCurveRef* r, void* user) {
    (void)s;
    SpCollect* c = user;
    FCurve* fc = r->curve;
    if (fc->lock || fc->mute) return;
    for (int k = 0; k + 1 < fc->count && c->n < 16; k++) {
        if (!(fc->keys[k].select)) continue;
        if (fabsf(fc->keys[k + 1].value - fc->keys[k].value) < 1e-7f || fc->keys[k + 1].frame - fc->keys[k].frame < 2.0f) continue;
        SpRow* row = &c->rows[c->n++];
        row->act = r->action;
        row->curve = (int)(fc - r->action->curves);
        row->key = k;
        row->object = r->object;
        row->bone = r->bone;
    }
}

static void channel_label(const Scene* s, const SpRow* r, char* out, size_t cap) {
    const FCurve* fc = &r->act->curves[r->curve];
    static const char* const axes = "XYZXYZXYZW";
    const char* what = fc->channel <= CH_LOC_Z ? TR("Posição") : fc->channel <= CH_ROT_Z || fc->channel == CH_ROT_W ? TR("Rotação")
                     : fc->channel <= CH_SCALE_Z ? TR("Escala") : fc->prop;
    char axis[2] = { fc->channel < CH_PROP ? axes[fc->channel] : 0, 0 };
    snprintf(out, cap, "%s: %s %s", fc->bone[0] ? fc->bone : s->objects[r->object].name, what, axis);
}

void ui_av_spacing_window(App* app) {
    if (!g_sp.open) return;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(520 * sc, 0), ImGuiCond_Appearing);
    bool open = true;
    if (!igBegin(TR_ID("Gráfico de espaçamento"), &open, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        igEnd();
        g_sp.open = open;
        return;
    }
    g_sp.open = open;
    igTextWrapped(TR("Entre cada key selecionada e a seguinte: uma marca por quadro, posta onde o valor está no caminho. Marcas juntas = "
                     "devagar (ease), separadas = rápido. Arraste uma marca para mudar o espaçamento (as alças da curva)."));
    AnimFilter f = anim_filter_timeline(s);
    f.layer = s->layer_active;
    SpCollect col;
    col.n = 0;
    anim_each_curve(s, &f, sp_collect, &col);
    g_sp.rows = col.n;
    if (!col.n) igTextDisabled(TR("Selecione keys (Graph Editor, Dope Sheet ou linha do tempo) que tenham uma key depois."));
    // presets for every row
    if (col.n) {
        static const struct { const char* name; float eo, ei; const char* tip; } presets[] = {
            { N_("Linear"), 0.0f, 0.0f, N_("Espaçamento igual: velocidade constante") },
            { N_("Ease in/out"), 1.0f, 1.0f, N_("Sai devagar e chega devagar (slow in / slow out)") },
            { N_("Ease out"), 1.0f, 0.0f, N_("Sai devagar da primeira key e chega rápido") },
            { N_("Ease in"), 0.0f, 1.0f, N_("Sai rápido e chega devagar na segunda key") },
            { N_("Forte"), 2.0f, 2.0f, N_("Ease forte nas duas pontas: quase tudo acontece no meio") },
        };
        for (int p = 0; p < 5; p++) {
            if (p) igSameLine(0, 4 * sc);
            if (igButton(TR(presets[p].name), V2(0, 0))) {
                for (int r = 0; r < col.n; r++) spacing_set_ease(&col.rows[r].act->curves[col.rows[r].curve], col.rows[r].key, presets[p].eo, presets[p].ei);
                for (int r = 0; r < col.n; r++) action_touch(col.rows[r].act);
                app_anim_changed(app);
                undo_push(app, N_("Espaçamento"));
            }
            igSetItemTooltip("%s", TR(presets[p].tip));
        }
    }
    ImDrawList* dl = igGetWindowDrawList();
    ImGuiIO* io = igGetIO_Nil();
    float avail = igGetContentRegionAvail().x;
    float label_w = 150 * sc, bar_w = fmaxf(avail - label_w - 10 * sc, 120 * sc), row_h = 34 * sc;
    for (int r = 0; r < col.n; r++) {
        SpRow* row = &col.rows[r];
        FCurve* fc = &row->act->curves[row->curve];
        char lbl[96];
        channel_label(s, row, lbl, sizeof lbl);
        ImVec2_c p = igGetCursorScreenPos();
        igPushID_Int(r);
        igTextUnformatted(lbl, NULL);
        char fr[48];
        snprintf(fr, sizeof fr, TR("quadros %g a %g"), fc->keys[row->key].frame, fc->keys[row->key + 1].frame);
        ImDrawList_AddText_Vec2(dl, V2(p.x, p.y + igGetTextLineHeight()), COL32(160, 160, 160, 255), fr, NULL);
        float bx0 = p.x + label_w, bx1 = bx0 + bar_w, by = p.y + row_h * 0.5f;
        igSetCursorScreenPos(V2(bx0, p.y));
        igInvisibleButton("##bar", V2(bar_w, row_h), 0);
        bool active = igIsItemActive();
        // the chart: a line between the keys, the keys as diamonds, a tick per in-between frame at its place
        ImDrawList_AddLine(dl, V2(bx0, by), V2(bx1, by), COL32(120, 120, 120, 255), 1.5f * sc);
        for (int e = 0; e < 2; e++) {
            float x = e ? bx1 : bx0, k = 5 * sc;
            ImDrawList_AddQuadFilled(dl, V2(x, by - k), V2(x + k, by), V2(x, by + k), V2(x - k, by), COL32(255, 210, 90, 255));
        }
        float frames[256], u[256];
        int n = spacing_marks(fc, row->key, frames, u, 256);
        int hot = -1;
        float hot_d = 8 * sc;
        for (int i = 0; i < n; i++) {
            float x = bx0 + clamp01(u[i]) * (bx1 - bx0);
            float d = fabsf(io->MousePos.x - x);
            if (igIsItemHovered(0) && d < hot_d) hot_d = d, hot = i;
        }
        bool this_drag = g_sp.dragging && g_sp.act == row->act && g_sp.curve == row->curve && g_sp.key == row->key;
        for (int i = 0; i < n; i++) {
            float x = bx0 + clamp01(u[i]) * (bx1 - bx0);
            bool sel = (this_drag && frames[i] == g_sp.frame) || (!g_sp.dragging && i == hot);
            ImU32 c = sel ? COL32(255, 255, 255, 255) : COL32(140, 210, 255, 255);
            ImDrawList_AddLine(dl, V2(x, by - (sel ? 11 : 8) * sc), V2(x, by + (sel ? 11 : 8) * sc), c, (sel ? 2.5f : 1.8f) * sc);
            if (u[i] < -0.001f || u[i] > 1.001f) // overshoot: a small mark outside
                ImDrawList_AddCircleFilled(dl, V2(x, by - 12 * sc), 2.5f * sc, COL32(255, 120, 120, 255), 8);
        }
        if (hot >= 0 && !g_sp.dragging) igSetTooltip(TR("Quadro %g: %.0f%% do caminho (arraste)"), frames[hot], u[hot] * 100.0f);
        // the drag
        if (active && !g_sp.dragging && hot >= 0 && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
            g_sp.dragging = true;
            g_sp.act = row->act, g_sp.curve = row->curve, g_sp.key = row->key, g_sp.frame = frames[hot];
            g_sp.changed = false;
            fcurve_copy(&g_sp.saved, fc);
            this_drag = true;
        }
        if (this_drag && g_sp.dragging) {
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
                g_sp.dragging = false; // cancel: the curve as it was
                fcurve_free(fc);
                *fc = g_sp.saved;
                action_touch(row->act);
                app_anim_changed(app);
            } else if (igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
                float want = (io->MousePos.x - bx0) / (bx1 - bx0);
                want = want < -0.2f ? -0.2f : (want > 1.2f ? 1.2f : want);
                float got = spacing_drag_mark(fc, row->key, g_sp.frame, want);
                if (!isnan(got)) {
                    g_sp.changed = true;
                    action_touch(row->act);
                    app_anim_changed(app);
                    igSetTooltip(TR("Quadro %g: %.0f%% do caminho"), g_sp.frame, got * 100.0f);
                }
            } else {
                g_sp.dragging = false;
                fcurve_free(&g_sp.saved);
                if (g_sp.changed) undo_push(app, N_("Espaçamento"));
            }
        }
        float eo, ei;
        spacing_get_ease(fc, row->key, &eo, &ei);
        char es[64];
        snprintf(es, sizeof es, TR("saída %.1f · chegada %.1f"), eo, ei);
        ImDrawList_AddText_Vec2(dl, V2(bx0, by + 10 * sc), COL32(150, 150, 150, 255), es, NULL);
        igSetCursorScreenPos(V2(p.x, p.y + row_h + 6 * sc));
        igPopID();
    }
    igDummy(V2(1, 1));
    igEnd();
}

// =====================================================================================================================
// Physics help: center of mass, support and the ballistic path of the jumps
// =====================================================================================================================

static struct {
    bool on;
    float tol; // contact tolerance (m)
    // samples of the range, filled a slice per UI frame
    int object;
    unsigned serial;
    int f0, f1, done;
    PhysSample* smp;
    uint8_t* contact;
    float floor_z;
    int jumps[32], njumps;
} g_ph = { .tol = 0.03f, .object = -1 };

bool* ui_av_physics_on(void) { return &g_ph.on; }

static int phys_object(App* app) {
    Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count) return -1;
    const Object* o = &s->objects[obj];
    if (o->type == OBJ_MESH && o->parent >= 0 && s->objects[o->parent].type == OBJ_ARMATURE) return o->parent;
    if (o->type == OBJ_MESH) {
        int arm = object_deform_armature(s, o);
        if (arm >= 0) return arm;
    }
    return o->type == OBJ_ARMATURE || o->type == OBJ_MESH ? obj : -1;
}

// Fills the samples of the range: a few milliseconds per call (the scene comes back as it was). true when all are in.
static bool phys_fill(App* app, double budget) {
    Scene* s = &app->scene;
    int obj = phys_object(app);
    int f0 = s->frame_start, f1 = s->frame_end;
    if (f1 - f0 > 2000) f1 = f0 + 2000;
    if (obj != g_ph.object || g_ph.serial != app->edit_serial || f0 != g_ph.f0 || f1 != g_ph.f1 || !g_ph.smp) {
        if (g_ph.smp && obj == g_ph.object && (app->playing || app->view.modal != MODAL_NONE)) return g_ph.done > g_ph.f1 - g_ph.f0;
        free(g_ph.smp);
        free(g_ph.contact);
        g_ph.smp = NULL;
        g_ph.contact = NULL;
        g_ph.object = obj, g_ph.serial = app->edit_serial, g_ph.f0 = f0, g_ph.f1 = f1, g_ph.done = 0, g_ph.njumps = 0;
        if (obj < 0 || f1 < f0) return false;
        g_ph.smp = calloc((size_t)(f1 - f0 + 1), sizeof *g_ph.smp);
        g_ph.contact = calloc((size_t)(f1 - f0 + 1), 1);
        if (!g_ph.smp || !g_ph.contact) return false;
    }
    int n = f1 - f0 + 1;
    if (g_ph.done >= n) return true;
    if (app->playing || app->view.modal != MODAL_NONE) return false;
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return false;
    double t0 = tl_time_seconds();
    while (g_ph.done < n && tl_time_seconds() - t0 < budget) {
        int f = f0 + g_ph.done;
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, skip_deform(app));
        phys_sample(s, obj, skip_deform(app), &g_ph.smp[g_ph.done]);
        g_ph.done++;
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    scene_evaluate(s, skip_deform(app));
    if (g_ph.done >= n) {
        g_ph.floor_z = phys_contacts(g_ph.smp, n, g_ph.tol, g_ph.contact);
        g_ph.njumps = phys_air_intervals(g_ph.contact, n, f0, g_ph.jumps, 16);
        return true;
    }
    return false;
}

bool ui_av_physics_ready(App* app) { return phys_fill(app, 1e9); }

int ui_av_physics_jumps(App* app, int* out, int cap) {
    if (!phys_fill(app, 1e9)) return 0;
    int n = g_ph.njumps < cap ? g_ph.njumps : cap;
    memcpy(out, g_ph.jumps, sizeof *out * 2 * (size_t)n);
    return n;
}

int ui_av_physics_fix(App* app, int f0, int f1) {
    Scene* s = &app->scene;
    int obj = phys_object(app);
    if (obj < 0) return 0;
    if (s->layers[s->layer_active].lock) {
        app_set_status(app, TR("A camada '%s' está travada"), s->layers[s->layer_active].name);
        return 0;
    }
    int n = phys_fix_trajectory(s, obj, f0, f1, s->layer_active, skip_deform(app));
    if (n > 0) {
        app_anim_changed(app);
        undo_push(app, N_("Corrigir trajetória"));
        app_set_status(app, TR("Trajetória corrigida: o quadril segue a parábola de %d a %d (%d quadros com key)"), f0, f1, n);
    } else {
        app_set_status(app, TR("Nada a corrigir entre os quadros %d e %d"), f0, f1);
    }
    return n;
}

static void dashed(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float th, float dash) {
    float len = hypotf(x1 - x0, y1 - y0);
    int n = (int)(len / dash);
    for (int i = 0; i < n; i += 2) {
        float a = (float)i / (float)n, b = (float)(i + 1) / (float)n;
        ImDrawList_AddLine(dl, V2(x0 + (x1 - x0) * a, y0 + (y1 - y0) * a), V2(x0 + (x1 - x0) * b, y0 + (y1 - y0) * b), c, th);
    }
}

static void draw_physics(App* app, ImDrawList* dl) {
    if (!g_ph.on) return;
    bool ready = phys_fill(app, 0.006);
    if (!g_ph.smp || g_ph.object < 0) return;
    View3D* v = &app->view;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int n = g_ph.f1 - g_ph.f0 + 1;
    // the path of the center of mass
    float px = 0, py = 0;
    bool prev = false;
    for (int i = 0; i < g_ph.done && i < n; i++) {
        float sx, sy;
        if (!view3d_project(v, g_ph.smp[i].com, &sx, &sy)) {
            prev = false;
            continue;
        }
        if (prev) ImDrawList_AddLine(dl, V2(px, py), V2(sx, sy), COL32(230, 230, 230, 110), 1.2f * sc);
        px = sx, py = sy, prev = true;
    }
    // the jumps: the ballistic path (orange, dashed) from take-off to landing
    vec3 g = phys_gravity(s);
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    for (int j = 0; ready && j < g_ph.njumps; j++) {
        int a = g_ph.jumps[j * 2], b = g_ph.jumps[j * 2 + 1];
        vec3 p0 = g_ph.smp[a - g_ph.f0].com, p1 = g_ph.smp[b - g_ph.f0].com;
        float T = (float)(b - a) / fps;
        float qx = 0, qy = 0;
        bool qprev = false;
        for (int k = 0; k <= 32; k++) {
            float t = T * (float)k / 32.0f;
            float sx, sy;
            if (!view3d_project(v, phys_ballistic(p0, p1, T, g, t), &sx, &sy)) {
                qprev = false;
                continue;
            }
            if (qprev && (k % 2)) ImDrawList_AddLine(dl, V2(qx, qy), V2(sx, sy), COL32(255, 150, 40, 230), 2.0f * sc);
            qx = sx, qy = sy, qprev = true;
        }
        // where each frame's center of mass should be: a thin line from it to its place on the parabola
        for (int f = a + 1; f < b; f++) {
            vec3 want = phys_ballistic(p0, p1, T, g, (float)(f - a) / fps);
            float x0, y0, x1, y1;
            if (view3d_project(v, g_ph.smp[f - g_ph.f0].com, &x0, &y0) && view3d_project(v, want, &x1, &y1)) {
                ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), COL32(255, 150, 40, 120), 1.0f * sc);
                ImDrawList_AddCircleFilled(dl, V2(x1, y1), 2.2f * sc, COL32(255, 150, 40, 220), 8);
            }
        }
    }
    // the current frame: the center of mass (the quartered circle), its drop to the floor and the support
    int cf = s->frame_current - g_ph.f0;
    PhysSample now;
    if (cf >= 0 && cf < g_ph.done) now = g_ph.smp[cf];
    else if (!phys_sample(s, g_ph.object, skip_deform(app), &now)) return;
    float cx, cy;
    if (!view3d_project(v, now.com, &cx, &cy)) return;
    float r = 9.0f * sc;
    ImDrawList_AddCircleFilled(dl, V2(cx, cy), r, COL32(250, 250, 250, 230), 24);
    ImDrawList_PathClear(dl);
    ImDrawList_PathLineTo(dl, V2(cx, cy));
    ImDrawList_PathArcTo(dl, V2(cx, cy), r, -1.5708f, 0.0f, 8);
    ImDrawList_PathFillConvex(dl, COL32(30, 30, 30, 240));
    ImDrawList_PathLineTo(dl, V2(cx, cy));
    ImDrawList_PathArcTo(dl, V2(cx, cy), r, 1.5708f, 3.1416f, 8);
    ImDrawList_PathFillConvex(dl, COL32(30, 30, 30, 240));
    ImDrawList_AddCircle(dl, V2(cx, cy), r, COL32(30, 30, 30, 255), 24, 1.5f * sc);
    vec3 drop = v3(now.com.x, now.com.y, ready ? g_ph.floor_z : now.lowest.z);
    float dx = cx, dy = cy, sx, sy;
    if (view3d_project(v, drop, &dx, &dy)) {
        dashed(dl, cx, cy, dx, dy, COL32(250, 250, 250, 160), 1.2f * sc, 5.0f * sc);
        ImDrawList_AddCircle(dl, V2(dx, dy), 4.0f * sc, COL32(250, 250, 250, 200), 12, 1.2f * sc);
    }
    bool contact = cf >= 0 && cf < n && ready ? g_ph.contact[cf] != 0 : true;
    if (contact && view3d_project(v, now.support, &sx, &sy)) {
        float k = 6.0f * sc;
        ImDrawList_AddQuadFilled(dl, V2(sx, sy - k), V2(sx + k, sy), V2(sx, sy + k), V2(sx - k, sy), COL32(90, 220, 120, 230));
        // balance: the drop of the center of mass near the support reads green, far from it red
        float dist = hypotf(now.com.x - now.support.x, now.com.y - now.support.y);
        ImU32 lc = dist < 0.12f ? COL32(90, 220, 120, 200) : COL32(255, 90, 80, 200);
        ImDrawList_AddLine(dl, V2(dx, dy), V2(sx, sy), lc, 2.0f * sc);
    }
    static const char* const src_name[4] = { "", N_("massas do personagem"), N_("volume da malha"), N_("ossos") };
    char lbl[128];
    snprintf(lbl, sizeof lbl, "%s (%s)%s", TR("Centro de massa"), TR(src_name[now.source & 3]), contact ? "" : TR(" · no ar"));
    ImDrawList_AddText_Vec2(dl, V2(cx + r + 4 * sc, cy - r), COL32(250, 250, 250, 220), lbl, NULL);
    if (!ready) {
        char t[64];
        snprintf(t, sizeof t, TR("Física: lendo quadros %d/%d"), g_ph.done, n);
        ImDrawList_AddText_Vec2(dl, V2(v->x + 54 * sc, v->y + v->h - 60 * sc), COL32(255, 200, 120, 255), t, NULL);
    }
}

// =====================================================================================================================
// Overlays, the toolbar in the view, the popover
// =====================================================================================================================

void ui_av_draw_overlays(App* app, ImDrawList* dl) {
    g_dr.drawn = 0;
    draw_ghosts(app, dl);
    draw_physics(app, dl);
    draw_arc(app, dl);
    draw_drawover(app, dl);
}

static void tool_button(const char* id, IconId icon, int tool, const char* tip) {
    bool on = g_dr.tool == tool;
    if (ui_icon_button(id, icon, on, tip)) g_dr.tool = tool;
    igSameLine(0, 2 * ui_s());
}

void ui_av_viewport(App* app) {
    if (!g_dr.armed) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    Scene* s = &app->scene;
    igSetNextWindowPos(V2(v->x + v->w * 0.5f, v->y + 34 * sc), ImGuiCond_Always, V2(0.5f, 0.0f));
    igSetNextWindowBgAlpha(0.88f);
    if (igBegin("##drawover_bar", NULL,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        tool_button("##dpen", ICON_AN_DRAWOVER, AV_PENCIL, TR("Lápis: desenho à mão livre (caneta: a pressão muda a espessura)"));
        tool_button("##dline", ICON_SC_LINE, AV_LINE, TR("Linha reta"));
        tool_button("##darrow", ICON_AN_ARROW, AV_ARROW, TR("Seta: arraste da base até a ponta"));
        tool_button("##dtext", ICON_AN_TEXT, AV_TEXT, TR("Texto: clique onde ele começa"));
        tool_button("##derase", ICON_TP_ERASER, AV_ERASER, TR("Borracha: apaga o que passar por baixo no desenho deste quadro"));
        igSameLine(0, 8 * sc);
        static const float swatches[6][3] = { { 1, 0.25f, 0.2f }, { 1, 0.85f, 0.2f }, { 0.3f, 0.9f, 0.4f }, { 0.25f, 0.6f, 1 }, { 1, 1, 1 }, { 0.05f, 0.05f, 0.05f } };
        for (int i = 0; i < 6; i++) {
            igPushID_Int(i);
            bool cur = fabsf(g_dr.color[0] - swatches[i][0]) + fabsf(g_dr.color[1] - swatches[i][1]) + fabsf(g_dr.color[2] - swatches[i][2]) < 0.01f;
            float bs = igGetFrameHeight() * (cur ? 1.0f : 0.8f);
            if (igColorButton("##sw", V4(swatches[i][0], swatches[i][1], swatches[i][2], 1), ImGuiColorEditFlags_NoTooltip, V2(bs, bs)))
                memcpy(g_dr.color, swatches[i], sizeof swatches[i]);
            igPopID();
            igSameLine(0, 2 * sc);
        }
        igColorEdit4("##dcol", g_dr.color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
        igSetItemTooltip("%s", TR("Cor e transparência do traço"));
        igSameLine(0, 6 * sc);
        igSetNextItemWidth(110 * sc);
        if (g_dr.tool == AV_ERASER) igSliderFloat("##dw", &g_dr.eraser_px, 4.0f, 80.0f, TR("Raio %.0f"), 0);
        else igSliderFloat("##dw", &g_dr.width_px, 1.0f, 30.0f, TR("Espessura %.0f"), 0);
        igSameLine(0, 6 * sc);
        bool cam = g_dr.space == DRAW_SPACE_CAMERA;
        if (igCheckbox(TR("Na câmera"), &cam)) g_dr.space = cam ? DRAW_SPACE_CAMERA : DRAW_SPACE_VIEW;
        igSetItemTooltip("%s", TR("Ligado: o desenho fica preso ao quadro da câmera (vale ao olhar pela câmera e no playblast). Desligado: preso à vista"));
        igSameLine(0, 8 * sc);
        if (ui_icon_button("##dclose", ICON_CLOSE, false, TR("Sair do desenho (Esc)"))) ui_av_draw_arm(app, false);

        // the second row: the layer, the drawing keys, the onion
        Drawover* d = drawover_get(app, false);
        int layer = d ? d->layer_active : 0;
        igSetNextItemWidth(130 * sc);
        if (igBeginCombo("##dlayer", d ? d->layers[layer].name : TR("Camada"), 0)) {
            for (int l = 0; d && l < d->layer_count; l++) {
                igPushID_Int(l);
                if (igSelectable_Bool(d->layers[l].name, l == d->layer_active, 0, V2(0, 0))) d->layer_active = l;
                igPopID();
            }
            if (igSelectable_Bool(TR("+ Nova camada"), false, 0, V2(0, 0))) {
                d = drawover_get(app, true);
                char nm[32];
                snprintf(nm, sizeof nm, "%s %d", TR("Camada"), d ? d->layer_count + 1 : 1);
                if (d && drawover_layer_add(d, nm) >= 0) undo_push(app, N_("Nova camada de desenho"));
            }
            igEndCombo();
        }
        igSetItemTooltip("%s", TR("Camada de desenho ativa: cada camada tem as próprias keys"));
        if (d) {
            layer = d->layer_active;
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##dlhide", d->layers[layer].hide ? ICON_EYE_CLOSED : ICON_EYE_OPEN, false, TR("Mostrar ou ocultar a camada"))) {
                d->layers[layer].hide = !d->layers[layer].hide;
                undo_push(app, N_("Camada de desenho"));
            }
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##dllock", d->layers[layer].lock ? ICON_LOCKED : ICON_UNLOCKED, d->layers[layer].lock, TR("Travar a camada (não desenha nem apaga)"))) {
                d->layers[layer].lock = !d->layers[layer].lock;
                undo_push(app, N_("Camada de desenho"));
            }
        }
        igSameLine(0, 10 * sc);
        int vis = d ? drawover_key_visible(d, layer, s->frame_current) : -1;
        int prevf[1] = { 0 }, nextf[1] = { 0 };
        bool hp = d && drawover_key_neighbors(d, layer, vis >= 0 ? d->keys[vis].frame : s->frame_current, -1, prevf, 1) == 1;
        bool hn = d && drawover_key_neighbors(d, layer, s->frame_current, 1, nextf, 1) == 1;
        igBeginDisabled(!hp);
        if (ui_icon_button("##dprev", ICON_PREV_KEY, false, TR("Key de desenho anterior"))) app_set_frame(app, prevf[0]);
        igEndDisabled();
        igSameLine(0, 2 * sc);
        char kl[64];
        if (vis >= 0) snprintf(kl, sizeof kl, TR("Key %d"), d->keys[vis].frame);
        else snprintf(kl, sizeof kl, "%s", TR("Sem desenho"));
        igAlignTextToFramePadding();
        igTextUnformatted(kl, NULL);
        igSameLine(0, 2 * sc);
        igBeginDisabled(!hn);
        if (ui_icon_button("##dnext", ICON_NEXT_KEY, false, TR("Próxima key de desenho"))) app_set_frame(app, nextf[0]);
        igEndDisabled();
        igSameLine(0, 6 * sc);
        // how long the visible key shows (or the next one made here)
        int hold = vis >= 0 ? d->keys[vis].hold : g_dr.hold;
        igSetNextItemWidth(130 * sc);
        if (igDragInt("##dhold", &hold, 0.1f, 0, 1000, hold == 0 ? TR("até a próxima key") : TR("por %d quadro(s)"), 0)) {
            if (vis >= 0) d->keys[vis].hold = hold;
            else g_dr.hold = hold;
        }
        if (vis >= 0 && igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Duração do desenho"));
        igSetItemTooltip("%s", TR("Quanto tempo o desenho aparece: 0 = até a próxima key da camada; N = só N quadros a partir da key"));
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##dkey", ICON_KEYFRAME, false, TR("Key de desenho vazia no quadro atual (o desenho de antes para aqui)"))) {
            d = drawover_get(app, true);
            if (d && drawover_key_add(d, d->layer_active, s->frame_current, g_dr.hold) >= 0) undo_push(app, N_("Key de desenho"));
        }
        igSameLine(0, 2 * sc);
        igBeginDisabled(vis < 0);
        if (ui_icon_button("##dkdel", ICON_TRASH, false, TR("Apagar a key de desenho que aparece aqui (e os traços dela)")) && d && vis >= 0) {
            drawover_key_remove(d, vis);
            undo_push(app, N_("Apagar key de desenho"));
        }
        igEndDisabled();
        if (d) {
            igSameLine(0, 10 * sc);
            if (igCheckbox(TR("Onion"), &d->onion)) undo_push(app, N_("Onion do desenho"));
            igSetItemTooltip("%s", TR("Mostra os desenhos das keys vizinhas: antes na cor de antes, depois na cor de depois"));
        }
    }
    igEnd();
    // the text tool's field, where the click was
    if (g_dr.text_open) {
        float x0, y0, w, h;
        space_rect(app, g_dr.text_space, &x0, &y0, &w, &h);
        float tx = x0 + g_dr.text_fx * w, ty = y0 + g_dr.text_fy * h;
        igSetNextWindowPos(V2(tx, ty), ImGuiCond_Always, V2(0, 0));
        if (igBegin("##drawover_text", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            if (g_dr.text_focus) {
                igSetKeyboardFocusHere(0);
                g_dr.text_focus = false;
            }
            igSetNextItemWidth(240 * sc);
            bool enter = igInputTextWithHint("##dtxt", TR("Texto (Enter confirma, Esc cancela)"), g_dr.text, sizeof g_dr.text,
                                             ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
            if (enter) {
                int keep = g_dr.space;
                g_dr.space = g_dr.text_space;
                ui_av_draw_text(app, tx, ty, g_dr.text);
                g_dr.space = keep;
                g_dr.text_open = false;
            } else if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
                g_dr.text_open = false;
            }
        }
        igEnd();
    }
}

void ui_av_popover(App* app) {
    float sc = app->ui_scale;
    Scene* s = &app->scene;
    // --- Ghosting Editor: the onion skin's extra settings
    igSeparatorText(TR("Fantasmas: cores, intervalo e objetos"));
    igBeginDisabled(!app->onion_on);
    static const char* const modes[2] = { N_("Em volta do quadro"), N_("Intervalo fixo") };
    igSetNextItemWidth(170 * sc);
    if (igBeginCombo("##gmode", TR(modes[g_gu.mode & 1]), 0)) {
        for (int i = 0; i < 2; i++)
            if (igSelectable_Bool(TR(modes[i]), g_gu.mode == i, 0, V2(0, 0))) g_gu.mode = i;
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Em volta do quadro: Antes/Depois a cada Passo. Intervalo fixo: fantasmas a cada Passo entre dois quadros"));
    if (g_gu.mode == GHOST_RANGE) {
        igSetNextItemWidth(118 * sc);
        igDragInt("##gr0", &g_gu.range_start, 0.2f, -100000, 100000, TR("De %d"), 0);
        igSameLine(0, 4 * sc);
        igSetNextItemWidth(118 * sc);
        igDragInt("##gr1", &g_gu.range_end, 0.2f, -100000, 100000, TR("Até %d"), 0);
    }
    igColorEdit3(TR("Antes"), g_gu.color_before, ImGuiColorEditFlags_NoInputs);
    igSetItemTooltip("%s", TR("Cor dos fantasmas do passado"));
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(70 * sc);
    ui_slider_float("##gob", &g_gu.opacity_before, 0.0f, 1.0f, "%.2f");
    igSameLine(0, 10 * sc);
    igColorEdit3(TR("Depois"), g_gu.color_after, ImGuiColorEditFlags_NoInputs);
    igSetItemTooltip("%s", TR("Cor dos fantasmas do futuro"));
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(70 * sc);
    ui_slider_float("##goa", &g_gu.opacity_after, 0.0f, 1.0f, "%.2f");
    char tl[160];
    if (!g_gu.target_count) snprintf(tl, sizeof tl, "%s", TR("Objetos: o ativo"));
    else {
        int w = snprintf(tl, sizeof tl, "%s ", TR("Objetos:"));
        for (int k = 0; k < g_gu.target_count && w < (int)sizeof tl - 2; k++)
            if (g_gu.targets[k] >= 0 && g_gu.targets[k] < s->object_count)
                w += snprintf(tl + w, sizeof tl - (size_t)w, "%s%s", k ? ", " : "", s->objects[g_gu.targets[k]].name);
    }
    igTextUnformatted(tl, NULL);
    if (igSmallButton(TR("Adicionar selecionados"))) ui_av_ghost_add_selected(app);
    igSetItemTooltip("%s", TR("Os personagens e malhas selecionados também ganham fantasmas (além do ativo)"));
    igSameLine(0, 4 * sc);
    if (igSmallButton(TR("Só o ativo"))) ui_av_ghost_clear_targets();
    igEndDisabled();

    // --- 2D drawing
    igSeparatorText(TR("Desenho 2D sobre a vista"));
    bool armed = g_dr.armed;
    if (igCheckbox(TR("Desenhar"), &armed)) ui_av_draw_arm(app, armed);
    igSetItemTooltip("%s", TR("Lápis, linhas, setas e texto por cima da vista, por quadro (como o Blue Pencil do Maya)"));
    Drawover* d = s->drawover;
    if (d) {
        igSameLine(0, 8 * sc);
        if (igCheckbox(TR("No playblast"), &d->in_playblast)) undo_push(app, N_("Desenho no playblast"));
        igSetItemTooltip("%s", TR("O playblast grava os desenhos por cima das imagens"));
        igTextDisabled(TR("%d key(s) de desenho, %d traço(s)"), d->key_count, d->stroke_count);
        igSetNextItemWidth(118 * sc);
        igDragInt("##dob", &d->onion_before, 0.05f, 0, 8, TR("Onion antes %d"), 0);
        igSameLine(0, 4 * sc);
        igSetNextItemWidth(118 * sc);
        igDragInt("##doa", &d->onion_after, 0.05f, 0, 8, TR("Onion depois %d"), 0);
    }

    // --- Arc tracker
    igSeparatorText(TR("Rastreador de arcos"));
    bool arc = g_arc.on;
    if (igCheckbox(TR("Seguir um ponto da malha"), &arc)) ui_av_arc_set(app, arc, arc ? g_arc.object : -1, g_arc.vertex);
    igSetItemTooltip("%s", TR("Trilha de um vértice da malha deformada: uma marca por quadro (o espaçamento), keys em amarelo; arraste uma key para mudar o "
                              "osso ou objeto que move o vértice"));
    if (g_arc.on) {
        igSameLine(0, 6 * sc);
        if (igSmallButton(TR("Escolher outro"))) ui_av_arc_set(app, true, -1, -1);
        if (g_arc.picking) igTextColored(V4(1, 0.8f, 0.4f, 1), "%s", TR("Clique num ponto da malha na vista"));
        else if (g_arc.object >= 0 && g_arc.object < s->object_count)
            igTextDisabled(TR("Vértice %d de %s"), g_arc.vertex, s->objects[g_arc.object].name);
    }

    // --- Spacing chart
    igSeparatorText(TR("Gráfico de espaçamento"));
    igCheckbox(TR("Mostrar o gráfico"), &g_sp.open);
    igSetItemTooltip("%s", TR("O timing chart do 2D: os quadros entre duas keys como marcas, arrastáveis"));

    // --- Physics help
    igSeparatorText(TR("Ajuda de física"));
    igCheckbox(TR("Centro de massa e saltos"), &g_ph.on);
    igSetItemTooltip("%s", TR("Mostra o centro de massa do personagem, o apoio no chão e, nos saltos, a parábola que a gravidade da cena pede"));
    if (g_ph.on) {
        igSetNextItemWidth(170 * sc);
        if (igDragFloat("##phtol", &g_ph.tol, 0.002f, 0.001f, 0.5f, TR("Contato até %.3f m"), 0)) g_ph.serial = ~0u;
        igSetItemTooltip("%s", TR("O personagem está apoiado quando o ponto mais baixo fica até esta distância do chão"));
        if (!phys_fill(app, 0.004)) igTextDisabled("%s", TR("Lendo os quadros..."));
        else if (!g_ph.njumps) igTextDisabled("%s", TR("Nenhum salto: o personagem não sai do chão no intervalo"));
        for (int j = 0; g_ph.done > g_ph.f1 - g_ph.f0 && j < g_ph.njumps; j++) {
            int a = g_ph.jumps[j * 2], b = g_ph.jumps[j * 2 + 1];
            // how far the center of mass is from the parabola now
            vec3 p0 = g_ph.smp[a - g_ph.f0].com, p1 = g_ph.smp[b - g_ph.f0].com;
            float fps = s->fps > 0.0f ? s->fps : 24.0f, worst = 0.0f;
            for (int f = a + 1; f < b; f++)
                worst = fmaxf(worst, v3_len(v3_sub(g_ph.smp[f - g_ph.f0].com, phys_ballistic(p0, p1, (float)(b - a) / fps, phys_gravity(s), (float)(f - a) / fps))));
            igPushID_Int(j);
            igAlignTextToFramePadding();
            igText(TR("Salto %d-%d: desvio %.1f cm"), a, b, worst * 100.0f);
            igSameLine(0, 6 * sc);
            if (ui_button(TR("Corrigir trajetória"), ICON_AN_BALLISTIC, 0)) ui_av_physics_fix(app, a, b);
            igSetItemTooltip("%s", TR("Move o quadril (raiz) em cada quadro do salto para o centro de massa seguir a parábola; as poses ficam. Keys na camada ativa"));
            igPopID();
        }
    }
}

void ui_av_playblast_option(App* app) {
    Drawover* d = app->scene.drawover;
    if (!d || drawover_empty(d)) return;
    if (igCheckbox(TR("Desenhos 2D por cima"), &d->in_playblast)) undo_push(app, N_("Desenho no playblast"));
    igSetItemTooltip("%s", TR("Grava os desenhos sobre a vista (Desenho 2D) em cada quadro do playblast"));
}
