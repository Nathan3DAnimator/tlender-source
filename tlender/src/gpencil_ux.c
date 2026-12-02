// Grease Pencil usability decisions (gpencil_ux.h).
#include "gpencil_ux.h"
#include "gpencil_shape.h"
#include "keymap.h"

#include <math.h>
#include <string.h>

#include "i18n.h"
#include "overlay.h"
#include "platform.h"
#include "scene.h"
#include "view3d.h"
#include "vpaint.h"
#include "world.h"

bool gpx_fill_modal(GpFillSettings* f, float steps, bool toggle_mode, bool toggle_collide) {
    float gap = f->gap_px + steps * GPX_FILL_GAP_STEP;
    gap = gap > 0.0f ? gap < GPX_FILL_GAP_MAX ? gap : GPX_FILL_GAP_MAX : 0.0f;
    bool changed = gap != f->gap_px || toggle_mode || toggle_collide;
    f->gap_px = gap;
    if (toggle_mode) f->gap_mode = f->gap_mode == GP_FILL_EXTEND ? GP_FILL_RADIUS : GP_FILL_EXTEND;
    if (toggle_collide) f->collide = !f->collide;
    return changed;
}

float gpx_interp_shift(float from, float dx, float view_w, float wheel_steps) {
    float shift = from + (view_w > 0.0f ? dx / (0.5f * view_w) : 0.0f) + 0.01f * wheel_steps;
    return shift > -1.0f ? shift < 1.0f ? shift : 1.0f : -1.0f;
}

float gpx_fill_next_gap(float gap_px) {
    if (gap_px >= GPX_FILL_GAP_MAX) return 0.0f;
    float next = gap_px < 10.0f ? 10.0f : gap_px * 2.0f;
    return next < GPX_FILL_GAP_MAX ? next : GPX_FILL_GAP_MAX;
}

GpxEnd gpx_cancel_request(int phase, bool escape, bool right_click) {
    if (phase == GPP_NONE || (!escape && !right_click)) return GPX_GO_ON;
    return phase == GPP_ERASE ? GPX_STOP_ERASE : GPX_DISCARD;
}

int gpx_contact_phase(int wanted, int pointer_kind) { return pointer_kind == PLATFORM_PTR_ERASER ? GPP_ERASE : wanted; }

int gpx_toggle_edit_mode(int mode, int mode_return) {
    if (mode != MODE_EDIT_GPENCIL) return MODE_EDIT_GPENCIL;
    return mode_return == MODE_PAINT_GPENCIL ? MODE_PAINT_GPENCIL : MODE_OBJECT;
}

bool gpx_mode_holds(const Scene* s, int mode, int object) {
    return (mode == MODE_PAINT_GPENCIL || mode == MODE_EDIT_GPENCIL) && object >= 0 && object < s->object_count &&
           object_gpencil_c(s, &s->objects[object]) != NULL;
}

float gpx_edit_click_px(bool touch, float ui_scale) { return (touch ? 22.0f : 10.0f) * ui_scale; }

int gpx_toggle_draw_mode(int mode) { return mode == MODE_PAINT_GPENCIL ? MODE_OBJECT : MODE_PAINT_GPENCIL; }

int gpx_press_refusal(const GpData* g, bool erasing, bool active_only) {
    if (erasing && !active_only) return GP_OK;
    const GpLayer* l = g && g->layer_active >= 0 && g->layer_active < g->layer_count ? &g->layers[g->layer_active] : NULL;
    return !l ? GP_REFUSE_NO_LAYER : l->lock ? GP_REFUSE_LOCKED : l->hide ? GP_REFUSE_HIDDEN : GP_OK;
}

int gpx_contact_resolve(const GpData* g, int wanted, bool active_only, int pointer_kind, int* why) {
    int phase = gpx_contact_phase(wanted, pointer_kind);
    *why = gpx_press_refusal(g, phase == GPP_ERASE, active_only);
    return *why == GP_OK ? phase : GPP_NONE;
}

bool gpx_shape_too_small(const GpShape* sh, float min_px) {
    for (int i = 1; i < sh->ctrl_count; i++)
        if (hypotf(sh->ctrl[i][0] - sh->ctrl[0][0], sh->ctrl[i][1] - sh->ctrl[0][1]) >= min_px) return false;
    return true;
}

