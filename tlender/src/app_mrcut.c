// The cut and topology tools of the market (app_mrcut.h, MR-C).
#include "app_mrcut.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_hs.h"
#include "app_meshtool.h"
#include "edit.h"
#include "i18n.h"
#include "mesh_ops.h"
#include "mesh_ops_util.h"
#include "ui.h"

typedef struct MrCut {
    // tool settings (the session's)
    float step;          // Multi-Cut: the snapping step along an edge (0.25)
    int hole_fill;       // HoleFill
    bool weld_center;    // Target Weld: in the middle (Ctrl flips it)
    ConnectParams connect;
    bool smart_fuse;     // Smart Extrude: the boolean where it crosses
    // Multi-Cut: the points clicked, the one under the mouse, the loop under the mouse (Ctrl)
    KnifePoint* pts;
    int count, cap;
    KnifePoint hover;
    bool hover_ok, loop_mode;
    float hover_t;       // on an edge: the fraction shown
    uint32_t loop_edge, loop_from;
    float loop_t;
    vec3 (*seg)[2];
    uint32_t nseg, segcap;
    float lmx, lmy;
    bool lctrl, lshift;
    // Close Hole: the holes of the mesh (cached per revision) and the one under the mouse
    const Mesh* holes_mesh;
    uint32_t holes_rev;
    uint32_t* hole_verts;  // the loops one after another
    uint32_t* hole_start;  // per hole: its start in hole_verts (count + 1 entries)
    uint32_t* hole_edge;   // per hole: a border edge of it
    uint32_t hole_count;
    int hot_hole;
    // Stitch / Target Weld: the drag
    bool drag;
    int kind;              // Target Weld: TargetWeldKind of the source
    int src, dst;          // element under the press / under the mouse while dragging (-1)
    int hot;               // element under the mouse before the press (-1)
    uint32_t *pa, *pb;
    uint32_t npairs, paircap;
    // Connect / Smart Extrude modal
    int modal_tool;
    float x0, y0, sdx, sdy, wscale;
    ConnectParams c0;
    bool big;              // Smart Extrude on a large mesh: the boolean on release
} MrCut;

static MrCut g_mc;
static bool g_mc_init;

static MrCut* mc(void) {
    if (!g_mc_init) {
        memset(&g_mc, 0, sizeof g_mc);
        g_mc.step = 0.25f;
        g_mc.hole_fill = HOLE_NGON;
        connect_params_default(&g_mc.connect);
        g_mc.smart_fuse = true;
        g_mc.hot_hole = -1;
        g_mc.src = g_mc.dst = g_mc.hot = -1;
        g_mc_init = true;
    }
    return &g_mc;
}

void app_mrcut_free(App* app) {
    (void)app;
    MrCut* c = mc();
    free(c->pts), free(c->seg), free(c->hole_verts), free(c->hole_start), free(c->hole_edge), free(c->pa), free(c->pb);
    g_mc_init = false;
}

void app_mrcut_reset(App* app) {
    (void)app;
    MrCut* c = mc();
    c->count = 0;
    c->hover_ok = false;
    c->nseg = 0;
    c->drag = false;
    c->src = c->dst = c->hot = -1;
    c->hot_hole = -1;
    c->npairs = 0;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static mat4 obj_mat(App* app) {
    Object* o = app_mode_object(app);
    return o ? object_matrix(o) : mat4_identity();
}
static mat4 obj_inv(App* app) {
    mat4 inv = mat4_identity();
    mat4_inverse(obj_mat(app), &inv);
    return inv;
}
static bool proj(App* app, vec3 local, float* x, float* y) {
    return view3d_project(&app->view, mat4_mul_point(obj_mat(app), local), x, y);
}
static float seg_param(float mx, float my, float ax, float ay, float bx, float by, float* dist) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float t = l2 > 0.0f ? ((mx - ax) * dx + (my - ay) * dy) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    *dist = hypotf(mx - (ax + dx * t), my - (ay + dy * t));
    return t;
}
static bool key(int k) { return igIsKeyPressed_Bool((ImGuiKey)k, false); }
static void set_header(App* app, const char* text) { snprintf(app->view.header, sizeof app->view.header, "%s", text); }

// The face under the mouse (ray through the cached BVH), its hit point in mesh space.
static bool face_under(App* app, float mx, float my, uint32_t* f, vec3* hit) {
    const MeshBvh* bvh = app_hs_bvh(app);
    if (!bvh) return false;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    mat4 inv = obj_inv(app);
    return mesh_bvh_ray(bvh, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), f, hit) >= 0.0f;
}

// The boundary edge nearest the mouse on screen within r pixels (-1).
static int boundary_edge_at(App* app, const Mesh* m, const MeshTopo* t, float mx, float my, float r) {
    int best = -1;
    float bd = r;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (mt_ecount(t, e) != 1) continue;
        float ax, ay, bx, by, d;
        if (!proj(app, m->co[m->edges[e][0]], &ax, &ay) || !proj(app, m->co[m->edges[e][1]], &bx, &by)) continue;
        seg_param(mx, my, ax, ay, bx, by, &d);
        if (d < bd) bd = d, best = (int)e;
    }
    return best;
}

// ---------------------------------------------------------------------------
// Multi-Cut
// ---------------------------------------------------------------------------

