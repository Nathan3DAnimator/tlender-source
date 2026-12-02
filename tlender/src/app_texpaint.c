// Texture Paint mode in the app (app_texpaint.h).
#include "app_texpaint.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_assets.h"
#include "texasset.h"
#include "i18n.h"
#include "imagelib.h"
#include "io_common.h"
#include "keymap.h"
#include "platform.h"
#include "tasks.h"
#include "texcomp.h"
#include "texgen.h"
#include "texpbr.h"
#include "textransfer.h"
#include "mesh.h"

#define DEFAULT_RES 2048 // Substance's default document resolution

static float clampf_(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

// The active brush for alphas and brushes dropped on the viewport from the asset browser (texasset.h)
static App* g_brush_app;
static TexBrush* brush_hook(void) {
    return g_brush_app && g_brush_app->mode == MODE_TEXTURE_PAINT ? app_texpaint_brush(g_brush_app) : NULL;
}

TexPaintApp* app_texpaint(App* app) {
    if (app->texpaint) return app->texpaint;
    TexPaintApp* tp = calloc(1, sizeof *tp);
    if (!tp) return NULL;
    g_brush_app = app;
    texasset_set_brush_hook(brush_hook);
    for (int i = 0; i < TT_COUNT; i++) texbrush_default(&tp->brush[i]);
    tp->brush[TT_ERASER].hardness = 0.3f;
    tp->brush[TT_PROJECTION].size = 80.0f;
    tp->brush[TT_PROJECTION].hardness = 0.8f;
    tp->brush[TT_SMUDGE].flow = 0.5f;
    tp->brush[TT_CLONE].hardness = 0.6f;
    tp->tool = TT_PAINT;
    tp->shelf_type = -1;
    tp->shelf_drag = -1;
    tp->export_preset = 0;
    texexport_options_default(&tp->export_opt);
    tp->new_res = DEFAULT_RES;
    tp->bake_mask = (1 << MESHMAP_NORMAL) | (1 << MESHMAP_WORLD_NORMAL) | (1 << MESHMAP_ID) | (1 << MESHMAP_AO) |
                    (1 << MESHMAP_CURVATURE) | (1 << MESHMAP_POSITION) | (1 << MESHMAP_THICKNESS);
    tp->bake_res = 0; // the texture set's resolution (at most 4096), as Substance's default
    tp->bake_high = -1;
    tp->bake_aa = 1;
    tp->bake_ao_rays = 64;
    tp->bake_id_source = -1;
    tp->bake_frontal = tp->bake_rear = 0.01f;
    tp->bake_cage_reach = 4.0f; // I34
    tp->drop_mode = TDROP_AUTO;
    tp->auto_bake = true;
    app->texpaint = tp;
    return tp;
}

TexBrush* app_texpaint_brush(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    return tp ? &tp->brush[tp->tool >= 0 && tp->tool < TT_COUNT ? tp->tool : 0] : NULL;
}

TexProject* app_texpaint_project(App* app) {
    if (app->mode != MODE_TEXTURE_PAINT) return NULL;
    Object* o = app_mode_object(app);
    return o ? texproject_of(&app->scene, o) : NULL;
}

TexSet* app_texpaint_set(App* app) {
    TexProject* p = app_texpaint_project(app);
    if (!p || p->set_count < 1) return NULL;
    if (p->active_set < 0 || p->active_set >= p->set_count) p->active_set = 0;
    return &p->sets[p->active_set];
}


// A stroke whose set is no longer in the scene (the file was replaced, an undo step restored other projects) is dropped
// without touching the scene: its pointers are stale (found by the UI fuzz: texstroke_end wrote into a freed set).
static bool stroke_alive(App* app) {
    TexPaintApp* tp = app->texpaint;
    TexPaintData* d = app->scene.tex;
    const TexStroke* st = &tp->stroke;
    if (!st->t || st->scene != &app->scene || !d) return false;
    for (int i = 0; i < d->count; i++) {
        TexProject* p = &d->projects[i];
        if (p != st->p) continue;
        for (int k = 0; k < p->set_count; k++)
            if (&p->sets[k] == st->t) return st->layer >= 0 && st->layer < st->t->layer_count;
    }
    return false;
}

static bool stroke_check(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (!tp || !tp->stroke_on) return false;
    if (stroke_alive(app)) return true;
    texstroke_abandon(&tp->stroke);
    tp->stroke_on = false;
    tp->phase = TPP_NONE;
    return false;
}

TexLayer* app_texpaint_layer(App* app) {
    TexSet* t = app_texpaint_set(app);
    return t && t->active >= 0 && t->active < t->layer_count ? &t->layers[t->active] : NULL;
}

// The object's mesh uses UV tiles beyond the 0..1 square (UDIM)
static bool object_udim(Scene* s, const Object* o) {
    int tiles[4];
    int n = texset_detect_tiles(s, o, -1, tiles, 4);
    return n > 1 || (n == 1 && tiles[0] != 1001);
}

void app_texpaint_enter(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    Scene* s = &app->scene;
    Object* o = app_mode_object(app);
    if (!tp || !o) return;
    tp->depth_key = 0;
    tp->phase = TPP_NONE;
    TexProject* p = texproject_of(s, o);
    if (!p) {
        double t0 = tl_time_seconds();
        p = texproject_create(s, app->edit_object, "pbr_metal_rough", DEFAULT_RES, object_udim(s, o));
        if (!p) {
            app_set_status(app, "%s", TR("Não foi possível criar o projeto de texturização (memória)"));
            return;
        }
        app_set_status(app, TR("Projeto de texturização criado: %d texture set(s), %d px (%.0f ms)"), p->set_count,
                       p->sets[0].width, (tl_time_seconds() - t0) * 1000.0);
    } else if (!p->bound) {
        texpaint_bind_all(s, p);
    }
    texpaint_images_stale(s);
}

void app_texpaint_exit(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (tp) stroke_check(app);
    if (tp && tp->stroke_on) app_texpaint_update(app, tp->hover_x, tp->hover_y); // ends it (the button is up)
    if (tp && tp->stroke_on) {
        texstroke_end(&tp->stroke);
        tp->stroke_on = false;
    }
    if (tp) {
        tp->phase = TPP_NONE;
        texdepth_free(&tp->depth);
        tp->depth_key = 0;
        texdrop_cache_free(&tp->drop_cache);
        tp->drop.valid = false;
        tp->pick_id_effect = 0;
    }
    texpaint_images_refresh(&app->scene); // the material's images show the painting in the other modes
}

void app_texpaint_after_undo(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (!tp) return;
    if (stroke_check(app)) {
        texstroke_cancel(&tp->stroke);
        tp->stroke_on = false;
    }
    tp->phase = TPP_NONE;
    tp->depth_key = 0;
}

const TexGpuView* app_texpaint_gpu_view(App* app) {
    TexPaintApp* tp = app->texpaint;
    TexProject* p = app_texpaint_project(app);
    if (!tp || !p) return NULL;
    tp->gpu.project = p;
    tp->gpu.display = tp->display;
    tp->gpu.channel = tp->channel;
    TexSet* t = app_texpaint_set(app);
    tp->gpu.mask_set = p->active_set;
    tp->gpu.mask_layer = t ? t->active : -1;
    if (tp->display == TDM_MASK && (!t || t->active < 0 || !t->layers[t->active].has_mask)) tp->gpu.display = TDM_MATERIAL;
    tp->gpu.freeze_derived = tp->stroke_on;
    tp->gpu.hl_idx = NULL;
    tp->gpu.hl_count = 0;
    if (tp->drop.valid && igGetFrameCount() - tp->drop_frame <= 2 &&
        !texdrop_region(&app->scene, p, &tp->drop, &tp->drop_cache, &tp->gpu.hl_idx, &tp->gpu.hl_count, &tp->gpu.hl_key))
        tp->gpu.hl_count = 0;
    return &tp->gpu;
}

static void auto_rebake_tick(App* app);

void app_texpaint_tick(App* app) {
    TexPaintApp* tp = app->texpaint;
    Scene* s = &app->scene;
    auto_rebake_tick(app); // I34
    if (!s->tex || !s->tex->images_stale) return;
    if (tp && tp->stroke_on) return;
    // Another view renders, or the mode was left: the images catch up once the painting rests a moment
    bool need = app->mode != MODE_TEXTURE_PAINT;
    for (int i = 0; i < TL_MAX_VIEW3D && !need; i++)
        if (app->area3d[i].used && app_area_view(app, i)->shading == VP_RENDERED) need = true;
    if (!need) return;
    if (tp && tl_time_seconds() - tp->last_edit < 0.4) return;
    texpaint_images_refresh(s);
}

// --- Views ---

// The stroke's view of the active 3D viewport: the object's matrix and the view (pixels from the view's corner).
static bool make_view(App* app, TexView* tv) {
    Object* o = app_mode_object(app);
    const View3D* v = &app->view;
    if (!o || v->w < 1.0f || v->h < 1.0f) return false;
    mat4 obj = object_matrix(o), inv;
    if (!mat4_inverse(obj, &inv)) inv = mat4_identity();
    tv->mvp = mat4_mul(v->viewproj, obj);
    tv->width = (int)v->w;
    tv->height = (int)v->h;
    tv->ortho = v->ortho;
    tv->eye = v->ortho ? v3_norm(mat4_mul_dir(inv, v3_scale(v->forward, -1.0f))) : mat4_mul_point(inv, v->eye);
    return true;
}

static uint64_t fnv64(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// The occlusion buffer of the view, made again when the view, its size or the mesh changed.
static TexDepth* view_depth(App* app, TexProject* p, const TexView* tv) {
    TexPaintApp* tp = app->texpaint;
    const Mesh* m = texcomp_mesh(&app->scene, p, NULL);
    if (!m) return NULL;
    uint64_t k = fnv64(1469598103934665603ull, tv->mvp.m, sizeof tv->mvp.m);
    uint64_t parts[5] = { (uint64_t)(uintptr_t)m, (uint64_t)tv->width, (uint64_t)tv->height, m->revision, m->deform_serial };
    k = fnv64(k, parts, sizeof parts);
    if (k != tp->depth_key || !tp->depth.z) {
        if (!texdepth_build(&tp->depth, m, tv->mvp, tv->width, tv->height)) return NULL;
        tp->depth_key = k;
    }
    return &tp->depth;
}

static float pen(void) {
    float p = platform_pen_pressure();
    return p < 0.0f ? 1.0f : p;
}

// --- Strokes ---

static const char* tool_label(int tool) {
    static const char* const names[TT_COUNT] = { N_("Pintar"), N_("Apagar"), N_("Projeção"), N_("Preenchimento de polígonos"),
                                                 N_("Borrar"), N_("Clonar"), N_("Conta-gotas") };
    return tool >= 0 && tool < TT_COUNT ? names[tool] : N_("Pintar");
}

void app_texpaint_set_tool(App* app, int tool) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp || tool < 0 || tool >= TT_COUNT) return;
    tp->tool = tool;
    if (tool == TT_PROJECTION && tp->brush[TT_PROJECTION].stencil_x == 0.0f && tp->brush[TT_PROJECTION].stencil_y == 0.0f) {
        tp->brush[TT_PROJECTION].stencil_x = app->view.w * 0.5f;
        tp->brush[TT_PROJECTION].stencil_y = app->view.h * 0.5f;
        tp->brush[TT_PROJECTION].stencil_scale = app->view.w * 0.5f;
    }
}