const int* gpx_shape_nav_actions(int* count) {
    static const int keys[] = { KM_VIEW_FRONT, KM_VIEW_BACK, KM_VIEW_RIGHT, KM_VIEW_LEFT, KM_VIEW_TOP, KM_VIEW_BOTTOM,
                                KM_VIEW_PERSP_ORTHO, KM_VIEW_CAMERA, KM_VIEW_ORBIT_LEFT, KM_VIEW_ORBIT_RIGHT,
                                KM_VIEW_ORBIT_UP, KM_VIEW_ORBIT_DOWN, KM_VIEW_SELECTED, KM_VIEW_ALL, KM_LOCAL_VIEW };
    *count = (int)(sizeof keys / sizeof keys[0]);
    return keys;
}

const GpxBar* gpx_shape_bar_layout(int kind, int* count) {
    static const GpxBar bar[] = { GPX_BAR_SHAPE_CONFIRM, GPX_BAR_SHAPE_CANCEL, GPX_BAR_SUBDIV_DOWN, GPX_BAR_SUBDIV_UP,
                                  GPX_BAR_GAP };
    static const GpxBar extends[] = { GPX_BAR_SHAPE_CONFIRM, GPX_BAR_SHAPE_CANCEL, GPX_BAR_SHAPE_EXTRUDE,
                                      GPX_BAR_SUBDIV_DOWN, GPX_BAR_SUBDIV_UP, GPX_BAR_GAP };
    // (Box and Circle have no E; a Polyline grows by tapping)
    bool e = kind == GP_SHAPE_LINE || kind == GP_SHAPE_ARC || kind == GP_SHAPE_CURVE;
    *count = e ? (int)(sizeof extends / sizeof extends[0]) : (int)(sizeof bar / sizeof bar[0]);
    return e ? extends : bar;
}

bool gpx_shape_bar_shown(int phase, const GpShape* sh) {
    return phase == GPP_SHAPE && sh && sh->phase != GPS_NONE && (sh->phase != GPS_DRAG || sh->chained);
}

bool gpx_erased_other_key(const GpData* g, int frame, bool active_only, int* key_frame) {
    if (active_only) return gpx_edits_other_key(g, frame, false, true, key_frame);
    int key = 0;
    bool any = false;
    for (int i = 0; g && i < g->layer_count; i++) {
        const GpLayer* l = &g->layers[i];
        int at = l->lock || l->hide ? -1 : gp_layer_frame_at(l, frame);
        if (at < 0) continue;
        int f = l->frames[at].frame;
        if (f == frame || (any && f != key)) return false;
        key = f;
        any = true;
    }
    if (any && key_frame) *key_frame = key;
    return any;
}

static bool view_is_ortho(const View3D* v) { return v->ortho || (v->camera_view && v->cam_ortho); }

float gpx_plane_facing(const View3D* v, const Scene* s, const Object* o, const GpToolSettings* t) {
    vec3 at = t->placement == GP_PLACE_CURSOR || !o ? s->cursor : object_world_pos(o);
    vec3 ray = view_is_ortho(v) ? v->forward : v3_sub(at, v->eye);
    if (v3_len(ray) < 1e-6f) ray = v->forward;
    return fabsf(v3_dot(v3_norm(ray), v3_norm(gp_plane_normal(v, s, t))));
}

bool gpx_plane_edge_on(const View3D* v, const Scene* s, const Object* o, const GpToolSettings* t) {
    return gpx_plane_facing(v, s, o, t) < GPX_EDGE_ON;
}

const char* gpx_lost_stroke_msgid(uint32_t samples_in, int points) {
    if (!samples_in || points > 0) return NULL;
    return N_("O traço não saiu: o plano de desenho está de lado. Use a vista de frente (Numpad 1) ou mude o Plano no "
              "cabeçalho");
}

#define GPX_HIDDEN_SAMPLES 32
#define GPX_OCCLUDERS 8

int gpx_hidden_samples(uint64_t triangles, int points) {
    if (!triangles || points <= 0) return 0;
    uint64_t room = GPX_HIDDEN_BUDGET / triangles;
    int most = points < GPX_HIDDEN_SAMPLES ? points : GPX_HIDDEN_SAMPLES;
    if (room < 3 && room < (uint64_t)most) return 0;
    return room < (uint64_t)most ? (int)room : most;
}