static void mc_hover(App* app, Mesh* m, float mx, float my) {
    MrCut* c = mc();
    ImGuiIO* io = igGetIO_Nil();
    c->loop_mode = io->KeyCtrl;
    if (mx == c->lmx && my == c->lmy && io->KeyCtrl == c->lctrl && io->KeyShift == c->lshift && c->hover_ok) return;
    c->lmx = mx, c->lmy = my, c->lctrl = io->KeyCtrl, c->lshift = io->KeyShift;
    c->hover_ok = false;
    c->nseg = 0;
    const MeshTopo* t = app_hs_topo(app);
    uint32_t f;
    vec3 hit;
    if (!t || !face_under(app, mx, my, &f, &hit)) return;
    float sc = app->ui_scale;
    uint32_t s = m->face_start[f], n = m->face_size[f];
    // the nearest edge of the face on screen, and where along it
    uint32_t be = MT_NONE, bi = 0;
    float bd = 1e30f, bt = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        float ax, ay, bx, by, d;
        if (!proj(app, m->co[m->loops[s + i]], &ax, &ay) || !proj(app, m->co[m->loops[s + (i + 1) % n]], &bx, &by)) continue;
        float tt = seg_param(mx, my, ax, ay, bx, by, &d);
        if (d < bd) bd = d, be = t->le[s + i], bt = tt, bi = i;
    }
    if (be == MT_NONE) return;
    uint32_t va = m->loops[s + bi], vb = m->loops[s + (bi + 1) % n];
    float step = c->step > 0.0f ? c->step : 0.25f;
    if (c->loop_mode) { // Ctrl: an edge loop through the ring of the nearest edge (Ctrl+Shift: in the middle)
        float lt = io->KeyShift ? 0.5f : roundf(bt / step) * step;
        lt = lt < 0.02f ? step < 0.5f ? step : 0.5f : (lt > 0.98f ? 1.0f - (step < 0.5f ? step : 0.5f) : lt);
        c->loop_edge = be;
        c->loop_from = va;
        c->loop_t = lt;
        c->hover_t = lt;
        if (c->segcap < 4096) {
            free(c->seg);
            c->seg = malloc(sizeof *c->seg * 4096);
            c->segcap = c->seg ? 4096 : 0;
        }
        c->nseg = c->seg ? mesh_insert_loop_preview(m, t, be, va, lt, c->seg, c->segcap) : 0;
        c->hover_ok = c->nseg > 0;
        c->hover.co = mo_lerp(m->co[va], m->co[vb], lt);
        return;
    }
    // a vertex of the face within 12 px
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = m->loops[s + i];
        float x, y;
        if (proj(app, m->co[v], &x, &y) && hypotf(x - mx, y - my) < 12.0f * sc) {
            c->hover = (KnifePoint){ m->co[v], KNIFE_HIT_VERT, v };
            c->hover_ok = true;
            return;
        }
    }
    if (bd < 14.0f * sc) { // on the edge: snapped to the step (Shift: free); the ends are the vertices
        float tt = io->KeyShift ? bt : roundf(bt / step) * step;
        c->hover_t = tt;
        if (tt <= 1e-4f || tt >= 1.0f - 1e-4f) {
            uint32_t v = tt <= 1e-4f ? va : vb;
            c->hover = (KnifePoint){ m->co[v], KNIFE_HIT_VERT, v };
        } else {
            c->hover = (KnifePoint){ mo_lerp(m->co[va], m->co[vb], tt), KNIFE_HIT_EDGE, be };
        }
        c->hover_ok = true;
        return;
    }
    if (c->count > 0) { // inside a face only between edge points (a path through it)
        c->hover = (KnifePoint){ hit, KNIFE_HIT_FACE, f };
        c->hover_ok = true;
    }
}

static void mc_finish(App* app, bool confirm) {
    MrCut* c = mc();
    if (confirm && c->count >= 2 && app_edit_mesh(app)) {
        HsCall call;
        memset(&call, 0, sizeof call);
        call.op = HSOP_MULTICUT;
        call.p.multicut.pts = c->pts;
        call.p.multicut.count = c->count;
        call.p.multicut.view = v3_norm(mat4_mul_dir(obj_inv(app), app->view.forward));
        app_hs_run(app, &call);
    }
    c->count = 0;
    c->hover_ok = false;
    c->lmx = -1e9f;
    app->view.header[0] = '\0';
}

static bool mc_input(App* app, Mesh* m, float mx, float my, bool hover) {
    MrCut* c = mc();
    if (hover) mc_hover(app, m, mx, my);
    bool active = c->count > 0;
    if (active) {
        if (input_action(app, KM_MODAL_CONFIRM) || key(ImGuiKey_KeypadEnter) ||
            igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
            mc_finish(app, true);
            return true;
        }
        if (key(ImGuiKey_Escape)) {
            mc_finish(app, false);
            return true;
        }
        if (key(ImGuiKey_Backspace)) {
            c->count--;
            return true;
        }
        set_header(app, TR("Multi-Cut: clique adiciona pontos  Enter / clique direito: cortar  Backspace: desfazer o ponto  "
                           "Esc: cancelar"));
    }
    if (!hover || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return active;
    if (!c->hover_ok) return active; // nothing there: the selection (or nothing while cutting)
    if (c->loop_mode) { // Ctrl+click: the loop right away
        if (active) mc_finish(app, true);
        Mesh* mm = app_edit_mesh(app);
        if (!mm || c->loop_edge >= mm->edge_count) return true;
        HsCall call;
        memset(&call, 0, sizeof call);
        call.op = HSOP_INSERT_LOOP;
        uint32_t a = c->loop_from, b = mm->edges[c->loop_edge][0] == a ? mm->edges[c->loop_edge][1] : mm->edges[c->loop_edge][0];
        call.p.iloop.a = mm->co[a];
        call.p.iloop.b = mm->co[b];
        call.p.iloop.t = c->loop_t;
        app_hs_run(app, &call);
        c->lmx = -1e9f;
        return true;
    }
    if (c->count > 0) { // the same point again: nothing
        const KnifePoint* l = &c->pts[c->count - 1];
        if (l->kind == c->hover.kind && l->index == c->hover.index && mo_dist(l->co, c->hover.co) < 1e-6f) return true;
    }
    if (c->count == 0 && c->hover.kind == KNIFE_HIT_FACE) return false;
    if (c->count == c->cap) {
        int nc = c->cap ? c->cap * 2 : 16;
        KnifePoint* np = realloc(c->pts, sizeof *np * (size_t)nc);
        if (!np) return true;
        c->pts = np, c->cap = nc;
    }
    c->pts[c->count++] = c->hover;
    return true;
}

// ---------------------------------------------------------------------------
// Close Hole
// ---------------------------------------------------------------------------

static void holes_cache(App* app, const Mesh* m) {
    MrCut* c = mc();
    if (c->holes_mesh == m && c->holes_rev == m->revision && c->hole_start) return;
    const MeshTopo* t = app_hs_topo(app);
    c->hole_count = 0;
    c->hot_hole = -1;
    free(c->hole_verts), free(c->hole_start), free(c->hole_edge);
    c->hole_verts = c->hole_start = c->hole_edge = NULL;
    c->holes_mesh = m;
    c->holes_rev = m->revision;
    if (!t) return;
    uint32_t nb = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) nb += mt_ecount(t, e) == 1 ? 1 : 0;
    c->hole_verts = malloc(sizeof *c->hole_verts * (nb + 1));
    c->hole_start = malloc(sizeof *c->hole_start * (nb + 2));
    c->hole_edge = malloc(sizeof *c->hole_edge * (nb + 1));
    uint8_t* seen = calloc(m->edge_count + 1, 1);
    uint32_t* tmp = malloc(sizeof *tmp * (m->vert_count + 1));
    if (!c->hole_verts || !c->hole_start || !c->hole_edge || !seen || !tmp) {
        free(seen), free(tmp);
        return;
    }
    uint32_t used = 0;
    c->hole_start[0] = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (seen[e] || mt_ecount(t, e) != 1) continue;
        uint32_t n = mesh_hole_loop(m, t, e, tmp, m->vert_count + 1);
        seen[e] = 1;
        if (!n || used + n > nb) continue;
        for (uint32_t i = 0; i < n; i++) { // its edges seen
            uint32_t ee = mesh_topo_find_edge(t, tmp[i], tmp[(i + 1) % n]);
            if (ee != MT_NONE) seen[ee] = 1;
        }
        memcpy(c->hole_verts + used, tmp, sizeof *tmp * n);
        used += n;
        c->hole_edge[c->hole_count] = e;
        c->hole_start[++c->hole_count] = used;
    }
    free(seen), free(tmp);
}

