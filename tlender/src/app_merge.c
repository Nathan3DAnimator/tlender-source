// Merging in the app (app_merge.h): the M menu, Merge by Distance as a modal with a live preview, Target Weld, Auto
// Merge after a transform, Join (Ctrl+J), Merge Meshes, and running the last one again from its panel.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app_merge.h"
#include "edit.h"
#include "i18n.h"
#include "platform.h"

MergeUi* app_merge_ui(App* app) {
    if (!app->merge) {
        MergeUi* mu = calloc(1, sizeof *mu);
        if (!mu) {
            fprintf(stderr, "[Tlender] sem memória\n");
            abort();
        }
        merge_options_default(&mu->merge);
        merge_dist_options_default(&mu->dist);
        mu->dist.order = MERGE_ORDER_BLENDER; // the same survivors and positions as Blender 5.x
        mu->dist.center = true;
        merge_seam_options_default(&mu->seams);
        mu->join_dist = 0.001f;
        mu->join_boundary = true;
        mu->redo_open = true;
        app->merge = mu;
    }
    return app->merge;
}

static void modal_free(MergeUi* mu) {
    merge_vertex_set_free(&mu->vs);
    merge_finder_free(mu->finder);
    mu->finder = NULL;
    free(mu->target);
    free(mu->fin);
    free(mu->part);
    free(mu->mark);
    mu->mark = NULL;
    mu->target = NULL;
    mu->fin = NULL;
    mu->part = NULL;
    if (mu->preview_ok) mesh_free(&mu->preview);
    mu->preview_ok = false;
    mu->count = 0;
}

void app_merge_free(App* app) {
    MergeUi* mu = app->merge;
    if (!mu) return;
    modal_free(mu);
    free(mu->hist);
    free(mu);
    app->merge = NULL;
}

// ---------------------------------------------------------------------------
// Selection history
// ---------------------------------------------------------------------------

void app_merge_history_clear(App* app) {
    if (app->merge) app->merge->hist_count = 0;
}

void app_merge_select_history(App* app, int vert, bool extend) {
    MergeUi* mu = app_merge_ui(app);
    Mesh* m = app_edit_mesh(app);
    if (!m || app->select_mode != SELECT_VERTEX || mu->hist_mesh != m) mu->hist_count = 0;
    mu->hist_mesh = m;
    if (!m || app->select_mode != SELECT_VERTEX) return;
    if (!extend) mu->hist_count = 0;
    if (vert < 0 || (uint32_t)vert >= m->vert_count) return;
    uint32_t w = 0; // the vertex moves to the end (or leaves when the click deselected it)
    for (uint32_t i = 0; i < mu->hist_count; i++)
        if (mu->hist[i] != (uint32_t)vert) mu->hist[w++] = mu->hist[i];
    mu->hist_count = w;
    if (!m->vsel[vert]) return;
    if (mu->hist_count == mu->hist_cap) {
        uint32_t cap = mu->hist_cap ? mu->hist_cap * 2 : 32;
        uint32_t* h = realloc(mu->hist, sizeof *h * cap);
        if (!h) return;
        mu->hist = h;
        mu->hist_cap = cap;
    }
    mu->hist[mu->hist_count++] = (uint32_t)vert;
}

bool app_merge_history(App* app, uint32_t* first, uint32_t* last) {
    MergeUi* mu = app_merge_ui(app);
    Mesh* m = app_edit_mesh(app);
    if (!m || mu->hist_mesh != m) return false;
    uint32_t w = 0; // only what is still there and selected counts
    for (uint32_t i = 0; i < mu->hist_count; i++)
        if (mu->hist[i] < m->vert_count && m->vsel[mu->hist[i]]) mu->hist[w++] = mu->hist[i];
    mu->hist_count = w;
    if (!w) return false;
    *first = mu->hist[0];
    *last = mu->hist[w - 1];
    return true;
}

// After a weld the vertex numbers changed: the history and the active element go.
static void mesh_edited(App* app, Mesh* m) {
    app_merge_history_clear(app);
    app->edit_active_kind = XF_ACTIVE_NONE;
    app->edit_active = 0;
    m->overlay_dirty = true;
}