static bool stroke_start(App* app, float x, float y, bool view2d, float ox, float oy, float scale) {
    TexPaintApp* tp = app_texpaint(app);
    Scene* s = &app->scene;
    TexProject* p = app_texpaint_project(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !p || !t) return false;
    if (tp->pick_id_effect) { // the Color Selection eyedropper takes the click
        if (!view2d) app_texpaint_pick_id_click(app, x, y);
        else tp->pick_id_effect = 0;
        return false;
    }
    TexView tv;
    if (!make_view(app, &tv)) return false;
    TexBrush* b = app_texpaint_brush(app);
    float vx = x - app->view.x, vy = y - app->view.y;
    TexDepth* depth = view2d ? NULL : view_depth(app, p, &tv);
    ImGuiIO* io = igGetIO_Nil();
    if (tp->tool == TT_PICKER) {
        TexBrushChannel ch[TCH_COUNT];
        memcpy(ch, tp->brush[TT_PAINT].ch, sizeof ch);
        if (!view2d && texpaint_pick(s, p, t, depth, vx, vy, ch)) {
            for (int c = 0; c < TCH_COUNT; c++) memcpy(tp->brush[TT_PAINT].ch[c].value, ch[c].value, sizeof ch[c].value);
            app_set_status(app, TR("Cor escolhida: %.3f %.3f %.3f"), ch[TCH_BASE_COLOR].value[0], ch[TCH_BASE_COLOR].value[1],
                           ch[TCH_BASE_COLOR].value[2]);
        }
        return false;
    }
    if (tp->tool == TT_CLONE && io->KeyCtrl) { // Ctrl+click: the clone source
        tp->clone_set = true;
        tp->clone_x = vx;
        tp->clone_y = vy;
        app_set_status(app, "%s", TR("Fonte do clone definida"));
        return false;
    }
    if (tp->tool == TT_POLYFILL) {
        if (view2d) return false;
        if (texpaint_polyfill(s, p, t, b, &tv, depth, vx, vy)) {
            tp->last_edit = tl_time_seconds();
            texpaint_images_stale(s);
            undo_push(app, N_("Preenchimento de polígonos"));
        }
        return false;
    }
    TexBrush use = *b;
    if (tp->tool == TT_CLONE && tp->clone_set) { // the first stroke after Ctrl+click: the offset from the source to it
        use.clone_dx = tp->clone_x - vx;
        use.clone_dy = tp->clone_y - vy;
        tp->clone_set = false; // the offset stays with the brush (Substance's aligned clone)
        b->clone_dx = use.clone_dx;
        b->clone_dy = use.clone_dy;
    }
    if (use.alpha[0] && !use.alpha_img) {
        use.alpha_img = texasset_alpha_image(app_assets(app), use.alpha);
    }
    double t0 = tl_time_seconds();
    if (!texstroke_begin(&tp->stroke, s, p, t, tp->tool, &use, &tv, depth)) {
        TexLayer* l = app_texpaint_layer(app);
        app_set_status(app, "%s", !l ? TR("Adicione uma camada para pintar")
                                  : l->type == TLT_FOLDER || l->type == TLT_INSTANCE ? TR("Escolha uma camada de pintura ou de preenchimento")
                                                                                 : TR("A camada não tem um canal que o pincel pinte"));
        return false;
    }
    if (view2d) texstroke_set_uv_view(&tp->stroke, ox, oy, scale);
    tp->stroke_on = true;
    tp->view2d = view2d;
    tp->phase = TPP_STROKE;
    tp->stroke_ms = 0;
    tp->stroke_dabs = 0;
    float px = view2d ? x : vx, py = view2d ? y : vy;
    if (io->KeyShift && tp->line_ok && tp->line_2d == view2d) { // a line from the last stroke's end
        texstroke_dab(&tp->stroke, tp->line_x, tp->line_y, pen());
        tp->stroke.dist = 0;
        texstroke_to(&tp->stroke, px, py, pen());
    } else {
        texstroke_dab(&tp->stroke, px, py, pen());
    }
    tp->dab_ms = tp->stroke.dab_ms;
    tp->stroke_ms += (tl_time_seconds() - t0) * 1000.0;
    return true;
}