static bool in_poly(float px, float py, const ImVec2_c* p, int n) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((p[i].y > py) != (p[j].y > py) && px < (p[j].x - p[i].x) * (py - p[i].y) / (p[j].y - p[i].y) + p[i].x) in = !in;
    return in;
}

// The hole under the mouse: one whose outline on screen holds the mouse (the smallest), else the one with a border
// edge within 24 px.
static void hole_hover(App* app, const Mesh* m, float mx, float my) {
    MrCut* c = mc();
    holes_cache(app, m);
    c->hot_hole = -1;
    float best_area = 1e30f, best_d = 24.0f * app->ui_scale;
    int near = -1;
    ImVec2_c* pts = NULL;
    uint32_t cap = 0;
    for (uint32_t h = 0; h < c->hole_count; h++) {
        uint32_t s = c->hole_start[h], n = c->hole_start[h + 1] - s;
        if (n > cap) {
            free(pts);
            cap = n * 2;
            pts = malloc(sizeof *pts * cap);
            if (!pts) return;
        }
        bool ok = true;
        float area = 0.0f;
        for (uint32_t i = 0; i < n && ok; i++) ok = proj(app, m->co[c->hole_verts[s + i]], &pts[i].x, &pts[i].y);
        if (!ok) continue;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t j = (i + 1) % n;
            area += pts[i].x * pts[j].y - pts[j].x * pts[i].y;
            float d;
            seg_param(mx, my, pts[i].x, pts[i].y, pts[j].x, pts[j].y, &d);
            if (d < best_d) best_d = d, near = (int)h;
        }
        area = fabsf(area) * 0.5f;
        if (in_poly(mx, my, pts, (int)n) && area < best_area) best_area = area, c->hot_hole = (int)h;
    }
    free(pts);
    if (c->hot_hole < 0) c->hot_hole = near;
}

static bool hole_input(App* app, Mesh* m, float mx, float my, bool hover) {
    MrCut* c = mc();
    if (!hover) return false;
    hole_hover(app, m, mx, my);
    if (!igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || c->hot_hole < 0) return false;
    uint32_t h = (uint32_t)c->hot_hole, s = c->hole_start[h], n = c->hole_start[h + 1] - s;
    if (c->hole_fill == HOLE_GRID && (n < 4 || n % 2)) {
        app_set_status(app, TR("Grade de quads: o furo precisa de um número par de vértices (tem %u)"), n);
        return true;
    }
    uint32_t e = c->hole_edge[h];
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = false; // the border: the region and the result
    for (uint32_t i = 0; i < n; i++) m->vsel[c->hole_verts[s + i]] = true;
    HsCall call;
    memset(&call, 0, sizeof call);
    call.op = HSOP_CLOSE_HOLE;
    call.p.hole.a = m->co[m->edges[e][0]];
    call.p.hole.b = m->co[m->edges[e][1]];
    call.p.hole.fill = c->hole_fill;
    m->overlay_dirty = true;
    app_hs_run(app, &call);
    c->hot_hole = -1;
    return true;
}

// ---------------------------------------------------------------------------
// Stitch and Target Weld (drags)
// ---------------------------------------------------------------------------

static void stitch_pairs(App* app, const Mesh* m) {
    MrCut* c = mc();
    c->npairs = 0;
    if (c->src < 0 || c->dst < 0) return;
    if (c->paircap < m->vert_count + 1) {
        free(c->pa), free(c->pb);
        c->paircap = m->vert_count + 1;
        c->pa = malloc(sizeof *c->pa * c->paircap);
        c->pb = malloc(sizeof *c->pb * c->paircap);
        if (!c->pa || !c->pb) {
            c->paircap = 0;
            return;
        }
    }
    c->npairs = mesh_stitch_pairs(m, app_hs_topo(app), (uint32_t)c->src, (uint32_t)c->dst, c->pa, c->pb, c->paircap);
}