static void record_redo(App* app, int kind, const char* report) {
    MergeUi* mu = app_merge_ui(app);
    mu->redo = kind;
    mu->redo_undo_pos = app->undo_pos;
    mu->redo_mode = app->mode;
    snprintf(mu->redo_report, sizeof mu->redo_report, "%s", report ? report : "");
}

bool app_merge_redo_available(App* app) {
    MergeUi* mu = app->merge;
    return mu && mu->redo != MERGE_REDO_NONE && !mu->modal && app->view.modal == MODAL_NONE &&
           app->undo_pos == mu->redo_undo_pos && app->undo_count == app->undo_pos + 1 && app->mode == mu->redo_mode;
}

// ---------------------------------------------------------------------------
// Merge (M)
// ---------------------------------------------------------------------------

void app_merge_open_menu(App* app) {
    if (app_edit_mesh(app)) app_merge_ui(app)->open_menu = true;
}

// type with the session's options; redo: the first / last vertex stored by the last run (the history is gone).
static void run_merge(App* app, int type, bool redo) {
    EDIT_EACH_RETURN(app, true, run_merge(app, type, redo));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    MergeUi* mu = app_merge_ui(app);
    MergeOptions o = mu->merge;
    o.type = (uint8_t)type;
    uint32_t first, last;
    if (!redo) {
        if (app_merge_history(app, &first, &last)) {
            o.first = first;
            o.last = last;
        } else {
            o.first = o.last = UINT32_MAX;
        }
    }
    if ((type == MERGE_AT_FIRST || type == MERGE_AT_LAST) && (o.first == UINT32_MAX || o.last == UINT32_MAX)) {
        app_set_status(app, TR("No primeiro / No último precisam de vértices selecionados com cliques (histórico de seleção)"));
        return;
    }
    mat4 inv;
    if (mat4_inverse(object_matrix(&app->scene.objects[app->edit_object]), &inv))
        o.cursor = mat4_mul_point(inv, app->scene.cursor);
    MergeStats st;
    int removed = mesh_merge_selected(m, &o, &st);
    if (removed < 0) {
        app_set_status(app, TR("Selecione vértices para mesclar"));
        return;
    }
    mu->merge = o;
    mesh_edited(app, m);
    undo_push(app, N_("Mesclar"));
    char rep[96];
    snprintf(rep, sizeof rep, TR("%d vértice(s) removido(s)"), removed);
    record_redo(app, MERGE_REDO_MERGE, rep);
    app_set_status(app, "%s", rep);
}

void app_merge(App* app, int type) { run_merge(app, type, false); }

static void run_by_distance(App* app) {
    EDIT_EACH_RETURN(app, true, run_by_distance(app));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    MergeUi* mu = app_merge_ui(app);
    if (!mesh_selected_vert_count(m)) {
        app_set_status(app, TR("Selecione vértices para mesclar"));
        return;
    }
    MergeStats st;
    uint32_t n = mesh_merge_by_distance(m, &mu->dist, &st);
    mesh_edited(app, m);
    undo_push(app, N_("Mesclar por distância"));
    char rep[96];
    snprintf(rep, sizeof rep, TR("%u vértice(s) removido(s) (%.1f ms)"), n, st.ms);
    record_redo(app, MERGE_REDO_DISTANCE, rep);
    app_set_status(app, "%s", rep);
}

void app_merge_by_distance(App* app) {
    app_merge_ui(app)->dist.order = MERGE_ORDER_BLENDER; // the menu's one: Blender's survivors
    run_by_distance(app);
}

// ---------------------------------------------------------------------------
// The modal tools
// ---------------------------------------------------------------------------

bool app_merge_modal_running(const App* app) { return app->merge && app->merge->modal != MERGE_MODAL_NONE; }

// World units per screen pixel at a point (the distance the mouse sets).
static float world_per_pixel(const View3D* v, vec3 p) {
    float sx, sy;
    if (!view3d_project(v, p, &sx, &sy)) return 0.001f;
    vec3 ro, rd, ro2, rd2;
    view3d_ray(v, sx, sy, &ro, &rd);
    view3d_ray(v, sx + 100.0f, sy, &ro2, &rd2);
    float t = v3_dot(v3_sub(p, ro), rd);
    vec3 a = v3_add(ro, v3_scale(rd, t)), b = v3_add(ro2, v3_scale(rd2, t)), d = v3_sub(b, a);
    float w = sqrtf(v3_dot(d, d)) / 100.0f;
    return w > 1e-9f ? w : 0.001f;
}