static void stroke_finish(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (!tp || !stroke_check(app)) return;
    double t0 = tl_time_seconds();
    tp->line_x = tp->stroke.last_x;
    tp->line_y = tp->stroke.last_y;
    tp->line_ok = true;
    tp->line_2d = tp->view2d;
    tp->stroke_dabs = tp->stroke.dabs;
    tp->stroke_blocks = texstroke_end(&tp->stroke);
    tp->stroke_on = false;
    tp->phase = TPP_NONE;
    tp->stroke_ms += (tl_time_seconds() - t0) * 1000.0;
    tp->last_edit = tl_time_seconds();
    texpaint_images_stale(&app->scene);
    if (tp->stroke_blocks > 0) undo_push(app, tool_label(tp->tool));
}

bool app_texpaint_busy(App* app) {
    TexPaintApp* tp = app->texpaint;
    return app->mode == MODE_TEXTURE_PAINT && tp && (tp->phase != TPP_NONE || tp->stroke_on);
}

void app_texpaint_press(App* app, float x, float y) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    if (tp->tool == TT_PROJECTION && igIsKeyDown_Nil(ImGuiKey_S)) { // S + drag: moves the stencil
        tp->phase = TPP_STENCIL;
        tp->modal_x = x;
        tp->modal_start = y;
        tp->stencil_px = tp->brush[TT_PROJECTION].stencil_x;
        tp->stencil_py = tp->brush[TT_PROJECTION].stencil_y;
        return;
    }
    stroke_start(app, x, y, false, 0, 0, 1);
}

void app_texpaint_press_2d(App* app, float x, float y, float ox, float oy, float scale) {
    if (app_texpaint(app)) stroke_start(app, x, y, true, ox, oy, scale);
}

void app_texpaint_update(App* app, float x, float y) {
    TexPaintApp* tp = app->texpaint;
    if (!tp) return;
    if (tp->stroke_on) stroke_check(app);
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    ImGuiIO* io = igGetIO_Nil();
    if (tp->phase == TPP_SIZE || tp->phase == TPP_FLOW) {
        TexBrush* b = app_texpaint_brush(app);
        float d = (x - tp->modal_x) / (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
        if (tp->phase == TPP_SIZE) b->size = clampf_(tp->modal_start + d, 1.0f, 1000.0f);
        else b->flow = clampf_(tp->modal_start + d / 200.0f, 0.0f, 1.0f);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
            igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false)) {
            tp->phase = TPP_NONE;
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) {
            if (tp->phase == TPP_SIZE) b->size = tp->modal_start;
            else b->flow = tp->modal_start;
            tp->phase = TPP_NONE;
        }
        return;
    }
    if (tp->phase == TPP_STENCIL) {
        TexBrush* b = &tp->brush[TT_PROJECTION];
        b->stencil_x = tp->stencil_px + (x - tp->modal_x);
        b->stencil_y = tp->stencil_py + (y - tp->modal_start);
        if (!down) tp->phase = TPP_NONE;
        return;
    }
    if (!tp->stroke_on || tp->view2d) {
        if (!tp->stroke_on) tp->phase = TPP_NONE;
        return;
    }
    if (!down) {
        stroke_finish(app);
        return;
    }
    if (io->MouseDelta.x != 0.0f || io->MouseDelta.y != 0.0f) {
        double t0 = tl_time_seconds();
        texstroke_to(&tp->stroke, x - app->view.x, y - app->view.y, pen());
        tp->dab_ms = tp->stroke.dab_ms;
        tp->stroke_ms += (tl_time_seconds() - t0) * 1000.0;
    }
}

void app_texpaint_update_2d(App* app, float x, float y, float ox, float oy, float scale) {
    TexPaintApp* tp = app->texpaint;
    if (!tp || !stroke_check(app) || !tp->view2d) return;
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        stroke_finish(app);
        return;
    }
    tp->stroke.uv2d_x = ox; // the view may pan while painting (it does not, but the numbers follow it)
    tp->stroke.uv2d_y = oy;
    tp->stroke.uv2d_scale = scale;
    double t0 = tl_time_seconds();
    texstroke_to(&tp->stroke, x, y, pen());
    tp->dab_ms = tp->stroke.dab_ms;
    tp->stroke_ms += (tl_time_seconds() - t0) * 1000.0;
}

void app_texpaint_hover(App* app, float x, float y, bool over) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    tp->hover = over;
    tp->hover_frame = igGetFrameCount();
    tp->hover_x = x;
    tp->hover_y = y;
}

void app_texpaint_cycle_channel(App* app, int dir) {
    TexPaintApp* tp = app_texpaint(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !t) return;
    // Material -> each enabled channel -> Material (Substance's C)
    int order[TCH_COUNT + 1], n = 0;
    order[n++] = -1;
    for (int c = 0; c < TCH_COUNT; c++)
        if (t->ch[c].on) order[n++] = c;
    int cur = tp->display == TDM_CHANNEL ? tp->channel : -1, at = 0;
    for (int i = 0; i < n; i++)
        if (order[i] == cur) at = i;
    at = (at + (dir < 0 ? n - 1 : 1)) % n;
    if (order[at] < 0) {
        tp->display = TDM_MATERIAL;
        app_set_status(app, "%s", TR("Vista: material"));
    } else {
        tp->display = TDM_CHANNEL;
        tp->channel = order[at];
        app_set_status(app, TR("Vista: canal %s"), TR(texchannel_def(order[at])->name_msgid));
    }
}

void app_texpaint_keys(App* app, float x, float y) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    static const int tools[] = { KM_TP_TOOL_PAINT, KM_TP_TOOL_ERASER, KM_TP_TOOL_PROJECTION, KM_TP_TOOL_POLYFILL,
                                 KM_TP_TOOL_SMUDGE, KM_TP_TOOL_CLONE, KM_TP_TOOL_PICKER };
    for (int i = 0; i < TT_COUNT; i++)
        if (input_action(app, tools[i])) app_texpaint_set_tool(app, i);
    TexBrush* b = app_texpaint_brush(app);
    if (input_action(app, KM_TP_CHANNEL_CYCLE)) app_texpaint_cycle_channel(app, 1);
    if (input_action(app, KM_TP_MATERIAL_VIEW)) tp->display = TDM_MATERIAL;
    if (input_action(app, KM_TP_MASK_VIEW)) {
        TexLayer* l = app_texpaint_layer(app);
        if (tp->display == TDM_MASK) tp->display = TDM_MATERIAL;
        else if (l && l->has_mask) tp->display = TDM_MASK;
        else app_set_status(app, "%s", TR("A camada ativa não tem máscara"));
    }
    if (input_action(app, KM_TP_SYMMETRY)) {
        int sym = b->symmetry ^ 1;
        for (int i = 0; i < TT_COUNT; i++) tp->brush[i].symmetry = sym;
        app_set_status(app, "%s", sym & 1 ? TR("Simetria X ligada") : TR("Simetria X desligada"));
    }
    if (input_action(app, KM_TP_SIZE_DOWN)) b->size = clampf_(b->size / 1.15f, 1.0f, 1000.0f);
    if (input_action(app, KM_TP_SIZE_UP)) b->size = clampf_(b->size * 1.15f, 1.0f, 1000.0f);
    if (input_action(app, KM_TP_SIZE)) {
        tp->phase = TPP_SIZE;
        tp->modal_x = x;
        tp->modal_start = b->size;
    }
    if (input_action(app, KM_TP_FLOW)) {
        tp->phase = TPP_FLOW;
        tp->modal_x = x;
        tp->modal_start = b->flow;
    }
    if (input_action(app, KM_TP_ADD_PAINT_LAYER)) app_texpaint_add_layer(app, TLT_PAINT);
    if (input_action(app, KM_TP_ADD_FILL_LAYER)) app_texpaint_add_layer(app, TLT_FILL);
    if (input_action(app, KM_TP_DELETE_LAYER)) app_texpaint_delete_layer(app);
    if (input_action(app, KM_TP_DUPLICATE_LAYER)) app_texpaint_duplicate_layer(app);
    if (input_action(app, KM_TP_GROUP_LAYERS)) app_texpaint_group_layers(app);
    if (input_action(app, KM_TP_EXPORT)) tp->show_export = true;
    if (tp->pick_id_effect && igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        tp->pick_id_effect = 0;
        app_set_status(app, "%s", TR("Conta-gotas de ID cancelado"));
    }
}