float gpx_hidden_fraction(const Scene* s, const View3D* v, int object, const GpPoint* pts, int n, int* occluder) {
    if (occluder) *occluder = -1;
    if (object < 0 || object >= s->object_count || n <= 0 || v->xray || v->shading == VP_WIREFRAME) return 0.0f;
    mat4 m = object_matrix(&s->objects[object]);
    uint64_t triangles = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (i == object || !o->visible || !object_has_mesh(o) || !view3d_shows(v, o)) continue;
        const Mesh* me = object_eval_mesh(s, o);
        triangles += me ? me->tri_count : 0;
    }
    int samples = gpx_hidden_samples(triangles, n), looked = 0, hidden = 0;
    int by[GPX_OCCLUDERS] = { 0 }, hits[GPX_OCCLUDERS] = { 0 }, used = 0;
    for (int k = 0; k < samples; k++) {
        const GpPoint* p = &pts[samples > 1 ? (int)((long long)k * (n - 1) / (samples - 1)) : 0];
        vec3 w = mat4_mul_point(m, p->co), ro, rd;
        float sx, sy;
        if (!view3d_project(v, w, &sx, &sy)) continue;
        view3d_ray(v, sx, sy, &ro, &rd);
        float far = v3_dot(v3_sub(w, ro), rd), slack = far > 1.0f ? far * 1e-4f : 1e-4f;
        looked++;
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (i == object || !o->visible || !object_has_mesh(o) || !view3d_shows(v, o)) continue;
            float t = object_ray_hit(s, o, ro, rd, NULL);
            if (t < 0.0f || t >= far - slack) continue;
            hidden++;
            int a = 0;
            while (a < used && by[a] != i) a++;
            if (a == used && used < GPX_OCCLUDERS) by[used++] = i;
            if (a < used) hits[a]++;
            break;
        }
    }
    if (occluder) {
        int best = -1;
        for (int a = 0; a < used; a++)
            if (best < 0 || hits[a] > hits[best]) best = a;
        *occluder = best < 0 ? -1 : by[best];
    }
    return looked ? (float)hidden / (float)looked : 0.0f;
}

bool gpx_object_shows_nothing(const Scene* s, const Object* o) {
    const GpData* g = object_gpencil_c(s, o);
    vec3 lo, hi;
    return g && !gp_data_bounds(g, s->frame_current, &lo, &hi);
}

static const GpLayer* active_layer_c(const GpData* g) {
    return g && g->layer_active >= 0 && g->layer_active < g->layer_count ? &g->layers[g->layer_active] : NULL;
}

bool gpx_edits_other_key(const GpData* g, int frame, bool autokey, bool erasing, int* key_frame) {
    const GpLayer* l = active_layer_c(g);
    if (!l || l->lock || l->hide) return false;
    int at = gp_layer_frame_at(l, frame);
    if (at < 0 || l->frames[at].frame == frame || (autokey && !erasing)) return false;
    if (key_frame) *key_frame = l->frames[at].frame;
    return true;
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
    float u = l > 1e-12f ? ((px - ax) * dx + (py - ay) * dy) / l : 0.0f;
    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
    float ex = ax + dx * u - px, ey = ay + dy * u - py;
    return sqrtf(ex * ex + ey * ey);
}

int gpx_other_layer_at(const Scene* s, int object, const View3D* v, int frame, float mx, float my, float r_px) {
    if (object < 0 || object >= s->object_count) return -1;
    const GpData* g = object_gpencil_c(s, &s->objects[object]);
    if (!g) return -1;
    mat4 m = object_matrix(&s->objects[object]);
    for (int li = g->layer_count - 1; li >= 0; li--) { // the top one first
        const GpLayer* l = &g->layers[li];
        int at = li == g->layer_active || l->hide ? -1 : gp_layer_frame_at(l, frame);
        if (at < 0) continue;
        const GpDrawing* d = l->frames[at].drawing;
        for (int k = 0; k < d->stroke_count; k++) {
            const GpPoint* p = NULL;
            const GpStroke* st = gp_drawing_stroke(d, k, &p);
            float ax = 0, ay = 0;
            bool have = false;
            for (int i = 0; st && i < st->count; i++) {
                float x, y;
                if (!view3d_project(v, mat4_mul_point(m, p[i].co), &x, &y)) {
                    have = false;
                    continue;
                }
                if (seg_dist(mx, my, have ? ax : x, have ? ay : y, x, y) < r_px) return li;
                ax = x, ay = y, have = true;
            }
        }
    }
    return -1;
}

// --- Keyframes -------------------------------------------------------------------------------------------------------------