// 1, 2, 5 x 10^n (Ctrl while dragging).
static float snap_125(float d) {
    if (d <= 0.0f) return 0.0f;
    float e = floorf(log10f(d)), p = powf(10.0f, e), k = d / p;
    k = k < 1.5f ? 1.0f : (k < 3.5f ? 2.0f : (k < 7.5f ? 5.0f : 10.0f));
    return k * p;
}

static Mesh* modal_mesh(App* app) {
    MergeUi* mu = app->merge;
    return mu->modal == MERGE_MODAL_MESHES ? (mu->preview_ok ? &mu->preview : NULL) : app_edit_mesh(app);
}

static bool modal_points(App* app) {
    MergeUi* mu = app->merge;
    Mesh* m = modal_mesh(app);
    if (!m) return false;
    merge_vertex_set_free(&mu->vs);
    bool ok = mu->modal == MERGE_MODAL_MESHES ? merge_vertex_set_seams(&mu->vs, m, mu->part, &mu->seams)
                                              : merge_vertex_set_dist(&mu->vs, m, mu->dist.unselected);
    merge_finder_reset(mu->finder);
    mu->solved = false;
    return ok;
}

static void modal_solve(App* app) {
    MergeUi* mu = app->merge;
    Mesh* m = modal_mesh(app);
    if (!m) return;
    double t0 = tl_time_seconds();
    bool dist = mu->modal == MERGE_MODAL_DISTANCE;
    mu->merged = merge_vertex_set_solve(&mu->vs, m, mu->finder, mu->cur, MERGE_ORDER_INDEX,
                                        dist ? mu->dist.center : mu->seams.center, mu->target, mu->fin);
    mu->groups = 0; // the targets of the merged vertices, each once
    uint8_t* mark = mu->mark;
    if (mark) {
        memset(mark, 0, m->vert_count);
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (mu->target[v] != v && !mark[mu->target[v]]) {
                mark[mu->target[v]] = 1;
                mu->groups++;
            }
    }
    mu->draw.world = mu->modal == MERGE_MODAL_MESHES ? mu->preview_world : object_matrix(&app->scene.objects[app->edit_object]);
    mu->draw.co = m->co;
    mu->draw.target = mu->target;
    mu->draw.fin = mu->fin;
    mu->draw.count = m->vert_count;
    mu->draw.merged = mu->merged;
    mu->draw.serial++;
    mu->solve_ms = (tl_time_seconds() - t0) * 1000.0;
    mu->solved = true;
    mu->solved_dist = mu->cur;
}

static bool modal_alloc(MergeUi* mu, uint32_t count) {
    free(mu->target);
    free(mu->fin);
    free(mu->mark);
    mu->mark = malloc(count ? count : 1);
    mu->target = malloc(sizeof *mu->target * (count ? count : 1));
    mu->fin = malloc(sizeof *mu->fin * (count ? count : 1));
    mu->count = count;
    if (!mu->finder) mu->finder = merge_finder_new(2.0f);
    return mu->target && mu->fin && mu->mark && mu->finder;
}

static void modal_start(App* app, int modal, vec3 world_center, float d0) {
    MergeUi* mu = app->merge;
    ImGuiIO* io = igGetIO_Nil();
    mu->modal = modal;
    mu->x0 = io->MousePos.x;
    mu->y0 = io->MousePos.y;
    mu->d0 = mu->cur = d0;
    mu->wpp = world_per_pixel(&app->view, world_center);
    mu->solved = false;
}

static void modal_end(App* app) {
    MergeUi* mu = app->merge;
    mu->modal = MERGE_MODAL_NONE;
    mu->tw_drag = false;
    modal_free(mu);
    app->view.header[0] = '\0';
}