// --- Operations ---

static TexPaintData* data(App* app) { return texpaint_data(&app->scene); }
static int s_batch; // operations inside one undo step (a drop): app_texpaint_changed touches without pushing

void app_texpaint_changed(App* app, const char* label_msgid) {
    TexSet* t = app_texpaint_set(app);
    if (!t) return;
    texset_touch(t);
    if (app->texpaint) app->texpaint->last_edit = tl_time_seconds();
    texpaint_images_stale(&app->scene);
    if (!s_batch) undo_push(app, label_msgid);
}

int app_texpaint_add_layer(App* app, int type) {
    TexSet* t = app_texpaint_set(app);
    if (!t) return -1;
    static const char* const names[TLT_COUNT] = { N_("Camada"), N_("Preenchimento"), N_("Pasta"), N_("Instância") };
    int i = type == TLT_FILL ? texset_add_fill(data(app), t, NULL, TR(names[TLT_FILL]))
                             : texset_add_layer(data(app), t, type, TR(names[type >= 0 && type < TLT_COUNT ? type : 0]));
    if (i < 0) return -1;
    t->active = i;
    t->active_mask = false;
    t->active_effect = -1;
    static const char* const labels[TLT_COUNT] = { N_("Nova camada de pintura"), N_("Nova camada de preenchimento"),
                                                   N_("Nova pasta"), N_("Nova instância") };
    app_texpaint_changed(app, labels[type >= 0 && type < TLT_COUNT ? type : 0]);
    return i;
}

void app_texpaint_delete_layer(App* app) {
    TexSet* t = app_texpaint_set(app);
    if (!t || t->active < 0 || t->active >= t->layer_count) return;
    texset_delete_layer(t, t->active);
    if (t->active >= t->layer_count) t->active = t->layer_count - 1;
    t->active_mask = false;
    t->active_effect = -1;
    app_texpaint_changed(app, N_("Excluir camada"));
}

void app_texpaint_duplicate_layer(App* app) {
    TexSet* t = app_texpaint_set(app);
    if (!t || t->active < 0) return;
    int i = texset_duplicate_layer(data(app), t, t->active);
    if (i >= 0) t->active = i;
    app_texpaint_changed(app, N_("Duplicar camada"));
}

void app_texpaint_group_layers(App* app) {
    TexSet* t = app_texpaint_set(app);
    if (!t || t->active < 0) return;
    int f = texset_group_layers(data(app), t, t->active, t->active);
    if (f >= 0) t->active = f;
    app_texpaint_changed(app, N_("Agrupar em pasta"));
}

void app_texpaint_move_layer(App* app, int index, int target, int depth) {
    TexSet* t = app_texpaint_set(app);
    if (!t || index < 0 || index >= t->layer_count) return;
    uint32_t uid = t->layers[index].uid, active = t->active >= 0 ? t->layers[t->active].uid : 0;
    if (!texset_move_layer(t, index, target, depth)) return;
    int a = texset_find_layer(t, active);
    t->active = a >= 0 ? a : texset_find_layer(t, uid);
    app_texpaint_changed(app, N_("Mover camada"));
}

void app_texpaint_select_layer(App* app, int index, bool mask, int effect) {
    TexSet* t = app_texpaint_set(app);
    if (!t || index < 0 || index >= t->layer_count) return;
    t->active = index;
    t->active_mask = mask && t->layers[index].has_mask;
    t->active_effect = effect;
    TexPaintApp* tp = app->texpaint;
    if (tp && tp->display == TDM_MASK && !t->layers[index].has_mask) tp->display = TDM_MATERIAL;
}

void app_texpaint_add_mask(App* app, int bg) {
    TexLayer* l = app_texpaint_layer(app);
    TexSet* t = app_texpaint_set(app);
    if (!l) return;
    texlayer_add_mask(data(app), l, bg);
    t->active_mask = true;
    t->active_effect = -1;
    app_texpaint_changed(app, bg ? N_("Adicionar máscara branca") : N_("Adicionar máscara preta"));
}

void app_texpaint_remove_mask(App* app) {
    TexLayer* l = app_texpaint_layer(app);
    TexSet* t = app_texpaint_set(app);
    if (!l || !l->has_mask) return;
    texlayer_remove_mask(l);
    t->active_mask = false;
    if (app->texpaint && app->texpaint->display == TDM_MASK) app->texpaint->display = TDM_MATERIAL;
    app_texpaint_changed(app, N_("Remover máscara"));
}

void app_texpaint_add_effect(App* app, bool mask, int type, const char* gen_id) {
    TexLayer* l = app_texpaint_layer(app);
    TexSet* t = app_texpaint_set(app);
    if (!l) return;
    if (mask && !l->has_mask) texlayer_add_mask(data(app), l, 1);
    TexEffect* e = texlayer_add_effect(data(app), l, mask, type);
    if (!e) return;
    if (gen_id && gen_id[0]) {
        const TexGenDef* d = texpaint_gen_find(gen_id);
        if (d) {
            snprintf(e->gen, sizeof e->gen, "%s", d->id);
            texgen_params_default(d, &e->params[0][0]);
            snprintf(e->name, sizeof e->name, "%s", TR(d->name_msgid));
        }
    }
    t->active_mask = mask;
    t->active_effect = (mask ? l->mask_count : l->content_count) - 1;
    app_texpaint_changed(app, N_("Adicionar efeito"));
}

void app_texpaint_remove_effect(App* app, bool mask, int index) {
    TexLayer* l = app_texpaint_layer(app);
    TexSet* t = app_texpaint_set(app);
    if (!l) return;
    texlayer_remove_effect(l, mask, index);
    t->active_effect = -1;
    app_texpaint_changed(app, N_("Remover efeito"));
}

void app_texpaint_add_instance(App* app) {
    TexSet* t = app_texpaint_set(app);
    TexLayer* src = app_texpaint_layer(app);
    if (!t || !src || src->type == TLT_FOLDER || src->type == TLT_INSTANCE) return;
    uint32_t uid = src->uid;
    char name[TEX_NAME_LEN];
    snprintf(name, sizeof name, "%s", src->name);
    int i = texset_add_layer(data(app), t, TLT_INSTANCE, name);
    if (i < 0) return;
    t->layers[i].instance_of = uid;
    t->active = i;
    app_texpaint_changed(app, N_("Nova instância"));
}

bool app_texpaint_apply_asset(App* app, int asset) { return app_texpaint_apply_texasset(app, texlib_get(asset)); }

bool app_texpaint_apply_entry(App* app, int entry) {
    TexAsset a;
    char err[256] = "";
    if (!texasset_resolve(app_assets(app), entry, &a, err, sizeof err)) {
        app_set_status(app, "%s", err[0] ? err : TR("O asset não pôde ser aplicado"));
        return false;
    }
    return app_texpaint_apply_texasset(app, &a);
}

