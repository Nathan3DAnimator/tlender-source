// The Retopology tools' input without the UI (retopo_tools.h).
#include "retopo_tools.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

void retopo_state_init(RetopoState* r) {
    memset(r, 0, sizeof *r);
    r->surf_object = -1;
    r->brush_px = 60.0f;
    r->strength = 0.5f;
    r->strip_px = 40.0f;
    r->stroke_px = 30.0f;
    r->weld_px = 12.0f;
    r->contour_count = 16;
    r->hover_vert = r->hover_edge = UINT32_MAX;
    r->drag_vert = UINT32_MAX;
    r->seen_active = -2;
    r->seen_mode = -1;
}

void retopo_state_free(RetopoState* r) {
    retopo_surface_free(&r->surf);
    free(r->stroke);
    free(r->stroke_px_pts);
    r->stroke = NULL;
    r->stroke_px_pts = NULL;
    r->stroke_n = r->stroke_cap = 0;
}

static void clear_hover(RetopoState* r) {
    r->hover_ok = false;
    r->hover_vert = r->hover_edge = UINT32_MAX;
    r->extend_ok = false;
    r->fill_n = 0;
    r->hover_mesh = NULL;
    r->hover_stamp = 0;
}

void retopo_state_reset_press(RetopoState* r) {
    r->pressed = false;
    r->dragged = false;
    r->moved_geometry = false;
    r->stroke_n = 0;
    r->drag_vert = UINT32_MAX;
    r->press_mesh = NULL;
    r->press_stamp = 0;
    clear_hover(r);
}

uint64_t retopo_mesh_stamp(const Mesh* m) {
    if (!m) return 0;
    uint64_t h = 1469598103934665603ull;
    uint64_t parts[6] = { m->vert_count, m->face_count, m->loop_count, m->edge_count, m->loose_count, m->topo_stamp };
    for (int i = 0; i < 6; i++) h = (h ^ parts[i]) * 1099511628211ull;
    return h ? h : 1;
}

bool retopo_hover_valid(const RetopoState* r, const Mesh* m) {
    return m && r->hover_mesh == m && r->hover_stamp == retopo_mesh_stamp(m);
}

float retopo_view_world_per_px(const View3D* v, vec3 p) {
    float x0, y0, x1, y1;
    vec3 q = v3_add(p, v->right);
    if (!view3d_project(v, p, &x0, &y0) || !view3d_project(v, q, &x1, &y1)) return 0.01f;
    float d = hypotf(x1 - x0, y1 - y0);
    return d > 1e-6f ? 1.0f / d : 0.01f;
}

bool retopo_env_ctx(const RetopoEnv* e, RetopoCtx* c) {
    if (!e->m || !e->surf) return false;
    retopo_ctx_init(c, e->m, e->obj, e->surf);
    c->mirror_x = e->mirror_x;
    // a few pixels of the view at the object's center, in its space
    vec3 cen = mat4_mul_point(c->obj, v3_scale(v3_add(e->m->bmin, e->m->bmax), 0.5f));
    float wpp = retopo_view_world_per_px(e->view, e->m->vert_count ? cen : v3(0, 0, 0));
    float sc = fmaxf(fabsf(c->inv.m[0]), fmaxf(fabsf(c->inv.m[5]), fabsf(c->inv.m[10])));
    c->mirror_dist = fmaxf(4.0f * wpp * sc, 1e-5f);
    if (!isfinite(c->mirror_dist)) c->mirror_dist = 1e-5f;
    if (!e->project) c->surf = NULL;
    return true;
}

// ---------------------------------------------------------------------------
// Screen helpers
// ---------------------------------------------------------------------------

static bool proj(const RetopoEnv* e, vec3 w, float* x, float* y) { return view3d_project(e->view, w, x, y); }

static bool surface_under(const RetopoEnv* e, float mx, float my, vec3* hit, vec3* n) {
    if (!e->surf) return false;
    vec3 ro, rd;
    view3d_ray(e->view, mx, my, &ro, &rd);
    return retopo_surface_ray(e->surf, ro, rd, hit, n, NULL) >= 0.0f;
}