void app_merge_distance_modal(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m || app->view.modal != MODAL_NONE || app_merge_modal_running(app)) return;
    MergeUi* mu = app_merge_ui(app);
    if (!mesh_selected_vert_count(m)) {
        app_set_status(app, TR("Selecione vértices para mesclar"));
        return;
    }
    vec3 median;
    if (!app_edit_median(app, &median)) return;
    median = mat4_mul_point(object_matrix(&app->scene.objects[app->edit_object]), median);
    mu->modal = MERGE_MODAL_DISTANCE;
    if (!modal_alloc(mu, m->vert_count) || !modal_points(app)) {
        modal_end(app);
        return;
    }
    modal_start(app, MERGE_MODAL_DISTANCE, median, mu->dist.dist);
}

void app_merge_meshes_modal(App* app) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT || app_merge_modal_running(app)) return;
    MergeUi* mu = app_merge_ui(app);
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_MESH ||
        s->objects[s->active].mesh < 0) {
        app_set_status(app, TR("O objeto ativo precisa ser uma malha"));
        return;
    }
    const Object* act = &s->objects[s->active];
    scene_update_world(s);
    mat4 world = object_matrix(act), inv;
    if (!mat4_inverse(world, &inv)) return;
    modal_free(mu);
    mesh_copy(&mu->preview, &s->meshes[act->mesh]);
    mu->preview_ok = true;
    int parts = 0;
    uint32_t cap = mu->preview.vert_count;
    mu->part = calloc(cap ? cap : 1, sizeof *mu->part);
    for (int i = 0; i < s->object_count && mu->part; i++) { // the same order as Join
        const Object* o = &s->objects[i];
        if (i == s->active || !o->selected || o->type != OBJ_MESH || o->mesh < 0 || o->mesh == act->mesh) continue;
        uint32_t before = mu->preview.vert_count;
        if (!mesh_join_append(&mu->preview, &s->meshes[o->mesh], mat4_mul(inv, object_matrix(o)), NULL, 0)) continue;
        parts++;
        uint32_t* np = realloc(mu->part, sizeof *np * (mu->preview.vert_count ? mu->preview.vert_count : 1));
        if (!np) break;
        mu->part = np;
        for (uint32_t v = before; v < mu->preview.vert_count; v++) mu->part[v] = (uint32_t)parts;
    }
    if (!parts || !mu->part) {
        modal_free(mu);
        app_set_status(app, TR("Selecione as malhas para mesclar e, por último, a malha ativa"));
        return;
    }
    mesh_rebuild(&mu->preview);
    mu->preview_world = world;
    mu->modal = MERGE_MODAL_MESHES;
    if (!modal_alloc(mu, mu->preview.vert_count) || !modal_points(app)) {
        modal_end(app);
        return;
    }
    vec3 c = mat4_mul_point(world, v3_scale(v3_add(mu->preview.bmin, mu->preview.bmax), 0.5f));
    modal_start(app, MERGE_MODAL_MESHES, c, mu->seams.dist);
}

void app_merge_target_weld(App* app) {
    if (!app_edit_mesh(app) || app->view.modal != MODAL_NONE || app_merge_modal_running(app)) return;
    MergeUi* mu = app_merge_ui(app);
    mu->modal = MERGE_MODAL_TARGET;
    mu->tw_drag = false;
    mu->tw_src = mu->tw_hover = -1;
}

// Applies what the distance modal shows.
static void confirm_distance(App* app) {
    MergeUi* mu = app->merge;
    Mesh* m = app_edit_mesh(app);
    if (!m || !mu->solved) return;
    mu->dist.dist = mu->cur;
    mu->dist.order = MERGE_ORDER_INDEX; // what the preview showed (Adjust Last Operation runs the same)
    MergeStats st;
    uint32_t removed = 0;
    if (mu->merged) {
        MergeWeldOptions w = mu->dist.weld;
        if (w.uv == MERGE_UV_AVERAGE) w.uv = MERGE_UV_KEEP;
        if (mesh_weld(m, mu->target, mu->fin, &w, &st)) removed = st.verts_removed;
    }
    mesh_edited(app, m);
    undo_push(app, N_("Mesclar por distância"));
    char rep[96];
    snprintf(rep, sizeof rep, TR("%u vértice(s) removido(s)"), removed);
    record_redo(app, MERGE_REDO_DISTANCE, rep);
    app_set_status(app, "%s", rep);
}