static GpxKey insert_key(GpData* g, int frame, bool duplicate) {
    if (!g || g->layer_active < 0 || g->layer_active >= g->layer_count) return GPX_KEY_NO_LAYER;
    GpLayer* l = &g->layers[g->layer_active];
    if (l->lock) return GPX_KEY_LOCKED;
    if (gp_layer_frame_find(l, frame) >= 0) return GPX_KEY_EXISTS;
    int at = gp_layer_frame_at(l, frame);
    if (duplicate && at < 0) return GPX_KEY_NOTHING;
    GpDrawing* from = duplicate ? l->frames[at].drawing : NULL;
    return gp_layer_frame_insert(l, frame, GP_KEY_KEYFRAME, from) >= 0 ? GPX_KEY_DONE : GPX_KEY_MEMORY;
}

GpxKey gpx_blank_key(GpData* g, int frame) { return insert_key(g, frame, false); }
GpxKey gpx_duplicate_key(GpData* g, int frame) { return insert_key(g, frame, true); }

GpxKey gpx_delete_key(GpData* g, int frame) {
    if (!g || g->layer_active < 0 || g->layer_active >= g->layer_count) return GPX_KEY_NO_LAYER;
    GpLayer* l = &g->layers[g->layer_active];
    if (l->lock) return GPX_KEY_LOCKED;
    int at = gp_layer_frame_at(l, frame);
    if (at < 0) return GPX_KEY_NOTHING;
    gp_layer_frame_remove(l, at);
    return GPX_KEY_DONE;
}

const char* gpx_key_msgid(GpxKey r) {
    switch (r) {
    case GPX_KEY_EXISTS: return N_("A camada ativa já tem uma chave neste quadro");
    case GPX_KEY_NO_LAYER: return N_("Sem camada ativa");
    case GPX_KEY_LOCKED: return N_("Camada travada");
    case GPX_KEY_NOTHING: return N_("A camada ativa não mostra nenhum desenho neste quadro");
    case GPX_KEY_MEMORY: return N_("Memória insuficiente");
    default: return "";
    }
}

// --- Colors and materials --------------------------------------------------------------------------------------------------

void gpx_color_to_ui(const float linear[3], float ui[3]) {
    for (int i = 0; i < 3; i++) ui[i] = vpaint_linear_to_srgb(linear[i]);
}

void gpx_color_from_ui(const float ui[3], float linear[3]) {
    for (int i = 0; i < 3; i++) linear[i] = vpaint_srgb_to_linear(ui[i]);
}

int gpx_material_strokes(const Scene* s, int material) {
    int total = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        const GpData* g = object_gpencil_c(s, o);
        if (!g || o->slot_count <= 0) continue;
        bool seen = false; // shared data (Alt+D) counts once
        for (int j = 0; j < i && !seen; j++) seen = s->objects[j].type == OBJ_GPENCIL && s->objects[j].gpencil == o->gpencil;
        if (seen) continue;
        for (int li = 0; li < g->layer_count; li++)
            for (int f = 0; f < g->layers[li].frame_count; f++) {
                const GpDrawing* d = g->layers[li].frames[f].drawing;
                for (int b = 0; b < d->block_count; b++)
                    for (int k = 0; k < d->blocks[b]->stroke_count; k++) {
                        int slot = d->blocks[b]->strokes[k].mat;
                        slot = slot < 0 ? 0 : slot >= o->slot_count ? o->slot_count - 1 : slot;
                        total += o->mat_slots[slot] == material;
                    }
            }
    }
    return total;
}

int gpx_new_material(Scene* s, int object, GpxMatKind kind) {
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_GPENCIL) return -1;
    Object* o = &s->objects[object];
    int cur = object_active_material(s, o);
    bool empty = o->slot_count > 0 && cur < 0;
    if (!empty && o->slot_count >= TL_MAX_SLOTS) return -1;
    int m = kind == GPX_MAT_COPY && cur >= 0 && s->materials[cur].is_gpencil
                ? scene_copy_material(s, cur)
                : scene_add_gp_material(s, kind == GPX_MAT_FILL ? "Fill" : "Material", NULL, NULL);
    if (m < 0) return -1;
    if (kind == GPX_MAT_FILL) {
        s->materials[m].gp.show_stroke = false;
        s->materials[m].gp.show_fill = true;
    }
    o = &s->objects[object];
    if (!empty && o->slot_count > 0) o->active_slot = o->slot_count++;
    object_set_material(o, m);
    return m;
}

float gpx_scaled_radius(float radius_px, bool bigger) {
    float r = bigger ? radius_px / 0.9f : radius_px * 0.9f;
    return r < 1.0f ? 1.0f : r > 500.0f ? 500.0f : r;
}