bool app_texpaint_apply_texasset(App* app, const TexAsset* a) {
    TexSet* t = app_texpaint_set(app);
    TexPaintApp* tp = app_texpaint(app);
    if (!a || !tp) return false;
    switch (a->type) {
    case TAT_ALPHA: {
        TexBrush* b = app_texpaint_brush(app);
        snprintf(b->alpha, sizeof b->alpha, "%s", a->id);
        b->alpha_img = a->builtin ? texlib_alpha_image(a) : texlib_alpha_file(a->path);
        app_set_status(app, TR("Alpha do pincel: %s"), a->builtin ? TR(a->name) : a->name);
        return true;
    }
    case TAT_BRUSH: {
        TexBrush* b = app_texpaint_brush(app);
        TexBrush nb = *b;
        if (!texlib_load_brush(a, &nb)) return false;
        *b = nb;
        snprintf(tp->brush_asset[tp->tool], sizeof tp->brush_asset[0], "%s", a->id);
        app_set_status(app, TR("Pincel: %s"), TR(a->name));
        return true;
    }
    case TAT_MATERIAL:
    case TAT_TEXTURE:
        if (!t) return false;
        if (a->type == TAT_TEXTURE) { // an image: a fill layer with it in the base color
            TexFill f;
            texfill_default(&f);
            f.src[TCH_BASE_COLOR].kind = TSRC_IMAGE;
            snprintf(f.src[TCH_BASE_COLOR].image, sizeof f.src[TCH_BASE_COLOR].image, "%s", a->path);
            f.src[TCH_BASE_COLOR].value[0] = f.src[TCH_BASE_COLOR].value[1] = f.src[TCH_BASE_COLOR].value[2] = 1.0f;
            int i = texset_add_fill(data(app), t, &f, a->name);
            if (i >= 0) t->active = i;
        } else {
            int i = texlib_apply_material(data(app), t, a);
            if (i >= 0) t->active = i;
        }
        app_texpaint_changed(app, N_("Aplicar material"));
        return true;
    case TAT_SMART_MATERIAL: {
        if (!t) return false;
        int i = texlib_apply_smart_material(data(app), t, a);
        if (i >= 0) t->active = i;
        app_texpaint_changed(app, N_("Aplicar material inteligente"));
        app_texpaint_ensure_maps(app);
        return true;
    }
    case TAT_SMART_MASK:
        if (!t || t->active < 0) {
            app_set_status(app, "%s", TR("Escolha uma camada para a máscara inteligente"));
            return false;
        }
        texlib_apply_smart_mask(data(app), t, t->active, a);
        t->active_mask = true;
        app_texpaint_changed(app, N_("Aplicar máscara inteligente"));
        app_texpaint_ensure_maps(app);
        return true;
    case TAT_GENERATOR:
    case TAT_PROCEDURAL:
    case TAT_FILTER: {
        if (!t || t->active < 0) return false;
        const TexGenDef* d = texgen_def(a->def);
        if (!d) return false;
        int type = a->type == TAT_FILTER ? TFX_FILTER : TFX_GENERATOR;
        if (a->type == TAT_PROCEDURAL) { // a procedural: a fill effect in the mask
            TexLayer* l = &t->layers[t->active];
            if (!l->has_mask) texlayer_add_mask(data(app), l, 0);
            TexEffect* e = texlayer_add_effect(data(app), l, true, TFX_FILL);
            if (e) {
                TexSource* src = &e->fill.src[0];
                src->kind = TSRC_PROCEDURAL;
                snprintf(src->gen, sizeof src->gen, "%s", d->id);
                texgen_params_default(d, &src->params[0][0]);
                src->value[0] = src->value[1] = src->value[2] = 1.0f;
                snprintf(e->name, sizeof e->name, "%s", TR(d->name_msgid));
            }
            t->active_mask = true;
            app_texpaint_changed(app, N_("Adicionar efeito"));
            return true;
        }
        app_texpaint_add_effect(app, true, type, d->id);
        if (type == TFX_GENERATOR) app_texpaint_ensure_maps(app);
        return true;
    }
    default: return false;
    }
}

bool app_texpaint_save_asset(App* app, int kind, const char* name) {
    TexSet* t = app_texpaint_set(app);
    TexLayer* l = app_texpaint_layer(app);
    char err[256] = "";
    // into the library and folder the asset browser targets (Mark as Asset's), else the user library
    AssetDB* db = app_assets(app);
    const char* catalog = "";
    int lib = app_assets_target(app, &catalog);
    if (lib < 0 || !asset_library_writable(db, lib)) {
        lib = asset_db_find_library(db, ASSET_LIB_USER);
        catalog = "";
    }
    int e = -1;
    if (lib < 0) snprintf(err, sizeof err, "%s", TR("Nenhuma biblioteca gravável"));
    else if (kind == 0 && t && l) e = texasset_save_smart_material(db, lib, t, t->active, name, catalog, err, sizeof err);
    else if (kind == 1 && l) e = texasset_save_smart_mask(db, lib, l, name, catalog, err, sizeof err);
    else if (kind == 2 && l && l->type == TLT_FILL && l->content_count > 0)
        e = texasset_save_material(db, lib, &l->content[0].fill, name, catalog, err, sizeof err);
    else if (kind == 3) e = texasset_save_brush(db, lib, app_texpaint_brush(app), name, catalog, err, sizeof err);
    else snprintf(err, sizeof err, "%s", TR("Nada para salvar"));
    bool ok = e >= 0;
    if (ok) app_assets_thumb_request(app, db->entries[e].id);
    if (ok) app_set_status(app, TR("Salvo na biblioteca: %s"), name);
    else app_set_status(app, TR("Não foi possível salvar: %s"), err);
    return ok;
}

void app_texpaint_set_active_set(App* app, int index) {
    TexProject* p = app_texpaint_project(app);
    if (!p || index < 0 || index >= p->set_count) return;
    p->active_set = index;
}

void app_texpaint_set_resolution(App* app, int res) {
    TexSet* t = app_texpaint_set(app);
    if (!t || res < TEX_MIN_RES || res > TEX_MAX_RES || (res == t->width && res == t->height)) return;
    double t0 = tl_time_seconds();
    if (!texset_set_resolution(t, res, res)) {
        app_set_status(app, "%s", TR("Memória insuficiente para a resolução"));
        return;
    }
    if (app->texpaint) app->texpaint->depth_key = 0;
    app_set_status(app, TR("Resolução %d px (%.0f ms)"), res, (tl_time_seconds() - t0) * 1000.0);
    app_texpaint_changed(app, N_("Resolução do texture set"));
}

void app_texpaint_new_project(App* app, int template_index, int res, bool udim) {
    Scene* s = &app->scene;
    Object* o = app_mode_object(app);
    if (!o) return;
    const TexTemplate* tm = textemplate_get(template_index);
    TexProject* old = texproject_of(s, o);
    if (old) texproject_remove(s, old);
    TexProject* p = texproject_create(s, app->edit_object, tm ? tm->id : "pbr_metal_rough", res, udim);
    if (!p) {
        app_set_status(app, "%s", TR("Não foi possível criar o projeto de texturização (memória)"));
        return;
    }
    if (app->texpaint) app->texpaint->depth_key = 0;
    texpaint_images_stale(s);
    undo_push(app, N_("Novo projeto de texturização"));
}

// --- Bake ---
// The maps of every set (or the active one) on a worker thread while the main thread pumps the busy panel: the bar
// moves with meshmaps' own progress, the detail names the set and tile, Esc cancels. The scene is only read (the UI
// shows but runs nothing while busy; the meshes are evaluated before the thread starts).