static bool stitch_input(App* app, Mesh* m, float mx, float my, bool hover) {
    MrCut* c = mc();
    const MeshTopo* t = app_hs_topo(app);
    if (!t) return false;
    float r = 16.0f * app->ui_scale;
    if (c->drag) {
        int d = hover ? boundary_edge_at(app, m, t, mx, my, r) : -1;
        if (d == c->src) d = -1;
        if (d != c->dst) c->dst = d, stitch_pairs(app, m);
        set_header(app, TR("Costurar: solte sobre a outra borda  Ctrl: soldar no meio  Clique direito / Esc: cancelar"));
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || key(ImGuiKey_Escape)) {
            c->drag = false;
            c->src = c->dst = -1;
            c->npairs = 0;
            app->view.header[0] = '\0';
            return true;
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            c->drag = false;
            app->view.header[0] = '\0';
            if (c->dst >= 0 && c->npairs) {
                for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = false;
                for (uint32_t i = 0; i < c->npairs; i++) m->vsel[c->pa[i]] = m->vsel[c->pb[i]] = true;
                HsCall call;
                memset(&call, 0, sizeof call);
                call.op = HSOP_STITCH;
                call.p.stitch.a0 = m->co[m->edges[c->src][0]];
                call.p.stitch.a1 = m->co[m->edges[c->src][1]];
                call.p.stitch.b0 = m->co[m->edges[c->dst][0]];
                call.p.stitch.b1 = m->co[m->edges[c->dst][1]];
                call.p.stitch.mode = igGetIO_Nil()->KeyCtrl ? STITCH_MIDDLE : STITCH_TARGET;
                m->overlay_dirty = true;
                app_hs_run(app, &call);
            } else if (c->dst >= 0) {
                app_set_status(app, "%s", TR("Costurar: estas bordas não têm vértices para parear"));
            }
            c->src = c->dst = -1;
            c->npairs = 0;
        }
        return true;
    }
    c->hot = hover ? boundary_edge_at(app, m, t, mx, my, r) : -1;
    if (hover && c->hot >= 0 && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        c->drag = true;
        c->src = c->hot;
        c->dst = -1;
        c->npairs = 0;
        return true;
    }
    return false;
}

static bool weld_input(App* app, Mesh* m, float mx, float my, bool hover) {
    MrCut* c = mc();
    const Object* o = app_mode_object(app);
    if (!o) return false;
    if (c->drag) {
        int h = hover ? edit_pick(&app->view, o, m, c->kind == TWELD_EDGE ? SELECT_EDGE : SELECT_VERTEX, mx, my) : -1;
        c->dst = h == c->src ? -1 : h;
        set_header(app, TR("Solda no alvo: solte sobre o alvo  Ctrl: no meio  Clique direito / Esc: cancelar"));
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || key(ImGuiKey_Escape)) {
            c->drag = false;
            c->src = c->dst = -1;
            app->view.header[0] = '\0';
            return true;
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            c->drag = false;
            app->view.header[0] = '\0';
            if (c->dst >= 0) {
                bool center = c->weld_center != igGetIO_Nil()->KeyCtrl;
                uint32_t r = mesh_target_weld(m, c->kind, (uint32_t)c->src, (uint32_t)c->dst, center);
                if (r) {
                    app->edit_active_kind = XF_ACTIVE_NONE;
                    app->edit_active = 0;
                    m->overlay_dirty = true;
                    undo_push(app, N_("Solda no alvo"));
                    app_set_status(app, TR("Solda no alvo: %u vértice(s) juntado(s)"), r);
                }
            }
            c->src = c->dst = -1;
        }
        return true;
    }
    int kind = app->select_mode == SELECT_EDGE ? TWELD_EDGE : TWELD_VERT;
    c->hot = hover ? edit_pick(&app->view, o, m, kind == TWELD_EDGE ? SELECT_EDGE : SELECT_VERTEX, mx, my) : -1;
    if (hover && c->hot >= 0 && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !igGetIO_Nil()->KeyAlt) {
        c->drag = true;
        c->kind = kind;
        c->src = c->hot;
        c->dst = -1;
        return true;
    }
    return false;
}

bool app_mrcut_input(App* app, float mx, float my, bool hover) {
    Mesh* m = app_edit_mesh(app);
    if (!m || app->view.modal != MODAL_NONE || app_hs_modal_active(app)) return false;
    switch (app->mesh_tool) {
    case MTOOL_MULTICUT: return mc_input(app, m, mx, my, hover);
    case MTOOL_CLOSE_HOLE: return hole_input(app, m, mx, my, hover);
    case MTOOL_STITCH: return stitch_input(app, m, mx, my, hover);
    case MTOOL_TARGET_WELD: return weld_input(app, m, mx, my, hover);
    default: return false;
    }
}

// ---------------------------------------------------------------------------
// Connect and Smart Extrude (live modals)
// ---------------------------------------------------------------------------