static float seg_px(float px, float py, float ax, float ay, float bx, float by, float* t) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float u = l2 > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    if (t) *t = u;
    return hypotf(px - (ax + dx * u), py - (ay + dy * u));
}

// The vertex of the edited mesh nearest the mouse on screen within r px.
static uint32_t pick_vert(const RetopoEnv* e, const Mesh* m, mat4 obj, float mx, float my, float r, uint32_t skip) {
    uint32_t best = UINT32_MAX;
    float bd = r;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (v == skip) continue;
        float x, y;
        if (!proj(e, mat4_mul_point(obj, m->co[v]), &x, &y)) continue;
        float d = hypotf(x - mx, y - my);
        if (d < bd) {
            bd = d;
            best = v;
        }
    }
    return best;
}

static uint32_t pick_edge(const RetopoEnv* e, const Mesh* m, mat4 obj, float mx, float my, float r, const uint8_t* only,
                          float* tt) {
    uint32_t best = UINT32_MAX;
    float bd = r;
    for (uint32_t k = 0; k < m->edge_count; k++) {
        if (only && !only[k]) continue;
        float ax, ay, bx, by, t;
        if (!proj(e, mat4_mul_point(obj, m->co[m->edges[k][0]]), &ax, &ay) ||
            !proj(e, mat4_mul_point(obj, m->co[m->edges[k][1]]), &bx, &by))
            continue;
        float d = seg_px(mx, my, ax, ay, bx, by, &t);
        if (d < bd) {
            bd = d;
            best = k;
            if (tt) *tt = t;
        }
    }
    return best;
}