typedef struct BakeItem {
    int set;          // index in the project
    int tile_number;  // UDIM number, 0: the 0..1 square
    int tile;         // index in the set's tiles
    TexMaps* maps;    // the set's new maps (shared by its items)
} BakeItem;

typedef struct BakeJob {
    Scene* scene;
    int object;
    BakeItem* items;
    int count;
    int task;                         // the busy task (progress, cancel)
    volatile int32_t current, finished;
    int failed_at;                    // -1: all done
    char err[256];
} BakeJob;

static int bake_worker(void* arg) {
    BakeJob* j = arg;
    j->failed_at = -1;
    for (int k = 0; k < j->count; k++) {
        tl_atomic_store(&j->current, k);
        BakeItem* it = &j->items[k];
        MeshMapSettings st = it->maps->settings;
        st.uv_tile = it->tile_number;
        if (!meshmaps_bake(j->scene, j->object, &st, &it->maps->tiles[it->tile], j->task, j->err, sizeof j->err)) {
            j->failed_at = k;
            break;
        }
    }
    tl_atomic_store(&j->finished, 1);
    return 0;
}

static void bake_run(App* app, void* user) {
    BakeJob* j = user;
    j->task = task_busy_id();
    // the meshes the bake reads, evaluated here (the thread only reads them)
    object_eval_mesh(&app->scene, &app->scene.objects[j->object]);
    TexPaintApp* tp = app->texpaint;
    if (tp && tp->bake_high >= 0 && tp->bake_high < app->scene.object_count)
        object_eval_mesh(&app->scene, &app->scene.objects[tp->bake_high]);
    TlThread* th = tl_thread_start(bake_worker, j);
    if (!th) {
        bake_worker(j);
        return;
    }
    int shown = -1;
    while (!tl_atomic_load(&j->finished)) {
        int k = tl_atomic_load(&j->current);
        if (k != shown && k < j->count) {
            shown = k;
            const TexProject* p = app_texpaint_project(app);
            const BakeItem* it = &j->items[k];
            char d[160];
            if (it->tile_number)
                snprintf(d, sizeof d, TR("%s, tile %d (%d de %d)"), p ? p->sets[it->set].name : "", it->tile_number, k + 1, j->count);
            else
                snprintf(d, sizeof d, TR("%s (%d de %d)"), p ? p->sets[it->set].name : "", k + 1, j->count);
            task_step_detail(d);
        }
        task_pump();
        tl_sleep_seconds(0.01);
    }
    tl_thread_join(th);
}

void app_texpaint_bake(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    if (!tp || !p) return;
    uint64_t bake_key = app_texpaint_bake_key(app); // I34: what this bake reads
    BakeJob j;
    memset(&j, 0, sizeof j);
    j.scene = &app->scene;
    j.object = app->edit_object;
    int first = tp->bake_active_only ? p->active_set : 0, last = tp->bake_active_only ? p->active_set + 1 : p->set_count;
    int total = 0;
    for (int si = first; si < last; si++) total += p->sets[si].tile_count;
    j.items = calloc((size_t)(total ? total : 1), sizeof *j.items);
    TexMaps** maps = calloc((size_t)p->set_count, sizeof *maps);
    bool mem = j.items && maps;
    for (int si = first; mem && si < last; si++) {
        TexSet* t = &p->sets[si];
        TexMaps* m = calloc(1, sizeof *m);
        if (!m || !(m->tiles = calloc((size_t)t->tile_count, sizeof *m->tiles))) {
            free(m);
            mem = false;
            break;
        }
        maps[si] = m;
        m->refs = 1;
        m->tile_count = t->tile_count;
        meshmaps_settings_default(&m->settings);
        int res = tp->bake_res > 0 ? tp->bake_res : t->width < 4096 ? t->width : 4096;
        m->settings.width = m->settings.height = res;
        m->settings.material_slot = t->slot;
        m->settings.map_mask = (unsigned)tp->bake_mask;
        m->settings.antialiasing = tp->bake_aa;
        m->settings.ao_rays = tp->bake_ao_rays;
        bool high = tp->bake_high >= 0 && tp->bake_high < app->scene.object_count && tp->bake_high != j.object;
        if (high) {
            m->settings.high_objects[0] = tp->bake_high;
            m->settings.high_count = 1;
            m->settings.max_frontal = tp->bake_frontal > 0 ? tp->bake_frontal : 0.01f;
            m->settings.max_rear = tp->bake_rear > 0 ? tp->bake_rear : 0.01f;
            snprintf(m->settings.cage_group, sizeof m->settings.cage_group, "%s", tp->bake_cage_group); // I34
            m->settings.cage_reach = tp->bake_cage_reach > 0 ? tp->bake_cage_reach : 4.0f;
        }
        m->mesh_key = bake_key;
        // the ID colors: the high poly's material colors; baking the mesh itself (one material per set) its loose parts
        m->settings.id_source = tp->bake_id_source >= 0 ? tp->bake_id_source : high ? 0 : 3;
        for (int k = 0; k < t->tile_count; k++) {
            BakeItem* it = &j.items[j.count++];
            it->set = si;
            it->tile = k;
            it->tile_number = t->udim && t->tiles ? t->tiles[k] : 0;
            it->maps = m;
        }
    }
    double t0 = tl_time_seconds();
    if (mem && j.count) app_busy_run(app, N_("Assando os mapas da malha"), "", TASK_CANCELLABLE, bake_run, &j);
    // the sets whose tiles all came out get their maps (a cancel or an error keeps the rest as they were)
    int done = 0;
    for (int si = first; si < last; si++) {
        TexMaps* m = maps ? maps[si] : NULL;
        if (!m) continue;
        bool ok = mem;
        for (int k = 0; ok && k < j.count; k++)
            if (j.items[k].set == si && j.failed_at >= 0 && k >= j.failed_at) ok = false;
        if (!ok || !j.count) {
            texmaps_unref(m);
            continue;
        }
        TexSet* t = &p->sets[si];
        m->serial = t->maps ? t->maps->serial + 1 : 1;
        texmaps_unref(t->maps);
        t->maps = m;
        texset_touch(t);
        done++;
    }
    free(maps);
    free(j.items);
    tp->bake_seconds = tl_time_seconds() - t0;
    if (done) {
        texpaint_images_stale(&app->scene);
        undo_push(app, N_("Assar os mapas da malha"));
    }
    if (mem && j.failed_at < 0)
        app_set_status(app, TR("Mapas da malha assados: %d texture set(s) em %.1f s"), done, tp->bake_seconds);
    else
        app_set_status(app, TR("Falha ao assar os mapas: %s"), !mem ? TR("memória") : j.err[0] ? j.err : TR("erro"));
}

// --- Export ---

void app_texpaint_export(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    if (!tp || !p) return;
    const TexExportPreset* pr = texexport_preset(tp->export_preset);
    if (!pr) return;
    snprintf(tp->export_opt.folder, sizeof tp->export_opt.folder, "%s", tp->export_dir);
    if (!tp->export_opt.folder[0]) {
        snprintf(tp->report, sizeof tp->report, "%s", TR("Escolha uma pasta para exportar"));
        return;
    }
    io_make_dir(tp->export_opt.folder);
    int files = 0;
    char err[256] = "";
    double t0 = tl_time_seconds();
    if (texexport_project(&app->scene, p, pr, &tp->export_opt, &files, err, sizeof err))
        snprintf(tp->report, sizeof tp->report, TR("%d arquivo(s) exportado(s) em %.2f s"), files, tl_time_seconds() - t0);
    else
        snprintf(tp->report, sizeof tp->report, TR("Erro ao exportar: %s"), err);
    app_set_status(app, "%s", tp->report);
}

// --- Dropping assets on the mesh, missing maps, the ID eyedropper ---