bool app_mrcut_gizmo_press(App* app, int tool, float mx, float my) {
    MrCut* c = mc();
    Mesh* m = app_edit_mesh(app);
    if (!m) return false;
    HsCall call;
    memset(&call, 0, sizeof call);
    c->x0 = mx, c->y0 = my;
    c->modal_tool = tool;
    if (tool == MTOOL_CONNECT) {
        call.op = HSOP_MT_CONNECT;
        call.p.connect.cp = c->connect;
        call.p.connect.cp.mode = app->select_mode == SELECT_VERTEX ? CONNECT_VERTS : CONNECT_EDGES;
        uint32_t a, b; // the edge clicked last starts the ring (the selection itself can't tell opposite edges apart)
        if (app->edit_active_kind == XF_ACTIVE_EDGE && mesh_edge_verts(m, app->edit_active, &a, &b) && m->vsel[a] && m->vsel[b]) {
            call.p.connect.a = m->co[a];
            call.p.connect.b = m->co[b];
            call.p.connect.has_active = true;
        }
        c->c0 = c->connect;
        return app_hs_modal_begin_with(app, HSM_EXT, &call, true);
    }
    if (!mesh_selected_face_count(m)) {
        app_set_status(app, "%s", TR("Smart Extrude: selecione faces"));
        return true;
    }
    // the faces' normal (mesh space) and how it runs on screen (pixels per world unit)
    vec3 nn = v3(0, 0, 0);
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mesh_face_selected(m, f)) nn = v3_add(nn, mesh_face_normal(m, f));
    if (mo_normalize(&nn) < 1e-9f) return true;
    vec3 piv;
    if (!app_transform_pivot(app, &piv)) return true;
    mat4 M = obj_mat(app);
    vec3 wdir = mat4_mul_dir(M, nn);
    c->wscale = v3_len(wdir);
    wdir = v3_scale(wdir, c->wscale > 0.0f ? 1.0f / c->wscale : 1.0f);
    float cx, cy, tx, ty;
    if (!view3d_project(&app->view, piv, &cx, &cy) || !view3d_project(&app->view, v3_add(piv, wdir), &tx, &ty)) return true;
    c->sdx = tx - cx, c->sdy = ty - cy;
    if (c->sdx * c->sdx + c->sdy * c->sdy < 1e-4f) { // the normal points at the viewer: the mouse up pulls out
        float px = 1.0f / fmaxf(view3d_pixel_size(&app->view, piv), 1e-9f);
        c->sdx = 0.0f, c->sdy = -px;
    }
    c->big = m->face_count > 200000;
    call.op = HSOP_SMART_EXTRUDE;
    call.p.smart.sx.distance = 0.0f;
    call.p.smart.sx.dir = nn;
    call.p.smart.sx.fuse = c->smart_fuse && !c->big;
    call.p.smart.wide = call.p.smart.sx.fuse;
    return app_hs_modal_begin_with(app, HSM_EXT, &call, true);
}

void app_mrcut_modal(App* app, float mx, float my) {
    MrCut* c = mc();
    HsState* h = app->hs;
    ImGuiIO* io = igGetIO_Nil();
    if (!h) return;
    bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL);
    bool confirm = (h->release_confirm && !igIsMouseDown_Nil(ImGuiMouseButton_Left)) ||
                   (!h->release_confirm && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) ||
                   input_action(app, KM_MODAL_CONFIRM) || key(ImGuiKey_KeypadEnter);
    bool changed = false;
    if (h->call.op == HSOP_MT_CONNECT) {
        ConnectParams* p = &h->call.p.connect.cp;
        if (io->MouseWheel != 0.0f || key(ImGuiKey_KeypadAdd) || key(ImGuiKey_KeypadSubtract)) {
            int d = io->MouseWheel > 0.0f || key(ImGuiKey_KeypadAdd) ? 1 : -1;
            p->segments = p->segments + d < 1 ? 1 : (p->segments + d > 64 ? 64 : p->segments + d);
            changed = true;
        }
        float u = (mx - c->x0) / (200.0f * app->ui_scale);
        float slide = io->KeyCtrl ? p->slide : clampf(c->c0.slide + u, -1.0f, 1.0f);
        float pinch = io->KeyCtrl ? clampf(c->c0.pinch + u, -1.0f, 1.0f) : p->pinch;
        if (slide != p->slide || pinch != p->pinch) p->slide = slide, p->pinch = pinch, changed = true;
        char hdr[256];
        snprintf(hdr, sizeof hdr, TR("Connect: segmentos %d (roda)  deslizar %.2f  pinça %.2f (Ctrl)  Soltar: confirmar  "
                                     "Clique direito: cancelar"),
                 p->segments, p->slide, p->pinch);
        set_header(app, hdr);
    } else if (h->call.op == HSOP_SMART_EXTRUDE) {
        SmartExtrudeParams* p = &h->call.p.smart.sx;
        float l2 = c->sdx * c->sdx + c->sdy * c->sdy;
        float dw = l2 > 0.0f ? ((mx - c->x0) * c->sdx + (my - c->y0) * c->sdy) / l2 : 0.0f;
        float d = c->wscale > 0.0f ? dw / c->wscale : dw;
        if (io->KeyCtrl) d = roundf(d * 10.0f) / 10.0f; // Ctrl: steps of 0.1
        if (d != p->distance) p->distance = d, changed = true;
        char hdr[256];
        snprintf(hdr, sizeof hdr, "%s %.4f m  %s  %s", TR("Smart Extrude:"), p->distance,
                 c->big ? TR("(malha grande: o booleano ao soltar)") : (p->fuse ? TR("booleano ao vivo") : TR("sem booleano")),
                 TR("Ctrl: passos de 0,1  Soltar: confirmar  Clique direito: cancelar"));
        set_header(app, hdr);
    }
    if (changed) app_hs_modal_preview(app);
    if (cancel) {
        app_hs_modal_finish(app, false);
        return;
    }
    if (!confirm) return;
    if (h->call.op == HSOP_MT_CONNECT) c->connect.segments = h->call.p.connect.cp.segments; // the session keeps the count
    if (h->call.op == HSOP_SMART_EXTRUDE && c->big && c->smart_fuse) {
        // a large mesh: the preview was the plain extrusion; the boolean runs once now, on the pieces it may cross
        HsCall call = h->call;
        app_hs_modal_finish(app, false);
        call.p.smart.sx.fuse = true;
        call.p.smart.wide = true;
        app_hs_run(app, &call);
        return;
    }
    bool had = h->region.result != 0;
    app_hs_modal_finish(app, true);
    if (!had) app_set_status(app, "%s", TR("Nada a fazer com esta seleção (Connect: duas arestas opostas de uma face, ou "
                                           "vértices que não são vizinhos)"));
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static void edge_line(App* app, ImDrawList* dl, const Mesh* m, uint32_t e, ImU32 col, float w) {
    uint32_t a, b;
    float ax, ay, bx, by;
    if (!mesh_edge_verts(m, e, &a, &b) || !proj(app, m->co[a], &ax, &ay) || !proj(app, m->co[b], &bx, &by)) return;
    ImDrawList_AddLine(dl, V2(ax, ay), V2(bx, by), col, w);
}