static void release_freed(App* app, MergeJoinResult* r) {
    for (int i = 0; i < r->freed_count; i++) {
        Mesh* fm = &app->scene.meshes[r->freed[i]];
        renderer_release_mesh(&app->renderer, &app->vk, fm); // destroyed once frames in flight finish
        mesh_free(fm);
    }
    free(r->freed);
    r->freed = NULL;
}

static void run_merge_meshes(App* app) {
    MergeUi* mu = app_merge_ui(app);
    MergeJoinResult r;
    if (!scene_join_objects(&app->scene, &mu->seams, &r)) {
        app_set_status(app, TR("Selecione as malhas para mesclar e, por último, a malha ativa"));
        return;
    }
    release_freed(app, &r);
    undo_push(app, N_("Mesclar malhas"));
    char rep[96];
    snprintf(rep, sizeof rep, TR("%d objeto(s) mesclado(s), %u vértice(s) soldado(s)"), r.joined, r.welded);
    record_redo(app, MERGE_REDO_MESHES, rep);
    app_set_status(app, "%s", rep);
}

static void run_join(App* app) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) return;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_MESH ||
        !s->objects[s->active].selected) {
        app_set_status(app, TR("O objeto ativo precisa ser uma malha selecionada"));
        return;
    }
    MergeUi* mu = app_merge_ui(app);
    MergeSeamOptions w;
    merge_seam_options_default(&w);
    w.dist = mu->join_dist;
    w.boundary_only = mu->join_boundary;
    MergeJoinResult r;
    if (!scene_join_objects(s, mu->join_weld ? &w : NULL, &r)) {
        app_set_status(app, TR("Selecione as malhas para unir e, por último, a malha ativa"));
        return;
    }
    release_freed(app, &r);
    undo_push(app, N_("Unir"));
    char rep[96];
    if (mu->join_weld) snprintf(rep, sizeof rep, TR("%d objeto(s) unido(s), %u vértice(s) soldado(s)"), r.joined, r.welded);
    else snprintf(rep, sizeof rep, TR("%d objeto(s) unido(s)"), r.joined);
    record_redo(app, MERGE_REDO_JOIN, rep);
    app_set_status(app, "%s", rep);
}

void app_join(App* app) { run_join(app); }

static void target_weld_apply(App* app, Mesh* m) {
    MergeUi* mu = app->merge;
    uint32_t* tgt = malloc(sizeof *tgt * m->vert_count);
    if (!tgt) return;
    for (uint32_t v = 0; v < m->vert_count; v++) tgt[v] = v;
    if (mu->tw_kind == SELECT_EDGE) { // the two ends onto the target edge's (the nearer pairing; a shared end stays)
        uint32_t a, b, c, d; // loose edges too (after the face edges)
        if (!mesh_edge_verts(m, (uint32_t)mu->tw_src, &a, &b) || !mesh_edge_verts(m, (uint32_t)mu->tw_hover, &c, &d)) {
            free(tgt);
            return;
        }
        if (a == c) tgt[b] = d;
        else if (a == d) tgt[b] = c;
        else if (b == c) tgt[a] = d;
        else if (b == d) tgt[a] = c;
        else {
            vec3 ac = v3_sub(m->co[a], m->co[c]), bd = v3_sub(m->co[b], m->co[d]);
            vec3 ad = v3_sub(m->co[a], m->co[d]), bc = v3_sub(m->co[b], m->co[c]);
            bool straight = sqrtf(v3_dot(ac, ac)) + sqrtf(v3_dot(bd, bd)) <= sqrtf(v3_dot(ad, ad)) + sqrtf(v3_dot(bc, bc));
            tgt[a] = straight ? c : d;
            tgt[b] = straight ? d : c;
        }
    } else {
        tgt[mu->tw_src] = (uint32_t)mu->tw_hover;
    }
    MergeWeldOptions w = mu->merge.weld;
    if (w.uv == MERGE_UV_AVERAGE) w.uv = MERGE_UV_KEEP;
    MergeStats st;
    if (mesh_weld(m, tgt, NULL, &w, &st)) {
        mesh_edited(app, m);
        undo_push(app, N_("Solda no alvo"));
        app_set_status(app, TR("Solda no alvo: %u vértice(s) juntado(s)"), st.verts_removed);
    }
    free(tgt);
}