// The face whose outline on screen holds the mouse (the nearest to the eye), UINT32_MAX.
static uint32_t pick_face(const RetopoEnv* e, const Mesh* m, mat4 obj, float mx, float my) {
    uint32_t best = UINT32_MAX;
    float bz = FLT_MAX;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (n < 3) continue;
        bool inside = false, ok = true;
        float x0, y0, x1, y1;
        for (uint32_t i = 0, j = n - 1; i < n && ok; j = i++) {
            ok = proj(e, mat4_mul_point(obj, m->co[m->loops[s + i]]), &x0, &y0) &&
                 proj(e, mat4_mul_point(obj, m->co[m->loops[s + j]]), &x1, &y1);
            if (ok && ((y0 > my) != (y1 > my)) && (mx < (x1 - x0) * (my - y0) / (y1 - y0) + x0)) inside = !inside;
        }
        if (!ok || !inside) continue;
        vec3 c = mat4_mul_point(obj, mesh_face_center(m, f));
        float z = v3_len(v3_sub(c, e->view->eye));
        if (z < bz) {
            bz = z;
            best = f;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Hover (Draw)
// ---------------------------------------------------------------------------

void retopo_tool_hover(RetopoState* r, const RetopoEnv* e, float mx, float my, bool shift) {
    clear_hover(r);
    r->hover_ok = surface_under(e, mx, my, &r->hover_point, &r->hover_normal);
    Mesh* m = e->m;
    if (!m) return;
    r->hover_mesh = m;
    r->hover_stamp = retopo_mesh_stamp(m);
    mat4 w = e->obj;
    float sc = e->ui_scale;
    r->hover_vert = pick_vert(e, m, w, mx, my, 12.0f * sc, UINT32_MAX);
    if (r->hover_vert != UINT32_MAX && !shift) return;
    if (shift) { // Quad Draw's fill: the nearest free / border vertices around the mouse
        uint8_t* eb = retopo_boundary_edges(m);
        uint8_t* open = calloc(m->vert_count + 1, 1);
        uint32_t* nf = calloc(m->vert_count + 1, sizeof *nf);
        if (eb && open && nf) {
            for (uint32_t l = 0; l < m->loop_count; l++)
                if (m->loops[l] < m->vert_count) nf[m->loops[l]]++;
            for (uint32_t v = 0; v < m->vert_count; v++) open[v] = nf[v] < 4;
            for (uint32_t k = 0; k < m->edge_count; k++)
                if (eb[k]) open[m->edges[k][0]] = open[m->edges[k][1]] = 1;
            uint32_t cand[8];
            float cd[8];
            int nc = 0;
            for (uint32_t v = 0; v < m->vert_count; v++) {
                if (!open[v]) continue;
                float x, y;
                if (!proj(e, mat4_mul_point(w, m->co[v]), &x, &y)) continue;
                float d = hypotf(x - mx, y - my);
                if (d > 220.0f * sc) continue;
                int at;
                if (nc < 8) at = nc++;
                else if (d < cd[7]) at = 7;
                else continue;
                cand[at] = v;
                cd[at] = d;
                for (int i = at; i > 0 && cd[i] < cd[i - 1]; i--) {
                    float t = cd[i];
                    cd[i] = cd[i - 1];
                    cd[i - 1] = t;
                    uint32_t u = cand[i];
                    cand[i] = cand[i - 1];
                    cand[i - 1] = u;
                }
            }
            // the 4 nearest whose outline on screen holds the mouse, else 3
            for (int want = 4; want >= 3 && !r->fill_n; want--) {
                if (nc < want) continue;
                float ang[4], px[4], py[4];
                uint32_t vs[4];
                bool ok = true;
                for (int i = 0; i < want && ok; i++) {
                    vs[i] = cand[i];
                    ok = proj(e, mat4_mul_point(w, m->co[vs[i]]), &px[i], &py[i]);
                    ang[i] = atan2f(py[i] - my, px[i] - mx);
                }
                if (!ok) continue;
                for (int i = 0; i < want; i++)
                    for (int k = i + 1; k < want; k++)
                        if (ang[k] < ang[i]) {
                            float t = ang[i];
                            ang[i] = ang[k];
                            ang[k] = t;
                            uint32_t u = vs[i];
                            vs[i] = vs[k];
                            vs[k] = u;
                        }
                bool inside = true;
                for (int i = 0; i < want && inside; i++) {
                    float gap = (i + 1 < want ? ang[i + 1] : ang[0] + 6.2831853f) - ang[i];
                    inside = gap < 3.14159f;
                }
                if (inside) {
                    r->fill_n = want;
                    memcpy(r->fill, vs, sizeof *vs * (size_t)want);
                }
            }
        }
        free(eb);
        free(open);
        free(nf);
        return;
    }
    // extending a border edge toward the mouse
    uint8_t* eb = retopo_boundary_edges(m);
    if (!eb) return;
    float t;
    r->hover_edge = pick_edge(e, m, w, mx, my, 60.0f * sc, eb, &t);
    free(eb);
    if (r->hover_edge == UINT32_MAX || !r->hover_ok) {
        // near any edge (Ctrl inserts a loop)
        r->hover_edge = pick_edge(e, m, w, mx, my, 10.0f * sc, NULL, NULL);
        return;
    }
    vec3 a = mat4_mul_point(w, m->co[m->edges[r->hover_edge][0]]), b = mat4_mul_point(w, m->co[m->edges[r->hover_edge][1]]);
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab);
    float u = l2 > 0.0f ? clampf(v3_dot(v3_sub(r->hover_point, a), ab) / l2, 0.0f, 1.0f) : 0.0f;
    vec3 off = v3_sub(r->hover_point, v3_add(a, v3_scale(ab, u)));
    if (v3_len(off) < 1e-6f) return;
    vec3 na = v3_add(a, off), nb = v3_add(b, off);
    // weld to vertices near on screen
    float wx, wy;
    uint32_t wa = proj(e, na, &wx, &wy) ? pick_vert(e, m, w, wx, wy, r->weld_px * sc, UINT32_MAX) : UINT32_MAX;
    uint32_t wb = proj(e, nb, &wx, &wy) ? pick_vert(e, m, w, wx, wy, r->weld_px * sc, UINT32_MAX) : UINT32_MAX;
    uint32_t ea = m->edges[r->hover_edge][0], ebv = m->edges[r->hover_edge][1];
    if (wa != UINT32_MAX && wa != ea && wa != ebv) na = mat4_mul_point(w, m->co[wa]);
    if (wb != UINT32_MAX && wb != ea && wb != ebv) nb = mat4_mul_point(w, m->co[wb]);
    r->extend[0] = a;
    r->extend[1] = b;
    r->extend[2] = nb;
    r->extend[3] = na;
    r->extend_ok = true;
}

// ---------------------------------------------------------------------------
// Press
// ---------------------------------------------------------------------------

static void stroke_add(RetopoState* r, vec3 p, float x, float y) {
    if (r->stroke_n == r->stroke_cap) {
        int cap = r->stroke_cap ? r->stroke_cap * 2 : 256;
        vec3* a = realloc(r->stroke, sizeof *a * (size_t)cap);
        if (!a) return;
        r->stroke = a;
        float (*b)[2] = realloc(r->stroke_px_pts, sizeof *b * (size_t)cap);
        if (!b) return; // both arrays hold stroke_cap at least: the old capacity stays valid
        r->stroke_px_pts = b;
        r->stroke_cap = cap;
    }
    r->stroke[r->stroke_n] = p;
    r->stroke_px_pts[r->stroke_n][0] = x;
    r->stroke_px_pts[r->stroke_n][1] = y;
    r->stroke_n++;
}

// Brush weights (smooth falloff) of the edited mesh's vertices around the mouse on screen; returns how many are in.
static uint32_t brush_weights(const RetopoEnv* e, const Mesh* m, mat4 w, float mx, float my, float rad, float* out) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        out[v] = 0.0f;
        float x, y;
        if (!proj(e, mat4_mul_point(w, m->co[v]), &x, &y)) continue;
        float d = hypotf(x - mx, y - my) / rad;
        if (d >= 1.0f) continue;
        float f = 1.0f - d * d;
        out[v] = f * f;
        n++;
    }
    return n;
}