static void draw_multicut(App* app, ImDrawList* dl, const Mesh* m, float sc) {
    MrCut* c = mc();
    ImU32 line = COL32(255, 215, 40, 255);
    if (c->loop_mode && c->hover_ok && c->count == 0) { // the loop Ctrl+click inserts
        for (uint32_t i = 0; i < c->nseg; i++) {
            float ax, ay, bx, by;
            if (proj(app, c->seg[i][0], &ax, &ay) && proj(app, c->seg[i][1], &bx, &by))
                ImDrawList_AddLine(dl, V2(ax, ay), V2(bx, by), line, 2.5f * sc);
        }
    }
    float lx = 0, ly = 0;
    bool have = false;
    for (int i = 0; i < c->count; i++) {
        float x, y;
        if (!proj(app, c->pts[i].co, &x, &y)) continue;
        if (have) ImDrawList_AddLine(dl, V2(lx, ly), V2(x, y), line, 2.5f * sc);
        ImDrawList_AddCircleFilled(dl, V2(x, y), 4.0f * sc, COL32(255, 255, 255, 255), 12);
        lx = x, ly = y, have = true;
    }
    if (!c->hover_ok) return;
    float x, y;
    if (!proj(app, c->hover.co, &x, &y)) return;
    if (have && !c->loop_mode) ImDrawList_AddLine(dl, V2(lx, ly), V2(x, y), COL32(255, 215, 40, 150), 1.5f * sc);
    ImU32 col = c->hover.kind == KNIFE_HIT_VERT ? COL32(70, 255, 90, 255)
                : c->hover.kind == KNIFE_HIT_EDGE ? COL32(80, 210, 255, 255) : COL32(255, 255, 255, 200);
    ImDrawList_AddCircle(dl, V2(x, y), 6.5f * sc, col, 16, 2.0f * sc);
    if (c->loop_mode || c->hover.kind == KNIFE_HIT_EDGE) { // the fraction along the edge
        char txt[16];
        snprintf(txt, sizeof txt, "%.0f%%", (c->loop_mode ? c->loop_t : c->hover_t) * 100.0f);
        ImDrawList_AddText_Vec2(dl, V2(x + 9 * sc, y - 18 * sc), COL32(255, 255, 255, 230), txt, NULL);
    }
    (void)m;
}

static void draw_hole(App* app, ImDrawList* dl, const Mesh* m, float sc) {
    MrCut* c = mc();
    if (c->hot_hole < 0 || (uint32_t)c->hot_hole >= c->hole_count || c->holes_mesh != m || c->holes_rev != m->revision) return;
    uint32_t s = c->hole_start[c->hot_hole], n = c->hole_start[c->hot_hole + 1] - s;
    ImVec2_c* p = malloc(sizeof *p * (n + 1));
    if (!p) return;
    float cx = 0, cy = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!proj(app, m->co[c->hole_verts[s + i]], &p[i].x, &p[i].y)) {
            free(p);
            return;
        }
        cx += p[i].x, cy += p[i].y;
    }
    cx /= (float)n, cy /= (float)n;
    bool bad = c->hole_fill == HOLE_GRID && (n < 4 || n % 2);
    ImU32 fill = bad ? COL32(255, 60, 60, 60) : COL32(255, 170, 40, 90), edge = bad ? COL32(255, 70, 70, 255) : COL32(255, 170, 40, 255);
    for (uint32_t i = 0; i < n; i++) { // the cap, as a fan from its middle (holes are mostly star-shaped on screen)
        ImDrawList_AddTriangleFilled(dl, V2(cx, cy), p[i], p[(i + 1) % n], fill);
        if (c->hole_fill == HOLE_FAN) ImDrawList_AddLine(dl, V2(cx, cy), p[i], (edge & 0x00FFFFFFu) | 0x90000000u, 1.0f * sc);
    }
    if (c->hole_fill == HOLE_GRID && !bad) // a hint of the grid: lines across the middle
        for (uint32_t i = 0; i < n / 2; i++)
            ImDrawList_AddLine(dl, p[i], p[n - 1 - i], (edge & 0x00FFFFFFu) | 0x60000000u, 1.0f * sc);
    ImDrawList_AddPolyline(dl, p, (int)n, edge, 3.0f * sc, ImDrawFlags_Closed);
    static const char* names[3] = { N_("N-gon"), N_("Leque de triângulos"), N_("Grade de quads") };
    char txt[96];
    snprintf(txt, sizeof txt, "%s (%u)", TR(names[c->hole_fill]), n);
    ImDrawList_AddText_Vec2(dl, V2(cx + 8 * sc, cy - 8 * sc), COL32(255, 255, 255, 240), txt, NULL);
    free(p);
}

static void draw_stitch(App* app, ImDrawList* dl, const Mesh* m, float sc) {
    MrCut* c = mc();
    ImU32 hot = COL32(255, 170, 40, 255);
    if (!c->drag) {
        if (c->hot >= 0 && (uint32_t)c->hot < m->edge_count) edge_line(app, dl, m, (uint32_t)c->hot, hot, 4.0f * sc);
        return;
    }
    if (c->src >= 0) edge_line(app, dl, m, (uint32_t)c->src, hot, 4.0f * sc);
    if (c->dst >= 0) edge_line(app, dl, m, (uint32_t)c->dst, COL32(80, 210, 255, 255), 4.0f * sc);
    ImGuiIO* io = igGetIO_Nil();
    bool mid = io->KeyCtrl;
    for (uint32_t i = 0; i < c->npairs; i++) { // each pair: a line, and where they meet
        float ax, ay, bx, by;
        if (!proj(app, m->co[c->pa[i]], &ax, &ay) || !proj(app, m->co[c->pb[i]], &bx, &by)) continue;
        ImDrawList_AddLine(dl, V2(ax, ay), V2(bx, by), COL32(80, 255, 120, 230), 1.8f * sc);
        float tx = mid ? (ax + bx) * 0.5f : bx, ty = mid ? (ay + by) * 0.5f : by;
        ImDrawList_AddCircleFilled(dl, V2(tx, ty), 3.0f * sc, COL32(80, 255, 120, 255), 10);
    }
    if (c->dst < 0 && c->src >= 0) { // from the source edge to the mouse
        uint32_t a, b;
        float ax, ay, bx, by;
        if (mesh_edge_verts(m, (uint32_t)c->src, &a, &b) && proj(app, m->co[a], &ax, &ay) && proj(app, m->co[b], &bx, &by))
            ImDrawList_AddLine(dl, V2((ax + bx) * 0.5f, (ay + by) * 0.5f), io->MousePos, COL32(255, 255, 255, 160), 1.5f * sc);
    }
}