static bool target_weld_input(App* app, float mx, float my, bool hover) {
    MergeUi* mu = app->merge;
    Mesh* m = app_edit_mesh(app);
    if (!m) {
        modal_end(app);
        return false;
    }
    const Object* o = &app->scene.objects[app->edit_object];
    int kind = app->select_mode == SELECT_EDGE ? SELECT_EDGE : SELECT_VERTEX;
    snprintf(app->view.header, sizeof app->view.header, "%s",
             mu->tw_drag ? TR("Solda no alvo: solte sobre o alvo para juntar   Clique direito / Esc: cancelar")
                         : kind == SELECT_EDGE ? TR("Solda no alvo: arraste uma aresta até outra   Esc / clique direito: sair")
                                               : TR("Solda no alvo: arraste um vértice até outro   Esc / clique direito: sair"));
    bool esc = igIsKeyPressed_Bool(ImGuiKey_Escape, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false);
    if (mu->tw_drag) {
        int h = hover ? edit_pick(&app->view, o, m, (SelectMode)mu->tw_kind, mx, my) : -1;
        mu->tw_hover = h == mu->tw_src ? -1 : h;
        if (esc) {
            mu->tw_drag = false;
            return true;
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            mu->tw_drag = false;
            if (mu->tw_hover >= 0) target_weld_apply(app, m);
            mu->tw_hover = -1;
        }
        return true;
    }
    if (esc) {
        modal_end(app);
        return true;
    }
    mu->tw_hover = hover ? edit_pick(&app->view, o, m, (SelectMode)kind, mx, my) : -1;
    if (hover && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !igGetIO_Nil()->KeyAlt && mu->tw_hover >= 0) {
        mu->tw_drag = true;
        mu->tw_kind = kind;
        mu->tw_src = mu->tw_hover;
        mu->tw_hover = -1;
        return true;
    }
    return igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && hover; // a click on nothing does nothing
}