// The point a contour stroke cuts: the view-plane points of the two ends at the depth of the target under the
// stroke's middle (else under the stroke drawn on it).
static void finish_contour(RetopoState* r, const RetopoEnv* e, RetopoCtx* c, float mx, float my, RetopoEvent* ev) {
    vec3 hit, n;
    float cx = 0.5f * (mx + r->press_x), cy = 0.5f * (my + r->press_y);
    bool got = surface_under(e, cx, cy, &hit, &n);
    if (!got && r->stroke_n) {
        hit = r->stroke[r->stroke_n / 2];
        got = true;
    }
    if (!got || !e->surf) {
        ev->msg = RT_MSG_CONTOUR_MISS;
        return;
    }
    vec3 ro, rd, ra, rda, rb, rdb;
    view3d_ray(e->view, cx, cy, &ro, &rd);
    float depth = v3_dot(v3_sub(hit, ro), rd);
    view3d_ray(e->view, r->press_x, r->press_y, &ra, &rda);
    view3d_ray(e->view, mx, my, &rb, &rdb);
    vec3 a = v3_add(ra, v3_scale(rda, depth / fmaxf(v3_dot(rda, rd), 1e-3f)));
    vec3 b = v3_add(rb, v3_scale(rdb, depth / fmaxf(v3_dot(rdb, rd), 1e-3f)));
    int cnt = r->contour_count < 3 ? 3 : (r->contour_count > 256 ? 256 : r->contour_count);
    vec3 ring[256];
    bool closed;
    if (retopo_contour_loop(e->surf, a, b, rd, cnt, ring, &closed)) {
        uint32_t f = retopo_contour_add(c, ring, cnt, closed);
        ev->undo = N_("Contornos");
        ev->msg = f ? RT_MSG_CONTOUR_LINKED : RT_MSG_CONTOUR_RING;
        ev->msg_n = f ? (int)f : cnt;
    } else {
        ev->msg = RT_MSG_CONTOUR_MISS;
    }
}