static void draw_weld(App* app, ImDrawList* dl, const Mesh* m, float sc) {
    MrCut* c = mc();
    ImU32 hot = COL32(255, 170, 40, 255), tgt = COL32(80, 210, 255, 255);
    int kind = c->drag ? c->kind : (app->select_mode == SELECT_EDGE ? TWELD_EDGE : TWELD_VERT);
    int show_src = c->drag ? c->src : c->hot;
    float sx = 0, sy = 0;
    bool have = false;
    if (show_src >= 0) {
        if (kind == TWELD_EDGE) {
            edge_line(app, dl, m, (uint32_t)show_src, hot, 4.0f * sc);
            uint32_t a, b;
            float ax, ay, bx, by;
            if (mesh_edge_verts(m, (uint32_t)show_src, &a, &b) && proj(app, m->co[a], &ax, &ay) && proj(app, m->co[b], &bx, &by))
                sx = (ax + bx) * 0.5f, sy = (ay + by) * 0.5f, have = true;
        } else if ((uint32_t)show_src < m->vert_count && proj(app, m->co[show_src], &sx, &sy)) {
            ImDrawList_AddCircle(dl, V2(sx, sy), 7.0f * sc, hot, 16, 2.5f * sc);
            have = true;
        }
    }
    if (!c->drag || !have) return;
    ImGuiIO* io = igGetIO_Nil();
    float tx = io->MousePos.x, ty = io->MousePos.y;
    if (c->dst >= 0) {
        if (kind == TWELD_EDGE) {
            edge_line(app, dl, m, (uint32_t)c->dst, tgt, 4.0f * sc);
            uint32_t a, b;
            float ax, ay, bx, by;
            if (mesh_edge_verts(m, (uint32_t)c->dst, &a, &b) && proj(app, m->co[a], &ax, &ay) && proj(app, m->co[b], &bx, &by))
                tx = (ax + bx) * 0.5f, ty = (ay + by) * 0.5f;
        } else if ((uint32_t)c->dst < m->vert_count && proj(app, m->co[c->dst], &tx, &ty)) {
            ImDrawList_AddCircleFilled(dl, V2(tx, ty), 6.0f * sc, tgt, 16);
        }
        bool center = c->weld_center != io->KeyCtrl;
        if (center) ImDrawList_AddCircleFilled(dl, V2((sx + tx) * 0.5f, (sy + ty) * 0.5f), 4.0f * sc, COL32(255, 255, 255, 255), 12);
    }
    ImDrawList_AddLine(dl, V2(sx, sy), V2(tx, ty), c->dst >= 0 ? tgt : COL32(255, 255, 255, 160), 2.0f * sc);
}

void app_mrcut_draw(App* app, ImDrawList* dl) {
    Mesh* m = app_edit_mesh(app);
    if (!m || !app_mesh_tool_active(app)) return;
    float sc = app->ui_scale;
    switch (app->mesh_tool) {
    case MTOOL_MULTICUT: draw_multicut(app, dl, m, sc); break;
    case MTOOL_CLOSE_HOLE: draw_hole(app, dl, m, sc); break;
    case MTOOL_STITCH: draw_stitch(app, dl, m, sc); break;
    case MTOOL_TARGET_WELD: draw_weld(app, dl, m, sc); break;
    default: break;
    }
}

// ---------------------------------------------------------------------------
// Tool strip, Adjust Last Operation, status bar hints
// ---------------------------------------------------------------------------

static const char* const HOLE_NAMES[3] = { N_("N-gon"), N_("Leque de triângulos"), N_("Grade de quads") };
static const char* const STITCH_NAMES[2] = { N_("No destino"), N_("No meio") };

void app_mrcut_settings(App* app) {
    MrCut* c = mc();
    float sc = app->ui_scale, fw = 70.0f * sc;
    switch (app->mesh_tool) {
    case MTOOL_MULTICUT: {
        igSameLine(0, 12 * sc);
        int pct = (int)lroundf(c->step * 100.0f);
        igSetNextItemWidth(fw);
        if (igDragInt(TR("Passo##mcstep"), &pct, 0.2f, 1, 50, "%d%%", 0)) c->step = (float)pct / 100.0f;
        ui_tooltip(TR("O ponto na aresta encaixa a cada passo (Shift: livre)"), -1);
        break;
    }
    case MTOOL_CLOSE_HOLE: {
        igSameLine(0, 12 * sc);
        igSetNextItemWidth(fw * 2.2f);
        if (igBeginCombo("##mchole", TR(HOLE_NAMES[c->hole_fill]), 0)) {
            for (int i = 0; i < 3; i++)
                if (igSelectable_Bool(TR(HOLE_NAMES[i]), c->hole_fill == i, 0, V2(0, 0))) c->hole_fill = i;
            igEndCombo();
        }
        ui_tooltip(TR("Como a tampa é feita: uma face só, triângulos em volta de um vértice no meio, ou uma grade de "
                      "quads (furo com número par de vértices)"),
                   -1);
        break;
    }
    case MTOOL_TARGET_WELD:
        igSameLine(0, 12 * sc);
        igCheckbox(TR("No meio##mcwc"), &c->weld_center);
        ui_tooltip(TR("Juntar no meio dos dois em vez de no alvo (Ctrl inverte durante o arraste)"), -1);
        break;
    case MTOOL_CONNECT:
        igSameLine(0, 12 * sc);
        igSetNextItemWidth(fw);
        igDragInt(TR("Segmentos##mcseg"), &c->connect.segments, 0.05f, 1, 64, "%d", 0);
        igSameLine(0, 8 * sc);
        igSetNextItemWidth(fw);
        igDragFloat(TR("Deslizar##mcsl"), &c->connect.slide, 0.005f, -1.0f, 1.0f, "%.2f", 0);
        igSameLine(0, 8 * sc);
        igSetNextItemWidth(fw);
        igDragFloat(TR("Pinça##mcpi"), &c->connect.pinch, 0.005f, -1.0f, 1.0f, "%.2f", 0);
        break;
    case MTOOL_SMART_EXTRUDE:
        igSameLine(0, 12 * sc);
        igCheckbox(TR("Booleano##mcfuse"), &c->smart_fuse);
        ui_tooltip(TR("Onde a extrusão atravessa a malha: para fora une, para dentro corta (desligado: a extrusão comum)"), -1);
        break;
    default: break;
    }
}