float* gpx_tool_radius(GpToolSettings* t) {
    return t->tool == GP_TOOL_ERASE ? &t->erase_radius_px : t->tool == GP_TOOL_FILL ? &t->fill.thickness_px : &t->radius_px;
}

// --- The touch bar -----------------------------------------------------------------------------------------------------

const GpxBar* gpx_bar_layout(int* count) {
    static const GpxBar bar[] = {
        GPX_BAR_BOX_ERASE,   GPX_BAR_GAP,
        GPX_BAR_COLOR,       GPX_BAR_RADIUS_DOWN,   GPX_BAR_RADIUS_UP,   GPX_BAR_STRENGTH_DOWN, GPX_BAR_STRENGTH_UP,
        GPX_BAR_LAYER,       GPX_BAR_GAP,           GPX_BAR_PREV_FRAME,  GPX_BAR_NEXT_FRAME,    GPX_BAR_BLANK_KEY,
        GPX_BAR_DUPLICATE_KEY, GPX_BAR_KEY_MENU,    GPX_BAR_GAP,         GPX_BAR_EXIT,
    };
    *count = (int)(sizeof bar / sizeof bar[0]);
    return bar;
}

const char* gpx_bar_label_msgid(GpxBar b) {
    static const char* const text[GPX_BAR_COUNT] = {
        "", N_("Cor"), N_("Raio -"), N_("Raio +"), N_("Força -"), N_("Força +"), N_("Camada"), N_("< Quadro"),
        N_("Quadro >"), N_("Em branco"), N_("Duplicar"), N_("Chaves"), N_("Sair do modo"), N_("Caixa"),
        N_("Confirmar"), N_("Cancelar"), N_("Subdiv -"), N_("Subdiv +"), N_("Estender")
    };
    return b >= 0 && b < GPX_BAR_COUNT ? text[b] : "";
}

const char* gpx_bar_tip_msgid(GpxBar b) {
    static const char* const text[GPX_BAR_COUNT] = {
        "", N_("Cor e material dos próximos traços"), N_("Diminuir o raio"), N_("Aumentar o raio"),
        N_("Diminuir a força do pincel"), N_("Aumentar a força do pincel"), N_("Camada ativa"), N_("Quadro anterior"),
        N_("Próximo quadro"), N_("Inserir chave em branco"), N_("Duplicar a chave ativa"), N_("Chaves do desenho"),
        N_("Sair do Modo Desenho"), N_("Borracha de caixa: arraste um retângulo sobre os traços"),
        N_("Confirmar a forma (Enter)"), N_("Cancelar a forma (Esc)"), N_("Menos subdivisões (seta para baixo)"),
        N_("Mais subdivisões (seta para cima)"), N_("Mais um trecho a partir do fim (E)")
    };
    return b >= 0 && b < GPX_BAR_COUNT ? text[b] : "";
}

bool gpx_bar_adjust(GpToolSettings* t, GpxBar b) {
    if (b == GPX_BAR_RADIUS_DOWN || b == GPX_BAR_RADIUS_UP) {
        float* r = gpx_tool_radius(t);
        *r = gpx_scaled_radius(*r, b == GPX_BAR_RADIUS_UP);
        return true;
    }
    if (b == GPX_BAR_STRENGTH_DOWN || b == GPX_BAR_STRENGTH_UP) {
        float v = t->strength + (b == GPX_BAR_STRENGTH_UP ? 0.1f : -0.1f);
        t->strength = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
        return true;
    }
    return false;
}

// --- 2D Animation ------------------------------------------------------------------------------------------------------------