static void finish_press(RetopoState* r, const RetopoEnv* e, float mx, float my, bool shift_now, RetopoEvent* ev) {
    float sc = e->ui_scale;
    RetopoCtx c;
    bool have = retopo_env_ctx(e, &c);
    switch (r->tool) {
    case RT_TOOL_DRAW: {
        if (!have) break;
        Mesh* m = c.m;
        if (r->drag_vert != UINT32_MAX) { // a moved vertex welds into one it was dropped on
            float x, y;
            if (r->drag_vert < m->vert_count && r->dragged &&
                proj(e, mat4_mul_point(c.obj, m->co[r->drag_vert]), &x, &y)) {
                uint32_t w = pick_vert(e, m, c.obj, x, y, r->weld_px * sc, r->drag_vert);
                if (w != UINT32_MAX) {
                    retopo_merge_verts(m, r->drag_vert, w);
                    ev->undo = N_("Soldar vértices");
                    break;
                }
            }
            if (r->dragged) ev->undo = N_("Mover vértice na superfície");
            break;
        }
        if (r->shift_press && r->dragged) { // Shift + drag: the relax brush (Quad Draw)
            if (r->moved_geometry) ev->undo = N_("Relaxar a retopo");
            break;
        }
        if (r->ctrl_press && r->shift_press) { // delete what is under the mouse
            uint32_t v = pick_vert(e, m, c.obj, mx, my, 12.0f * sc, UINT32_MAX);
            bool done = v != UINT32_MAX ? retopo_delete_vert(m, v) : false;
            if (!done) {
                uint32_t f = pick_face(e, m, c.obj, mx, my);
                done = f != UINT32_MAX && retopo_delete_face(m, f);
            }
            if (done) ev->undo = N_("Apagar na retopo");
            break;
        }
        if (r->ctrl_press) { // insert an edge loop through the edge under the mouse
            float t = 0.5f;
            uint32_t k = pick_edge(e, m, c.obj, mx, my, 14.0f * sc, NULL, &t);
            if (k != UINT32_MAX && retopo_insert_loop(&c, k, t)) ev->undo = N_("Inserir loop de arestas");
            break;
        }
        if (r->shift_press) { // fill a quad (or a triangle) from the vertices around the mouse
            retopo_tool_hover(r, e, mx, my, true);
            if (r->fill_n >= 3 && retopo_fill_verts(&c, r->fill, r->fill_n) != UINT32_MAX) ev->undo = N_("Preencher quad");
            break;
        }
        retopo_tool_hover(r, e, mx, my, shift_now);
        if (r->extend_ok && r->hover_edge != UINT32_MAX) {
            float wpp = retopo_view_world_per_px(e->view, r->extend[0]);
            float weld = r->weld_px * sc * wpp * v3_len(mat4_mul_dir(c.inv, v3(1, 0, 0)));
            if (retopo_extend_edge(&c, r->hover_edge, r->extend[3], r->extend[2], weld) != UINT32_MAX)
                ev->undo = N_("Estender a borda");
            break;
        }
        if (r->hover_ok) { // a new point; connected to the one selected before (PolyPen)
            uint32_t prev = UINT32_MAX, nsel = 0;
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (m->vsel[v]) {
                    prev = v;
                    nsel++;
                }
            uint32_t nv = mesh_add_vert(m, retopo_snap_local(&c, r->hover_point));
            mesh_select_all(m, false);
            m->vsel[nv] = true;
            if (nsel == 1 && prev != UINT32_MAX) {
                // connect only a free end (a dot or a loose chain's end), not a vertex of faces
                bool in_face = false;
                for (uint32_t l = 0; l < m->loop_count && !in_face; l++) in_face = m->loops[l] == prev;
                if (!in_face) mesh_add_loose_edge(m, prev, nv);
            }
            mesh_rebuild(m);
            ev->undo = N_("Adicionar ponto");
        }
        break;
    }
    case RT_TOOL_STRIPS:
        if (have && r->stroke_n >= 2) {
            float wpp = retopo_view_world_per_px(e->view, r->stroke[0]);
            float width = r->strip_px * sc * wpp;
            if (retopo_strip(&c, r->stroke, r->stroke_n, width, 0, width * 0.6f)) ev->undo = N_("Faixa de quads");
        }
        break;
    case RT_TOOL_STROKES:
        if (have && r->stroke_n >= 2) {
            float wpp = retopo_view_world_per_px(e->view, r->stroke[0]);
            if (retopo_strokes(&c, r->stroke, r->stroke_n, r->stroke_px * sc * wpp, r->weld_px * sc * wpp))
                ev->undo = N_("Traço de retopo");
        }
        break;
    case RT_TOOL_CONTOURS:
        if (have && hypotf(mx - r->press_x, my - r->press_y) > 8.0f * sc) finish_contour(r, e, &c, mx, my, ev);
        break;
    case RT_TOOL_TWEAK:
    case RT_TOOL_RELAX:
        if (r->moved_geometry) ev->undo = r->tool == RT_TOOL_TWEAK ? N_("Ajustar a retopo") : N_("Relaxar a retopo");
        break;
    case RT_TOOL_GUIDES:
        if (r->stroke_n >= 2) {
            ev->guide = true;
            ev->msg = RT_MSG_GUIDE;
        }
        break;
    default: break;
    }
}