bool app_merge_modal_input(App* app, float mx, float my, bool hover) {
    MergeUi* mu = app->merge;
    if (!mu || !mu->modal) return false;
    if (mu->modal == MERGE_MODAL_TARGET) return target_weld_input(app, mx, my, hover);
    ImGuiIO* io = igGetIO_Nil();
    if (!modal_mesh(app) || (mu->modal == MERGE_MODAL_DISTANCE && !app_edit_mesh(app)) ||
        (mu->modal == MERGE_MODAL_MESHES && app->mode != MODE_OBJECT)) {
        modal_end(app);
        return false;
    }
    // the distance: the mouse to the right adds (Shift: a tenth as fast), the wheel scales it, Ctrl snaps to 1-2-5
    static bool s_shift;
    if (io->KeyShift != s_shift || io->MouseWheel != 0.0f) { // re-anchored: no jump
        mu->d0 = mu->cur;
        mu->x0 = mx;
        s_shift = io->KeyShift;
        if (io->MouseWheel != 0.0f) mu->d0 = mu->d0 > 0.0f ? mu->d0 * powf(1.25f, io->MouseWheel) : mu->wpp;
    }
    float d = mu->d0 + (mx - mu->x0) * mu->wpp * (io->KeyShift ? 0.1f : 1.0f);
    d = d < 0.0f ? 0.0f : d;
    if (io->KeyCtrl) d = snap_125(d);
    mu->cur = d;
    bool rebuild = false;
    if (mu->modal == MERGE_MODAL_DISTANCE) {
        if (igIsKeyPressed_Bool(ImGuiKey_U, false)) {
            mu->dist.unselected = !mu->dist.unselected;
            rebuild = true;
        }
        if (igIsKeyPressed_Bool(ImGuiKey_C, false)) {
            mu->dist.center = !mu->dist.center;
            mu->solved = false;
        }
    } else {
        if (igIsKeyPressed_Bool(ImGuiKey_B, false)) {
            mu->seams.boundary_only = !mu->seams.boundary_only;
            rebuild = true;
        }
        if (igIsKeyPressed_Bool(ImGuiKey_N, false)) {
            mu->seams.max_angle = mu->seams.max_angle < (float)TL_PI - 1e-4f ? (float)TL_PI : TL_DEG2RAD(60.0f);
            rebuild = true;
        }
        if (igIsKeyPressed_Bool(ImGuiKey_S, false)) mu->seams.weld.seams = !mu->seams.weld.seams;
        if (igIsKeyPressed_Bool(ImGuiKey_C, false)) {
            mu->seams.center = !mu->seams.center;
            mu->solved = false;
        }
    }
    if (rebuild && !modal_points(app)) {
        modal_end(app);
        return true;
    }
    if (!mu->solved || mu->solved_dist != mu->cur) modal_solve(app);
    uint32_t involved = mu->merged + mu->groups;
    if (mu->modal == MERGE_MODAL_DISTANCE)
        snprintf(app->view.header, sizeof app->view.header,
                 TR("Mesclar por distância: %.5f m   %u vértices → %u   U: não selecionados %s   C: no meio %s   "
                    "Ctrl: encaixar  Shift: fino  Roda: escala   Clique/Enter: confirmar   Esc: cancelar"),
                 mu->cur, involved, mu->groups, mu->dist.unselected ? TR("(sim)") : TR("(não)"),
                 mu->dist.center ? TR("(sim)") : TR("(não)"));
    else
        snprintf(app->view.header, sizeof app->view.header,
                 TR("Mesclar malhas: %.5f m   %u vértices → %u   B: só bordas %s   N: ângulo %s   S: seams %s   "
                    "C: no meio %s   Clique/Enter: confirmar   Esc: cancelar"),
                 mu->cur, involved, mu->groups, mu->seams.boundary_only ? TR("(sim)") : TR("(não)"),
                 mu->seams.max_angle < (float)TL_PI - 1e-4f ? TR("(sim)") : TR("(não)"),
                 mu->seams.weld.seams ? TR("(sim)") : TR("(não)"), mu->seams.center ? TR("(sim)") : TR("(não)"));
    bool confirm = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
                   igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false);
    bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL);
    if (confirm) {
        if (mu->modal == MERGE_MODAL_DISTANCE) {
            confirm_distance(app);
        } else {
            mu->seams.dist = mu->cur;
            modal_free(mu); // the preview goes; Join + seams does the same on the scene
            run_merge_meshes(app);
        }
        modal_end(app);
    } else if (cancel) {
        modal_end(app);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Auto Merge, Adjust Last Operation
// ---------------------------------------------------------------------------

void app_merge_after_transform(App* app) {
    EDIT_EACH_RETURN(app, true, app_merge_after_transform(app));
    Mesh* m = app_edit_mesh(app);
    Scene* s = &app->scene;
    if (!m || !s->auto_merge) return;
    MergeStats st;
    uint32_t n = mesh_auto_merge(m, s->auto_merge_dist, s->auto_merge_split, &st);
    if (!n && !st.edges_split && !st.faces_cut) return;
    mesh_edited(app, m);
    if (st.edges_split || st.faces_cut)
        app_set_status(app, TR("Auto Merge: %u vértice(s), %u aresta(s) e %u face(s) divididas"), n, st.edges_split,
                       st.faces_cut);
    else
        app_set_status(app, TR("Auto Merge: %u vértice(s) juntado(s)"), n);
}

void app_auto_merge_toggle(App* app) {
    app->scene.auto_merge = !app->scene.auto_merge;
    app->modified = true;
}

void app_merge_redo(App* app) {
    if (!app_merge_redo_available(app)) return;
    MergeUi* mu = app->merge;
    int kind = mu->redo;
    app_undo(app); // back to before it, then again with the settings the panel changed
    switch (kind) {
    case MERGE_REDO_MERGE: run_merge(app, mu->merge.type, true); break;
    case MERGE_REDO_DISTANCE: run_by_distance(app); break;
    case MERGE_REDO_JOIN: run_join(app); break;
    case MERGE_REDO_MESHES: run_merge_meshes(app); break;
    default: break;
    }
}

const MergePreview* app_merge_preview(const App* app) {
    const MergeUi* mu = app->merge;
    if (!mu || (mu->modal != MERGE_MODAL_DISTANCE && mu->modal != MERGE_MODAL_MESHES) || !mu->solved) return NULL;
    return &mu->draw;
}