int gpx_scene_init_2d(Scene* s) {
    scene_init_empty(s);
    scene_colls_default(s);
    static const float white[3] = { 0.951267f, 0.951267f, 0.951267f };
    world_set_color(&s->world, &s->render, white, 1.0f);
    s->render.view_transform = VIEW_STANDARD;
    int cam = scene_add_camera(s, v3(0.0f, -12.0f, 0.0f), v3(TL_DEG2RAD(90.0f), 0.0f, 0.0f));
    static const float black[4] = { 0, 0, 0, 1 }, red[4] = { 1, 0, 0, 1 }, grey[4] = { 0.214041f, 0.214041f, 0.214041f, 1 };
    int line = scene_add_gp_material(s, "Solid Stroke", black, NULL);
    int mred = scene_add_gp_material(s, "Red Stroke", red, NULL);
    int fill = scene_add_gp_material(s, "Solid Fill", black, grey);
    int o = scene_add_gpencil(s, v3(0, 0, 0)); // reuses "Black" only by that name: none here
    if (cam < 0 || line < 0 || mred < 0 || fill < 0 || o < 0) return -1;
    s->materials[fill].gp.show_stroke = false;
    Object* ob = &s->objects[o];
    int made_black = ob->mat_slots[0];
    ob->mat_slots[0] = line;
    ob->mat_slots[1] = mred;
    ob->mat_slots[2] = fill;
    ob->slot_count = 3;
    ob->active_slot = 0;
    if (made_black == s->material_count - 1) material_free(&s->materials[--s->material_count]); // the unused "Black"
    snprintf(ob->name, sizeof ob->name, "Stroke");
    GpData* g = object_gpencil(s, ob);
    gp_layer_rename(g, 0, "Fills");
    if (gp_layer_add(g, "Lines") < 0) return -1;
    for (int i = 0; i < g->layer_count; i++)
        if (gp_layer_frame_insert(&g->layers[i], 1, GP_KEY_KEYFRAME, NULL) < 0) return -1;
    GpToolSettings* t = scene_gp_tool(s);
    if (!t) return -1;
    t->plane = GP_PLANE_FRONT;
    return o;
}

void gpx_view_2d(View3D* v) {
    v->shading = VP_SOLID;
    v->shade.background = SHADING_BG_WORLD;
    v->show_grid = false;
    v->show_gp_onion = true;
}

// --- The "2D Animation" tab ----------------------------------------------------------------------------------------------------

bool gpx_scene_has_gpencil(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_GPENCIL) return true;
    return false;
}

static int gp_material_named(Scene* s, const char* name, const float stroke[4], const float* fill) {
    int m = scene_find_gp_material(s, name);
    return m >= 0 ? m : scene_add_gp_material(s, name, stroke, fill);
}

int gpx_scene_add_2d(Scene* s) {
    // room first: the adds below then only fail on the layers' memory
    if (!scene_reserve_objects(s, s->object_count + 2) || !scene_reserve_materials(s, s->material_count + 4) ||
        !scene_reserve_gpencils(s, s->gpencil_cap + 1))
        return -1;
    int cam = scene_add_camera(s, v3(0.0f, -12.0f, 0.0f), v3(TL_DEG2RAD(90.0f), 0.0f, 0.0f));
    if (cam < 0) return -1;
    scene_rename_object(s, cam, "Camera 2D");
    static const float black[4] = { 0, 0, 0, 1 }, red[4] = { 1, 0, 0, 1 }, grey[4] = { 0.214041f, 0.214041f, 0.214041f, 1 };
    int had_fill = scene_find_gp_material(s, "Solid Fill");
    int line = gp_material_named(s, "Solid Stroke", black, NULL);
    int mred = gp_material_named(s, "Red Stroke", red, NULL);
    int fill = gp_material_named(s, "Solid Fill", black, grey);
    int before = s->material_count;
    int o = line >= 0 && mred >= 0 && fill >= 0 ? scene_add_gpencil(s, v3(0, 0, 0)) : -1;
    if (o < 0) return -1;
    if (had_fill < 0) s->materials[fill].gp.show_stroke = false; // a reused one keeps the user's settings
    Object* ob = &s->objects[o];
    int made_black = ob->mat_slots[0];
    ob->mat_slots[0] = line;
    ob->mat_slots[1] = mred;
    ob->mat_slots[2] = fill;
    ob->slot_count = 3;
    ob->active_slot = 0;
    if (made_black >= before && made_black == s->material_count - 1) // the "Black" made just now, unused
        material_free(&s->materials[--s->material_count]);
    scene_rename_object(s, o, "Stroke");
    GpData* g = object_gpencil(s, &s->objects[o]);
    if (!g) return -1;
    gp_layer_rename(g, 0, "Fills");
    if (gp_layer_add(g, "Lines") < 0) return -1;
    for (int i = 0; i < g->layer_count; i++)
        if (gp_layer_frame_insert(&g->layers[i], s->frame_start, GP_KEY_KEYFRAME, NULL) < 0) return -1;
    GpToolSettings* t = scene_gp_tool(s);
    if (!t) return -1;
    t->plane = GP_PLANE_FRONT;
    scene_set_camera(s, cam);
    scene_select_only(s, o);
    return o;
}

void gpx_view_2d_paper(View3D* v) {
    gpx_view_2d(v);
    v->shade.background = SHADING_BG_VIEWPORT;
    v->shade.background_color[0] = v->shade.background_color[1] = v->shade.background_color[2] = 0.951267f;
}