bool retopo_tool_input(RetopoState* r, const RetopoEnv* e, const RetopoInput* in, RetopoEvent* ev) {
    memset(ev, 0, sizeof *ev);
    if (r->tool <= RT_TOOL_NONE || r->tool >= RT_TOOL_COUNT) {
        if (r->pressed) retopo_state_reset_press(r);
        return false;
    }
    // Esc leaves the tool (Blender's tools go back to Select Box)
    if (in->keys_ok && in->hover && !r->pressed && in->escape) {
        r->tool = RT_TOOL_NONE;
        retopo_state_reset_press(r);
        ev->left_tool = true;
        return true;
    }
    float sc = e->ui_scale;
    bool need_mesh = r->tool != RT_TOOL_GUIDES;
    if ((need_mesh && !e->m) || !e->surf) { // nothing to draw on / with: a press in progress ends
        if (r->pressed) {
            retopo_state_reset_press(r);
            ev->msg = RT_MSG_PRESS_CANCELLED;
        }
        clear_hover(r);
        return false;
    }
    if (r->pressed && (r->press_mesh != e->m || r->press_stamp != retopo_mesh_stamp(e->m))) {
        // something else changed the mesh during the press (undo, the automatic retopology ending, another mesh in
        // Edit Mode): its indices and stroke are of another geometry
        retopo_state_reset_press(r);
        ev->msg = RT_MSG_PRESS_CANCELLED;
        return true;
    }
    if (!r->pressed) {
        if (in->hover && r->tool == RT_TOOL_DRAW) retopo_tool_hover(r, e, in->mx, in->my, in->shift);
        else clear_hover(r);
        if (in->hover && r->tool == RT_TOOL_CONTOURS && in->ctrl && in->wheel != 0.0f) { // the ring's vertex count
            r->contour_count += in->wheel > 0.0f ? 1 : -1;
            r->contour_count = r->contour_count < 3 ? 3 : (r->contour_count > 256 ? 256 : r->contour_count);
            ev->msg = RT_MSG_CONTOUR_COUNT;
            ev->msg_n = r->contour_count;
            return true;
        }
        if (!in->hover || in->nav || !in->clicked) return false;
        r->pressed = true;
        r->dragged = false;
        r->moved_geometry = false;
        r->shift_press = in->shift;
        r->ctrl_press = in->ctrl;
        r->press_x = r->last_x = in->mx;
        r->press_y = r->last_y = in->my;
        r->stroke_n = 0;
        r->drag_vert = UINT32_MAX;
        r->press_mesh = e->m;
        r->press_stamp = retopo_mesh_stamp(e->m);
        if (r->tool == RT_TOOL_DRAW && !r->shift_press && !r->ctrl_press && r->hover_vert != UINT32_MAX &&
            retopo_hover_valid(r, e->m) && r->hover_vert < e->m->vert_count) {
            Mesh* m = e->m;
            r->drag_vert = r->hover_vert;
            mesh_select_all(m, false);
            m->vsel[r->drag_vert] = true;
            m->overlay_dirty = true;
        }
        vec3 hit, n;
        if (surface_under(e, in->mx, in->my, &hit, &n)) stroke_add(r, hit, in->mx, in->my);
        if (!in->down) goto release; // pressed and released in the same frame (a quick click)
        return true;
    }
    {
        // the press goes on until the button is released
        float mx = in->mx, my = in->my;
        if (hypotf(mx - r->press_x, my - r->press_y) > 4.0f * sc) r->dragged = true;
        float dx = mx - r->last_x, dy = my - r->last_y;
        bool moved = dx != 0.0f || dy != 0.0f;
        RetopoCtx c;
        if (moved && (r->tool == RT_TOOL_STRIPS || r->tool == RT_TOOL_STROKES || r->tool == RT_TOOL_GUIDES ||
                      r->tool == RT_TOOL_CONTOURS)) {
            vec3 hit, n;
            float lx = r->stroke_n ? r->stroke_px_pts[r->stroke_n - 1][0] : -1e9f;
            float ly = r->stroke_n ? r->stroke_px_pts[r->stroke_n - 1][1] : -1e9f;
            if (hypotf(mx - lx, my - ly) >= 3.0f * sc && surface_under(e, mx, my, &hit, &n)) stroke_add(r, hit, mx, my);
        }
        if (moved && r->tool == RT_TOOL_DRAW && r->drag_vert != UINT32_MAX && r->dragged && retopo_env_ctx(e, &c)) {
            vec3 hit, n;
            if (r->drag_vert < c.m->vert_count && surface_under(e, mx, my, &hit, &n)) {
                c.m->co[r->drag_vert] = retopo_snap_local(&c, hit);
                mesh_update_positions_verts(c.m, &r->drag_vert, 1);
            }
        }
        bool brush = r->tool == RT_TOOL_TWEAK || r->tool == RT_TOOL_RELAX ||
                     (r->tool == RT_TOOL_DRAW && r->shift_press && r->dragged && r->drag_vert == UINT32_MAX);
        if (brush && moved && retopo_env_ctx(e, &c) && c.m->vert_count) {
            float* w = malloc(sizeof *w * (c.m->vert_count + 1));
            if (w && brush_weights(e, c.m, c.obj, mx, my, r->brush_px * sc, w)) {
                if (r->tool == RT_TOOL_TWEAK) { // the vertices follow the mouse on the view plane, back on the surface
                    for (uint32_t v = 0; v < c.m->vert_count; v++) {
                        if (w[v] <= 0.0f) continue;
                        vec3 p = mat4_mul_point(c.obj, c.m->co[v]);
                        float wpp = retopo_view_world_per_px(e->view, p);
                        vec3 d = v3_add(v3_scale(e->view->right, dx * wpp), v3_scale(e->view->up, -dy * wpp));
                        vec3 q = v3_add(p, v3_scale(d, w[v] * fminf(1.0f, r->strength * 2.0f)));
                        c.m->co[v] = c.surf ? retopo_snap_local(&c, q) : mat4_mul_point(c.inv, q);
                    }
                    mesh_update_positions(c.m);
                } else {
                    c.surf = e->surf; // the relax keeps the vertices on the surface even without projection
                    retopo_relax(&c, w, 1, r->strength, false);
                }
                r->moved_geometry = true;
            }
            free(w);
        }
        r->last_x = mx;
        r->last_y = my;
        if (in->down) return true;
    }
release:
    r->pressed = false;
    finish_press(r, e, in->mx, in->my, in->shift, ev);
    // the press may have changed the mesh: what the hover measured is of the old one
    r->drag_vert = UINT32_MAX;
    r->press_mesh = NULL;
    r->press_stamp = 0;
    clear_hover(r);
    if (!ev->guide) r->stroke_n = 0;
    return true;
}