static bool is_tex_entry(App* app, int entry, TexAsset* a) {
    AssetDB* db = app_assets(app);
    if (!db || entry < 0 || entry >= db->entry_count || texasset_lib_type(db->entries[entry].type) < 0) return false;
    char err[256] = "";
    return a ? texasset_resolve(db, entry, a, err, sizeof err) : true;
}

bool app_texpaint_drag_over(App* app, int entry, float x, float y) {
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    if (!tp || !p || !is_tex_entry(app, entry, NULL)) return false;
    AssetDB* db = app_assets(app);
    int lt = texasset_lib_type(db->entries[entry].type);
    TexView tv;
    if (!make_view(app, &tv)) return false;
    TexDepth* depth = view_depth(app, p, &tv);
    // brushes and alphas go into the brush, smart masks and effects onto the active layer: only the set is shown
    int mode = lt == TAT_MATERIAL || lt == TAT_SMART_MATERIAL || lt == TAT_TEXTURE ? tp->drop_mode : TDROP_SET;
    if (lt == TAT_BRUSH || lt == TAT_ALPHA) return false;
    TexDropTarget tg;
    if (!depth || !texdrop_pick(&app->scene, p, depth, x - app->view.x, y - app->view.y, mode, &tp->drop_cache, &tg)) {
        tp->drop.valid = false;
        return false;
    }
    tp->drop = tg;
    tp->drop_frame = igGetFrameCount();
    return true;
}



bool app_texpaint_drop_entry(App* app, int entry, float x, float y) {
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    TexAsset a;
    if (!tp || !p || !is_tex_entry(app, entry, &a)) return false;
    if (a.type == TAT_BRUSH || a.type == TAT_ALPHA) return app_texpaint_apply_texasset(app, &a);
    bool region = a.type == TAT_MATERIAL || a.type == TAT_SMART_MATERIAL || a.type == TAT_TEXTURE;
    if (!app_texpaint_drag_over(app, entry, x, y) || !tp->drop.valid) {
        app_set_status(app, "%s", TR("Solte o asset sobre a malha"));
        return false;
    }
    TexDropTarget tg = tp->drop;
    tp->drop.valid = false;
    if (tg.set != p->active_set) app_texpaint_set_active_set(app, tg.set);
    TexSet* t = app_texpaint_set(app);
    if (!t) return false;
    s_batch++;
    bool ok = app_texpaint_apply_texasset(app, &a);
    if (ok && region && tg.mode != TDROP_SET && t->active >= 0) texdrop_mask_layer(&app->scene, p, t, t->active, &tg, &tp->drop_cache);
    s_batch--;
    if (!ok) return false;
    texset_touch(t);
    tp->last_edit = tl_time_seconds();
    texpaint_images_stale(&app->scene);
    undo_push(app, a.type == TAT_SMART_MATERIAL ? N_("Aplicar material inteligente")
                   : a.type == TAT_SMART_MASK  ? N_("Aplicar máscara inteligente")
                   : region                    ? N_("Aplicar material")
                                               : N_("Adicionar efeito"));
    char where[96];
    snprintf(where, sizeof where, "%s", tg.mode == TDROP_SET ? t->name : TR(texdrop_mode_name(tg.mode)));
    app_set_status(app, TR("%s aplicado em %s"), a.builtin ? TR(a.name) : a.name, where);

    return true;
}

static void defer_auto_bake(App* app, void* user) {
    (void)user;
    TexPaintApp* tp = app->texpaint;
    if (!tp) return;
    bool only = tp->bake_active_only;
    int mask = tp->bake_mask;
    tp->bake_active_only = true;
    tp->bake_mask = (1 << MESHMAP_NORMAL) | (1 << MESHMAP_WORLD_NORMAL) | (1 << MESHMAP_ID) | (1 << MESHMAP_AO) |
                    (1 << MESHMAP_CURVATURE) | (1 << MESHMAP_POSITION) | (1 << MESHMAP_THICKNESS);
    app_texpaint_bake(app);
    tp->bake_active_only = only;
    tp->bake_mask = mask;
}

bool app_texpaint_ensure_maps(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !t || !tp->auto_bake) return false;
    bool have = false;
    if (t->maps)
        for (int k = 0; k < t->maps->tile_count && !have; k++)
            have = t->maps->tiles[k].map[MESHMAP_CURVATURE].data && t->maps->tiles[k].map[MESHMAP_AO].data;
    if (have) return false;
    app_defer(app, defer_auto_bake, NULL);
    return true;
}

void app_texpaint_pick_id_begin(App* app, uint32_t effect_uid, bool add) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    tp->pick_id_effect = effect_uid;
    tp->pick_id_add = add;
    if (effect_uid) app_set_status(app, "%s", TR("Clique na malha para escolher a cor de ID (Esc cancela)"));
}

static TexEffect* find_effect(TexSet* t, uint32_t uid) {
    for (int i = 0; t && i < t->layer_count; i++) {
        TexLayer* l = &t->layers[i];
        for (int k = 0; k < l->mask_count; k++)
            if (l->mask[k].uid == uid) return &l->mask[k];
        for (int k = 0; k < l->content_count; k++)
            if (l->content[k].uid == uid) return &l->content[k];
    }
    return NULL;
}

bool app_texpaint_pick_id_click(App* app, float x, float y) {
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !p || !t || !tp->pick_id_effect) return false;
    TexEffect* e = find_effect(t, tp->pick_id_effect);
    tp->pick_id_effect = 0;
    if (!e || e->type != TFX_COLOR_SELECT) return true;
    TexView tv;
    TexDepth* depth = make_view(app, &tv) ? view_depth(app, p, &tv) : NULL;
    TexDropTarget tg;
    if (!depth || !texdrop_pick(&app->scene, p, depth, x - app->view.x, y - app->view.y, TDROP_ID, &tp->drop_cache, &tg)) {
        app_set_status(app, "%s", TR("Nada da malha sob o mouse"));
        return true;
    }
    if (tg.set != p->active_set || tg.mode != TDROP_ID) {
        app_set_status(app, "%s", tg.mode != TDROP_ID ? TR("Asse o mapa de ID para escolher uma cor") : TR("Clique no texture set ativo"));
        return true;
    }
    int k = tp->pick_id_add && e->pick_count < TEX_MAX_PICK ? e->pick_count : 0;
    if (!tp->pick_id_add) e->pick_count = 0;
    memcpy(e->pick[k], tg.id, sizeof e->pick[k]);
    if (k >= e->pick_count) e->pick_count = k + 1;
    if (e->pick_tolerance <= 0.0f) e->pick_tolerance = 0.04f;
    for (int i = 0; i < t->layer_count; i++) texlayer_touch(&t->layers[i]);
    app_texpaint_changed(app, N_("Escolher cor de ID"));
    app_set_status(app, TR("Cor de ID: %.3f %.3f %.3f"), tg.id[0], tg.id[1], tg.id[2]);
    return true;
}

void app_texpaint_add_color_select_mask(App* app) {
    TexSet* t = app_texpaint_set(app);
    TexLayer* l = app_texpaint_layer(app);
    if (!t || !l) return;
    if (!l->has_mask) texlayer_add_mask(data(app), l, 0);
    TexEffect* e = texlayer_add_effect(data(app), l, true, TFX_COLOR_SELECT);
    if (!e) return;
    e->pick_tolerance = 0.04f;
    snprintf(e->name, sizeof e->name, "%s", TR("Seleção de cor"));
    texlayer_touch(l);
    t->active_mask = true;
    t->active_effect = l->mask_count - 1;
    app_texpaint_changed(app, N_("Máscara com seleção de cor"));
    if (!t->maps || !t->maps->tile_count || !t->maps->tiles[0].map[MESHMAP_ID].data) {
        app_set_status(app, "%s", TR("Asse o mapa de ID (Assar mapas) e clique na malha para escolher a cor"));
        app_texpaint_ensure_maps(app);
    }
    app_texpaint_pick_id_begin(app, e->uid, false);
}