bool app_mrcut_redo_widgets(App* app, HsCall* c, bool* changed, bool* done) {
    (void)app;
    switch (c->op) {
    case HSOP_INSERT_LOOP:
        *changed |= ui_prop_float(TR("Posição"), &c->p.iloop.t, 0.005f, 0.001f, 0.999f, "%.3f");
        *done |= ui_prop_edited();
        return true;
    case HSOP_CLOSE_HOLE: {
        const char* n[3] = { TR(HOLE_NAMES[0]), TR(HOLE_NAMES[1]), TR(HOLE_NAMES[2]) };
        if (ui_prop_combo(TR("Preencher com"), &c->p.hole.fill, n, 3)) *changed = *done = true;
        return true;
    }
    case HSOP_STITCH: {
        const char* n[2] = { TR(STITCH_NAMES[0]), TR(STITCH_NAMES[1]) };
        if (ui_prop_combo(TR("Soldar"), &c->p.stitch.mode, n, 2)) *changed = *done = true;
        return true;
    }
    case HSOP_MT_CONNECT:
        *changed |= ui_prop_int(TR("Segmentos"), &c->p.connect.cp.segments, 0.05f, 1, 64, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Deslizar"), &c->p.connect.cp.slide, 0.005f, -1.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Pinça"), &c->p.connect.cp.pinch, 0.005f, -1.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        return true;
    case HSOP_SMART_EXTRUDE:
        *changed |= ui_prop_float(TR("Distância"), &c->p.smart.sx.distance, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Booleano"), &c->p.smart.sx.fuse)) *changed = *done = true;
        return true;
    default: return false;
    }
}

int app_mrcut_hints(App* app, MrHint* out, int cap) {
    if (cap < 6 || !app_mesh_tool_active(app) || app->view.modal != MODAL_NONE) return 0;
    MrCut* c = mc();
    int n = 0;
#define HINT(k, key_, label_) (out[n].kind = (k), out[n].key = (key_), out[n].label = (label_), n++)
    if (app_hs_modal_active(app)) {
        if (app->hs->call.op == HSOP_MT_CONNECT) {
            HINT(0, NULL, N_("Soltar: confirmar"));
            HINT(2, "", N_("Para os lados: deslizar"));
            HINT(2, "Ctrl", N_("Pinça"));
            HINT(2, "", N_("Roda: segmentos"));
            HINT(1, NULL, N_("Cancelar"));
        } else if (app->hs->call.op == HSOP_SMART_EXTRUDE) {
            HINT(0, NULL, N_("Soltar: confirmar"));
            HINT(2, "Ctrl", N_("Passos de 0,1"));
            HINT(1, NULL, N_("Cancelar"));
        }
        return n;
    }
    switch (app->mesh_tool) {
    case MTOOL_MULTICUT:
        if (c->count == 0) {
            HINT(0, NULL, N_("Primeiro ponto (aresta ou vértice)"));
            HINT(2, "Ctrl", N_("Inserir loop"));
            HINT(2, "Ctrl+Shift", N_("Loop no meio"));
            HINT(2, "Shift", N_("Sem encaixe"));
        } else {
            HINT(0, NULL, N_("Próximo ponto"));
            HINT(1, NULL, N_("Cortar"));
            HINT(2, "Enter", N_("Cortar"));
            HINT(2, "Backspace", N_("Desfazer o ponto"));
            HINT(2, "Esc", N_("Cancelar"));
        }
        break;
    case MTOOL_CLOSE_HOLE:
        HINT(0, NULL, c->hot_hole >= 0 ? N_("Fechar este furo") : N_("Passe o mouse sobre um furo"));
        break;
    case MTOOL_STITCH:
        if (c->drag) {
            HINT(0, NULL, N_("Soltar sobre a outra borda: costurar"));
            HINT(2, "Ctrl", N_("Soldar no meio"));
            HINT(1, NULL, N_("Cancelar"));
        } else {
            HINT(0, NULL, N_("Arrastar de uma borda aberta"));
        }
        break;
    case MTOOL_TARGET_WELD:
        if (c->drag) {
            HINT(0, NULL, N_("Soltar sobre o alvo: soldar"));
            HINT(2, "Ctrl", N_("No meio"));
            HINT(1, NULL, N_("Cancelar"));
        } else {
            HINT(0, NULL, app->select_mode == SELECT_EDGE ? N_("Arrastar uma aresta até outra") : N_("Arrastar um vértice até outro"));
        }
        break;
    case MTOOL_CONNECT: HINT(0, NULL, N_("Arrastar o anel: ligar a seleção")); break;
    case MTOOL_SMART_EXTRUDE: HINT(0, NULL, N_("Arrastar a alça: extrudar (funde e corta)")); break;
    default: break;
    }
#undef HINT
    return n;
}