// --- Importing PBR materials (texpbr.h) ---

bool app_texpaint_import_pbr(App* app, const char* const* paths, int count) {
    AssetDB* db = app_assets(app);
    if (!db || count < 1) return false;
    char (*files)[TEXPBR_PATH] = calloc(TEXPBR_MAX_FILES, sizeof *files);
    if (!files) return false;
    int n = 0;
    char err[256] = "";
    char folder_name[128] = "";
    for (int i = 0; i < count && n < TEXPBR_MAX_FILES; i++) {
        const char* p = paths[i];
        char extract[1200] = "";
        size_t len = strlen(p);
        bool zip = len > 4 && (p[len - 4] == '.') && (p[len - 3] | 32) == 'z' && (p[len - 2] | 32) == 'i' && (p[len - 1] | 32) == 'p';
        if (zip) {
            static unsigned counter;
            snprintf(extract, sizeof extract, "%s/pbr_import_%u_%u", db->cache_dir[0] ? db->cache_dir : ".", (unsigned)tl_time_seconds(), ++counter);
        }
        // one image alone: the material is the images of its folder (a download unpacked into a folder)
        char dir[1024];
        const char* what = p;
        if (count == 1 && !zip && texpbr_is_image(p)) {
            io_dirname(p, dir, sizeof dir);
            if (dir[0]) what = dir;
        }
        int got = texpbr_gather(what, extract, files + n, TEXPBR_MAX_FILES - n, err, sizeof err);
        if (got < 0) {
            app_set_status(app, TR("Não foi possível importar: %s"), err);
            free(files);
            return false;
        }
        if (!folder_name[0] && (zip || what != p)) { // the folder / zip's name names the material
            const char* b = what;
            for (const char* q = what; *q; q++)
                if (*q == '/' || *q == '\\') b = q + 1;
            snprintf(folder_name, sizeof folder_name, "%s", b);
            char* dot = zip ? strrchr(folder_name, '.') : NULL;
            if (dot) *dot = '\0';
        }
        n += got;
    }
    const char* list[TEXPBR_MAX_FILES];
    for (int i = 0; i < n; i++) list[i] = files[i];
    const char* catalog = "";
    int lib = app_assets_target(app, &catalog);
    if (lib < 0 || !asset_library_writable(db, lib)) lib = asset_db_find_library(db, ASSET_LIB_USER), catalog = "";
    int e = lib >= 0 ? texasset_import_pbr(db, lib, list, n, folder_name, catalog, err, sizeof err) : -1;
    free(files);
    if (e < 0) {
        app_set_status(app, TR("Não foi possível importar: %s"), err[0] ? err : TR("sem biblioteca"));
        return false;
    }
    app_assets_thumb_request(app, db->entries[e].id);
    if (app->mode == MODE_TEXTURE_PAINT && app_texpaint_set(app)) app_texpaint_apply_entry(app, e);
    app_set_status(app, TR("Material importado: %s (%d textura(s))"), asset_str(db, db->entries[e].name), n);
    return true;
}

// --- I34: Auto Rebake, the paintable cage, Transfer to another UV map ------------------------------------------------

static uint64_t fnv_bytes(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static uint64_t mesh_key(uint64_t h, const Scene* s, int object, const char* cage) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return h;
    const Object* o = &s->objects[object];
    const Mesh* m = &s->meshes[o->mesh];
    mat4 w = object_matrix(o);
    h = fnv_bytes(h, &w, sizeof w);
    h = fnv_bytes(h, &m->vert_count, sizeof m->vert_count);
    if (m->co) h = fnv_bytes(h, m->co, sizeof *m->co * m->vert_count);
    if (m->loops) h = fnv_bytes(h, m->loops, sizeof *m->loops * m->loop_count);
    if (m->face_size) h = fnv_bytes(h, m->face_size, sizeof *m->face_size * m->face_count);
    if (m->uv) h = fnv_bytes(h, m->uv, sizeof *m->uv * m->loop_count);
    int g = cage && cage[0] ? mesh_vgroup_find(m, cage) : -1;
    if (g >= 0 && m->vgroups[g].w) h = fnv_bytes(h, m->vgroups[g].w, sizeof(float) * m->vert_count);
    return h;
}

uint64_t app_texpaint_bake_key(App* app) {
    TexPaintApp* tp = app->texpaint;
    const Scene* s = &app->scene;
    uint64_t h = 1469598103934665603ull;
    h = mesh_key(h, s, app->edit_object, tp ? tp->bake_cage_group : NULL);
    if (tp && tp->bake_high >= 0 && tp->bake_high != app->edit_object) h = mesh_key(h, s, tp->bake_high, NULL);
    return h ? h : 1;
}

static void auto_rebake_defer(App* app, void* user) {
    (void)user;
    app_texpaint_bake(app);
}

// A change is baked once it has rested 0.6 s (dragging a vertex does not bake every frame); the key is computed four
// times a second at most.
static void auto_rebake_tick(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (!tp || !tp->auto_rebake || tp->stroke_on || app->mode != MODE_TEXTURE_PAINT) return;
    TexProject* p = app_texpaint_project(app);
    if (!p) return;
    double now = tl_time_seconds();
    if (now - tp->rebake_check < 0.25) return;
    tp->rebake_check = now;
    uint64_t key = app_texpaint_bake_key(app);
    if (key != tp->rebake_key) {
        tp->rebake_key = key;
        tp->rebake_seen = now;
        return;
    }
    if (tp->rebake_seen <= 0.0 || now - tp->rebake_seen < 0.6) return;
    tp->rebake_seen = 0.0;
    bool stale = false;
    for (int i = 0; i < p->set_count; i++)
        if (p->sets[i].maps && p->sets[i].maps->mesh_key && p->sets[i].maps->mesh_key != key) stale = true;
    if (!stale) return;
    tp->rebakes++;
    app_defer(app, auto_rebake_defer, NULL);
}

void app_texpaint_paint_cage(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    Object* o = app_mode_object(app);
    if (!tp || !o || o->type != OBJ_MESH) return;
    Mesh* m = &app->scene.meshes[o->mesh];
    if (!tp->bake_cage_group[0]) snprintf(tp->bake_cage_group, sizeof tp->bake_cage_group, "%s", TR("Gaiola"));
    int g = mesh_vgroup_find(m, tp->bake_cage_group);
    if (g < 0) g = mesh_vgroup_add(m, tp->bake_cage_group);
    if (g < 0) return;
    m->vgroup_active = g;
    undo_push(app, N_("Grupo da gaiola"));
    app_set_mode(app, MODE_WEIGHT_PAINT);
    app_set_status(app, "%s", TR("Pinte onde os raios do bake precisam ir mais longe; volte à Pintura de textura para assar."));
}

bool app_texpaint_transfer_uv(App* app, const char* uv_name) {
    TexProject* p = app_texpaint_project(app);
    if (!p || app->edit_object < 0) return false;
    char err[256] = "";
    int planes = 0;
    double t0 = tl_time_seconds();
    bool ok = textransfer_project(&app->scene, app->edit_object, p, uv_name, &planes, err, sizeof err);
    if (!ok) {
        app_set_status(app, TR("Transferência não feita: %s"), err);
        return false;
    }
    texpaint_images_stale(&app->scene);
    app_evaluate(app);
    undo_push(app, N_("Transferir para outro mapa UV"));
    app_set_status(app, TR("%d planos de pintura passados para o mapa UV \"%s\" em %.2f s; asse os mapas da malha de novo"), planes,
                   uv_name, tl_time_seconds() - t0);
    return true;
}
