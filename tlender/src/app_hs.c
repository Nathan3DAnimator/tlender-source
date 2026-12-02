// Hard surface modeling in the app (app_hs.h).
#include "app_hs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_meshtool.h"
#include "platform.h"
#include "edit.h"
#include "i18n.h"
#include "mesh_hide.h"
#include "mesh_ops_util.h"
#include "object_ops.h"

// The operators themselves (hs_exec, hs_op_label) are in hs_exec.c: the construction history (history.c) runs them
// without the app.

HsState* app_hs(App* app) {
    if (!app->hs) {
        app->hs = calloc(1, sizeof *app->hs);
        if (!app->hs) return NULL;
        HsState* h = app->hs;
        bevel_params_default(&h->bevel);
        inset_params_default(&h->inset);
        h->loopcut_cuts = 1;
        h->hover_edge = UINT32_MAX;
    }
    return app->hs;
}

static void xlast_clear(HsState* h);

void app_hs_free(App* app) {
    HsState* h = app->hs;
    if (!h) return;
    mesh_local_free(&h->last_region);
    mesh_local_free(&h->region);
    mesh_topo_free(&h->topo);
    mesh_bvh_free(&h->bvh);
    for (int i = 0; i < h->obj_bvh_cap; i++) mesh_bvh_free(&h->obj_bvh[i]);
    free(h->obj_bvh);
    free(h->obj_bvh_rev);
    snap_grid_free(&h->grid);
    free(h->skip);
    free(h->ring);
    free(h->kpts);
    xlast_clear(h);
    free(h->xlast);
    free(h->xlast_obj);
    for (int k = 0; k < h->xregion_count; k++) mesh_local_free(&h->xregion[k]);
    free(h->xregion);
    free(h->xregion_obj);
    free(h);
    app->hs = NULL;
}

// The faces a call works on beyond those touching the selection (Loop Cut: the ring's faces; Knife: the faces its
// segments cross), per face 1; NULL when the selection is enough.
static uint8_t* extra_region(App* app, Mesh* m, const HsCall* c) {
    if (c->op == HSOP_LOOPCUT) {
        HsState* h = app_hs(app);
        uint8_t* fm = calloc(m->face_count + 1, 1);
        if (!fm || !h->ring_count) return fm;
        MeshTopo* t = &h->topo;
        for (uint32_t i = 0; i < h->ring_count; i++) {
            uint32_t e = h->ring[i];
            for (uint32_t k = 0; k < mt_ecount(t, e); k++) fm[t->lf[mt_eloop(t, e, k)]] = 1;
        }
        return fm;
    }
    if (c->op == HSOP_MULTICUT) { // as the Knife's (its fallback), plus the faces around the points
        HsCall k;
        memset(&k, 0, sizeof k);
        k.op = HSOP_KNIFE;
        k.p.knife.pts = c->p.multicut.pts;
        k.p.knife.count = c->p.multicut.count;
        k.p.knife.view = c->p.multicut.view;
        uint8_t* fm = extra_region(app, m, &k);
        const MeshTopo* t = fm ? app_hs_topo(app) : NULL;
        for (int i = 0; t && i < c->p.multicut.count; i++) {
            const KnifePoint* p = &c->p.multicut.pts[i];
            if (p->kind == KNIFE_HIT_FACE && p->index < m->face_count) fm[p->index] = 1;
            else if (p->kind == KNIFE_HIT_EDGE && p->index < m->edge_count)
                for (uint32_t q = 0; q < mt_ecount(t, p->index); q++) fm[t->lf[mt_eloop(t, p->index, q)]] = 1;
            else if (p->kind == KNIFE_HIT_VERT && p->index < m->vert_count)
                for (uint32_t q = t->vstart[p->index]; q < t->vstart[p->index + 1]; q++) fm[t->lf[t->vloops[q]]] = 1;
        }
        return fm;
    }
    if (c->op == HSOP_INSERT_LOOP) { // the quad ring of the edge
        uint8_t* fm = calloc(m->face_count + 1, 1);
        uint8_t* ring = calloc(m->edge_count + 1, 1);
        const MeshTopo* t = app_hs_topo(app);
        uint32_t e = UINT32_MAX;
        for (uint32_t i = 0; fm && ring && t && i < m->edge_count && e == UINT32_MAX; i++) {
            vec3 p = m->co[m->edges[i][0]], q = m->co[m->edges[i][1]];
            if ((mo_dist(p, c->p.iloop.a) < 1e-6f && mo_dist(q, c->p.iloop.b) < 1e-6f) ||
                (mo_dist(p, c->p.iloop.b) < 1e-6f && mo_dist(q, c->p.iloop.a) < 1e-6f))
                e = i;
        }
        if (e != UINT32_MAX && mesh_loopcut_ring(m, e, ring))
            for (uint32_t i = 0; i < m->edge_count; i++)
                if (ring[i] || i == e)
                    for (uint32_t q = 0; q < mt_ecount(t, i); q++) fm[t->lf[mt_eloop(t, i, q)]] = 1;
        free(ring);
        return fm;
    }
    if (c->op == HSOP_SMART_EXTRUDE && c->p.smart.wide) {
        // the boolean needs whole (closed) pieces: every piece the selection or the prism's box touches; small
        // meshes whole (the live preview changes the distance after the region is cut)
        uint8_t* fm = calloc(m->face_count + 1, 1);
        if (!fm) return NULL;
        if (m->face_count <= 200000) {
            memset(fm, 1, m->face_count);
            return fm;
        }
        uint32_t* par = malloc(sizeof *par * (m->vert_count + 1));
        uint8_t* seed = calloc(m->vert_count + 1, 1);
        if (!par || !seed) {
            free(par), free(seed);
            return fm;
        }
        for (uint32_t v = 0; v < m->vert_count; v++) par[v] = v;
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        vec3 off = v3_scale(c->p.smart.sx.dir, c->p.smart.sx.distance);
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) {
                lo = v3_min(lo, v3_min(m->co[v], v3_add(m->co[v], off)));
                hi = v3_max(hi, v3_max(m->co[v], v3_add(m->co[v], off)));
            }
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s0 = m->face_start[f], n = m->face_size[f];
            uint32_t r0 = m->loops[s0];
            while (par[r0] != r0) r0 = par[r0] = par[par[r0]];
            bool in = false;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t v = m->loops[s0 + i], r = v;
                while (par[r] != r) r = par[r] = par[par[r]];
                if (r != r0) par[r] = r0;
                vec3 p = m->co[v];
                in = in || m->vsel[v] || (p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y && p.z >= lo.z && p.z <= hi.z);
            }
            if (in) seed[r0] = 1;
        }
        for (uint32_t v = 0; v < m->vert_count; v++) { // seeds onto their final roots
            if (!(seed[v] & 1)) continue;
            uint32_t r = v;
            while (par[r] != r) r = par[r];
            seed[r] |= 2;
        }
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t r = m->loops[m->face_start[f]];
            while (par[r] != r) r = par[r];
            fm[f] = (seed[r] & 2) ? 1 : 0;
        }
        free(par), free(seed);
        return fm;
    }
    if (c->op == HSOP_KNIFE) {
        // faces crossed by a segment's plane within the segment (or all crossed ones when cutting through)
        uint8_t* fm = calloc(m->face_count + 1, 1);
        if (!fm) return NULL;
        int ns = c->p.knife.closed ? c->p.knife.count : c->p.knife.count - 1;
        for (int sgi = 0; sgi < ns; sgi++) {
            vec3 a = c->p.knife.pts[sgi].co, b = c->p.knife.pts[(sgi + 1) % c->p.knife.count].co;
            vec3 n = v3_cross(v3_sub(b, a), c->p.knife.view);
            if (mo_normalize(&n) < 1e-9f) continue;
            vec3 s = v3_cross(c->p.knife.view, n);
            mo_normalize(&s);
            float len = v3_dot(v3_sub(b, a), s);
            for (uint32_t f = 0; f < m->face_count; f++) {
                if (fm[f]) continue;
                uint32_t st = m->face_start[f], k = m->face_size[f];
                float dmin = 1e30f, dmax = -1e30f, umin = 1e30f, umax = -1e30f;
                for (uint32_t i = 0; i < k; i++) {
                    vec3 p = m->co[m->loops[st + i]];
                    float d = v3_dot(v3_sub(p, a), n), u = v3_dot(v3_sub(p, a), s) / (len != 0.0f ? len : 1.0f);
                    dmin = fminf(dmin, d);
                    dmax = fmaxf(dmax, d);
                    umin = fminf(umin, u);
                    umax = fmaxf(umax, u);
                }
                if (dmin <= 1e-6f && dmax >= -1e-6f && umax >= -1e-4f && umin <= 1.0001f) fm[f] = 1;
            }
        }
        return fm;
    }
    return NULL;
}

static bool region_begin(App* app, Mesh* m, const HsCall* c, MeshLocal* L) {
    uint8_t* fm = malloc(m->face_count + 1);
    if (!fm) return false;
    mesh_local_selection_region(m, fm);
    uint8_t* extra = extra_region(app, m, c);
    if (extra)
        for (uint32_t f = 0; f < m->face_count; f++) fm[f] = fm[f] || extra[f];
    free(extra);
    app_history_op_input(app, m, fm); // MI29: the construction history keeps the operator's input (app_history.c)
    bool ok = mesh_local_begin(m, fm, L);
    free(fm);
    return ok;
}

static void keep_as_last(App* app, const HsCall* c, MeshLocal* L) {
    HsState* h = app_hs(app);
    for (int k = 0; k < h->xlast_count; k++) mesh_local_free(&h->xlast[k]); // the other objects' (run_multi adds them)
    h->xlast_count = 0;
    mesh_local_free(&h->last_region);
    h->last_region = *L;
    memset(L, 0, sizeof *L);
    h->last = *c;
    h->last_valid = c->op != HSOP_KNIFE && c->op != HSOP_RIP && c->op != HSOP_MULTICUT; // their points are of the moment
    h->last_object = app->edit_object;
    h->redo_edited = false;
    app_history_op_done(app, c); // MI29: a node of the construction history, before the undo step is pushed
}

// ---------------------------------------------------------------------------
// Multi-object Edit Mode: the operators run on every object in Edit Mode with a selection, each on its own region; the
// modal preview and Adjust Last Operation redo the other objects too (their regions in xregion / xlast).
// ---------------------------------------------------------------------------

static Mesh* object_mesh(App* app, int i) {
    Scene* s = &app->scene;
    if (i < 0 || i >= s->object_count) return NULL;
    Object* o = &s->objects[i];
    return o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
}

// The call for object i: the object-space positions and directions it holds are the active object's.
static HsCall call_for(App* app, const HsCall* c, int i) {
    HsCall r = *c;
    Scene* s = &app->scene;
    if (i == app->edit_object || app->edit_object < 0 || i < 0 || i >= s->object_count) return r;
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[i]), &inv)) return r;
    mat4 t = mat4_mul(inv, object_matrix(&s->objects[app->edit_object])), tn;
    switch (c->op) {
    case HSOP_SPIN:
        r.p.spin.center = mat4_mul_point(t, c->p.spin.center);
        r.p.spin.axis = v3_norm(mat4_mul_dir(t, c->p.spin.axis));
        break;
    case HSOP_SMOOTH:
    case HSOP_RANDOMIZE:
    case HSOP_PUSH_PULL:
    case HSOP_TO_SPHERE:
    case HSOP_SHEAR:
        r.p.vxf.center = mat4_mul_point(t, c->p.vxf.center);
        r.p.vxf.shear_x = mat4_mul_dir(t, c->p.vxf.shear_x);
        r.p.vxf.shear_y = mat4_mul_dir(t, c->p.vxf.shear_y);
        break;
    case HSOP_BISECT:
        r.p.bisect.co = mat4_mul_point(t, c->p.bisect.co);
        if (mat4_inverse(t, &tn)) { // a plane normal goes by the inverse transpose
            vec3 n = c->p.bisect.no;
            r.p.bisect.no = v3_norm(v3(tn.m[0] * n.x + tn.m[1] * n.y + tn.m[2] * n.z, tn.m[4] * n.x + tn.m[5] * n.y + tn.m[6] * n.z,
                                       tn.m[8] * n.x + tn.m[9] * n.y + tn.m[10] * n.z));
        }
        break;
    default: break;
    }
    return r;
}

// The operators that work on each object's selection (the others are about one element under the mouse).
static bool multi_op(int op) {
    return op != HSOP_LOOPCUT && op != HSOP_KNIFE && op != HSOP_VERT_SLIDE && op != HSOP_RIP && op != HSOP_MULTICUT &&
           op != HSOP_INSERT_LOOP && op != HSOP_CLOSE_HOLE && op != HSOP_STITCH && op != HSOP_SMART_EXTRUDE;
}

static bool push_local(MeshLocal** arr, int** obj, int* count, int* cap, MeshLocal* L, int object) {
    if (*count == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        MeshLocal* na = realloc(*arr, sizeof *na * (size_t)nc);
        if (!na) return false;
        *arr = na;
        int* no = realloc(*obj, sizeof *no * (size_t)nc);
        if (!no) return false;
        *obj = no;
        *cap = nc;
    }
    (*arr)[*count] = *L;
    (*obj)[*count] = object;
    (*count)++;
    memset(L, 0, sizeof *L);
    return true;
}

static void xlast_clear(HsState* h) {
    for (int k = 0; k < h->xlast_count; k++) mesh_local_free(&h->xlast[k]);
    h->xlast_count = 0;
}

// The modal's other regions: kept as the last operator's (confirm), else each object back as it was.
static void xregion_end(App* app, bool confirm) {
    HsState* h = app->hs;
    if (confirm) xlast_clear(h);
    for (int k = 0; k < h->xregion_count; k++) {
        Mesh* m = object_mesh(app, h->xregion_obj[k]);
        if (confirm && m && h->xregion[k].result) {
            push_local(&h->xlast, &h->xlast_obj, &h->xlast_count, &h->xlast_cap, &h->xregion[k], h->xregion_obj[k]);
            continue;
        }
        if (m) mesh_local_apply(m, &h->xregion[k], NULL, NULL);
        mesh_local_free(&h->xregion[k]);
    }
    h->xregion_count = 0;
}

// The regions of the other objects with a selection, for the modal starting on the active one.
static void xregion_begin(App* app, const HsCall* c) {
    HsState* h = app->hs;
    xregion_end(app, false);
    if (!app_edit_multi(app) || !multi_op(c->op)) return;
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        Mesh* m = object_mesh(app, i);
        if (i == app->edit_object || !m || !app_edit_object_has_selection(app, i)) continue;
        MeshLocal L;
        HsCall ci = call_for(app, c, i);
        if (region_begin(app, m, &ci, &L) && !push_local(&h->xregion, &h->xregion_obj, &h->xregion_count, &h->xregion_cap, &L, i))
            mesh_local_free(&L);
    }
}

static void xregion_preview(App* app, const HsCall* c) {
    HsState* h = app->hs;
    for (int k = 0; k < h->xregion_count; k++) {
        Mesh* m = object_mesh(app, h->xregion_obj[k]);
        HsCall ci = call_for(app, c, h->xregion_obj[k]);
        if (m) mesh_local_apply(m, &h->xregion[k], hs_exec, &ci);
    }
}

// Multi-object Edit Mode: a modal on the selection starts on an object that has one (the active one if it has).
static void focus_selection(App* app) {
    if (!app_edit_multi(app) || app_edit_object_has_selection(app, app->edit_object)) return;
    for (int k = 0; k < app->edit_count; k++)
        if (app_edit_object_has_selection(app, app->edit_objects[k])) {
            app_edit_set_active(app, app->edit_objects[k]);
            return;
        }
}

// The tools that work under the mouse (Loop Cut, Knife, Poly Build) switch to the object whose face is there.
static void focus_face(App* app, float mx, float my) {
    if (!app_edit_multi(app)) return;
    Scene* s = &app->scene;
    int best = -1;
    float bd = 1e30f;
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        Mesh* m = object_mesh(app, i);
        if (!m || !s->objects[i].visible) continue;
        float d = edit_pick_distance(&app->view, &s->objects[i], m, SELECT_FACE, mx, my);
        if (d < bd) bd = d, best = i;
    }
    if (best >= 0 && best != app->edit_object) app_edit_set_active(app, best);
}

static uint32_t run_multi(App* app, const HsCall* c) {
    HsState* h = app_hs(app);
    if (!h) return 0;
    double t0 = tl_time_seconds();
    MeshLocal active_L, *others = NULL;
    int *others_obj = NULL, others_count = 0, others_cap = 0;
    bool has_active = false;
    uint32_t total = 0;
    for (int k = 0; k < app->edit_count; k++) {
        int i = app->edit_objects[k];
        Mesh* m = object_mesh(app, i);
        if (!m || !app_edit_object_has_selection(app, i)) continue;
        HsCall ci = call_for(app, c, i);
        MeshLocal L;
        if (!region_begin(app, m, &ci, &L)) continue;
        uint32_t r = mesh_local_apply(m, &L, hs_exec, &ci);
        if (!r) {
            mesh_local_free(&L);
            continue;
        }
        total += r;
        if (i == app->edit_object) {
            active_L = L;
            has_active = true;
        } else if (!push_local(&others, &others_obj, &others_count, &others_cap, &L, i)) {
            mesh_local_free(&L);
        }
    }
    double dt = tl_time_seconds() - t0;
    if (!total) {
        app_set_status(app, TR("%s: nada a fazer com esta seleção"), TR(hs_op_label(c->op)));
        free(others);
        free(others_obj);
        return 0;
    }
    if (has_active) {
        keep_as_last(app, c, &active_L);
    } else { // the active object had nothing: no Adjust Last Operation
        mesh_local_free(&h->last_region);
        h->last_valid = false;
        xlast_clear(h);
    }
    for (int k = 0; k < others_count; k++) {
        if (has_active) push_local(&h->xlast, &h->xlast_obj, &h->xlast_count, &h->xlast_cap, &others[k], others_obj[k]);
        else mesh_local_free(&others[k]);
    }
    free(others);
    free(others_obj);
    undo_push(app, hs_op_label(c->op));
    h->last_serial = app->edit_serial;
    app_set_status(app, "%s (%.0f ms)", TR(hs_op_label(c->op)), dt * 1000.0);
    return total;
}

uint32_t app_hs_run(App* app, const HsCall* c) {
    if (app_edit_multi(app) && multi_op(c->op)) return run_multi(app, c);
    Mesh* m = app_edit_mesh(app);
    HsState* h = app_hs(app);
    if (!m || !h) {
        app_set_status(app, "%s", TR("Entre no Modo Edição de uma malha"));
        return 0;
    }
    MeshLocal L;
    if (!region_begin(app, m, c, &L)) {
        app_set_status(app, "%s", TR("Selecione algo para a operação"));
        return 0;
    }
    double t0 = tl_time_seconds();
    uint32_t r = mesh_local_apply(m, &L, hs_exec, c);
    double dt = tl_time_seconds() - t0;
    if (!r) {
        mesh_local_free(&L);
        app_set_status(app, TR("%s: nada a fazer com esta seleção"), TR(hs_op_label(c->op)));
        return 0;
    }
    keep_as_last(app, c, &L);
    undo_push(app, hs_op_label(c->op));
    h->last_serial = app->edit_serial;
    if (h->last_valid)
        app_set_status(app, TR("%s (%.0f ms) — ajuste em \"Ajustar última operação\" (F9)"), TR(hs_op_label(c->op)), dt * 1000.0);
    else
        app_set_status(app, "%s (%.0f ms)", TR(hs_op_label(c->op)), dt * 1000.0);
    return r;
}

bool app_hs_last_valid(App* app) {
    HsState* h = app->hs;
    return h && h->last_valid && h->last_serial == app->edit_serial && app->edit_object == h->last_object &&
           app_edit_mesh(app) && h->last_region.active && h->modal == HSM_NONE;
}

bool app_hs_redo(App* app, bool amend) {
    if (!app_hs_last_valid(app)) return false;
    HsState* h = app->hs;
    Mesh* m = app_edit_mesh(app);
    mesh_local_apply(m, &h->last_region, hs_exec, &h->last);
    for (int k = 0; k < h->xlast_count; k++) { // multi-object Edit Mode: the other objects too
        Mesh* om = object_mesh(app, h->xlast_obj[k]);
        HsCall ci = call_for(app, &h->last, h->xlast_obj[k]);
        if (om) mesh_local_apply(om, &h->xlast[k], hs_exec, &ci);
    }
    app_history_op_redone(app, &h->last); // MI29: the history's last node takes the new settings
    h->redo_edited = !amend;
    if (amend) {
        undo_amend(app);
        h->last_serial = app->edit_serial;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Topology and BVH cache of the edited mesh
// ---------------------------------------------------------------------------

static bool cache_mesh(HsState* h, const Mesh* m) {
    if (h->topo_mesh == m && h->topo_rev == m->revision && h->topo.le) return true;
    mesh_topo_free(&h->topo);
    mesh_bvh_free(&h->bvh);
    h->topo_mesh = NULL;
    if (!mesh_topo_build(&h->topo, m) || !mesh_bvh_build(&h->bvh, m)) return false;
    h->topo_mesh = m;
    h->topo_rev = m->revision;
    return true;
}

// The edge ring through e across quads (Blender's loop cut ring), into h->ring.
static void walk_ring(HsState* h, const Mesh* m, uint32_t e0) {
    const MeshTopo* t = &h->topo;
    h->ring_count = 0;
    if (e0 >= m->edge_count) return;
    uint8_t* seen = calloc(m->edge_count + 1, 1);
    if (!seen) return;
    for (int dir = 0; dir < 2; dir++) {
        uint32_t e = e0, came = UINT32_MAX;
        if (dir == 1) {
            // the other way: start again from e0 through its other face
            if (mt_ecount(t, e0) < 2) break;
        }
        for (uint32_t guard = 0; guard < m->edge_count; guard++) {
            if (!seen[e]) {
                seen[e] = 1;
                if (h->ring_count == h->ring_cap) {
                    h->ring_cap = h->ring_cap ? h->ring_cap * 2 : 256;
                    uint32_t* nr = realloc(h->ring, sizeof *nr * h->ring_cap);
                    if (!nr) break;
                    h->ring = nr;
                }
                h->ring[h->ring_count++] = e;
            } else if (e != e0) {
                break;
            }
            // the quad of e that the walk didn't come from (dir picks the first face at the start)
            uint32_t next = UINT32_MAX;
            for (uint32_t k = 0; k < mt_ecount(t, e); k++) {
                uint32_t l = mt_eloop(t, e, k), f = t->lf[l];
                if (f == came) continue;
                if (e == e0 && guard == 0 && (int)k != dir) continue;
                if (m->face_size[f] != 4) continue;
                uint32_t opp = t->le[mt_lnext(t, mt_lnext(t, l))];
                came = f;
                next = opp;
                break;
            }
            if (next == UINT32_MAX || next == e0) break;
            e = next;
        }
    }
    free(seen);
}

// ---------------------------------------------------------------------------
// Modal tools
// ---------------------------------------------------------------------------

bool app_hs_modal_active(App* app) { return app->hs && app->hs->modal != HSM_NONE; }

static vec3 world_of(App* app, vec3 local) {
    Object* o = app_mode_object(app);
    return o ? mat4_mul_point(object_matrix(o), local) : local;
}

static mat4 inv_obj(App* app) {
    Object* o = app_mode_object(app);
    mat4 inv = mat4_identity();
    if (o) mat4_inverse(object_matrix(o), &inv);
    return inv;
}

static void preview(App* app) {
    HsState* h = app->hs;
    Mesh* m = app_edit_mesh(app);
    if (!m || !h->region_on) return;
    mesh_local_apply(m, &h->region, hs_exec, &h->call);
    xregion_preview(app, &h->call);
}

// --- Typed values (revisão da modelagem): the modal's main value as Blender's NumInput ---------------------------------

// The value typing changes and its unit (scale: the typed base unit to the value's: degrees to radians). NULL: none.
static float* typed_target(HsState* h, NumUnit* unit, float* scale) {
    *scale = 1.0f;
    *unit = num_unit(NUMU_NONE, 1.0);
    HsCall* c = &h->call;
    switch (h->modal) {
    case HSM_BEVEL:
        if (c->p.bevel.offset_type == BEVEL_PERCENT) return &c->p.bevel.offset_pct;
        *unit = num_unit(NUMU_LENGTH, 1.0);
        return &c->p.bevel.offset;
    case HSM_INSET: *unit = num_unit(NUMU_LENGTH, 1.0); return &c->p.inset.thickness;
    case HSM_SHRINK: *unit = num_unit(NUMU_LENGTH, 1.0); return &c->p.shrink.value;
    case HSM_CREASE:
    case HSM_BWEIGHT: return &c->p.edge.value;
    case HSM_EDGE_SLIDE: return c->op == HSOP_VERT_SLIDE ? &c->p.vslide.factor : &c->p.slide.factor;
    case HSM_VXF:
        if (c->op == HSOP_RANDOMIZE || c->op == HSOP_PUSH_PULL) *unit = num_unit(NUMU_LENGTH, 1.0);
        return &c->p.vxf.value;
    case HSM_OFFSET_LOOP: return &c->p.offset.factor;
    case HSM_SPIN:
        *unit = num_unit(NUMU_ANGLE, 1.0);
        *scale = TL_DEG2RAD(1.0f);
        return &c->p.spin.angle;
    default: return NULL;
    }
}

// Feeds the frame's typed characters; true while something is typed (the mouse then doesn't change the value).
static bool typing(HsState* h, ImGuiIO* io) {
    NumUnit unit;
    float scale;
    if (!typed_target(h, &unit, &scale)) return false;
    if (h->num_modal != h->modal) {
        numinput_reset(&h->num, 1, unit);
        h->num_modal = h->modal;
    }
    for (int i = 0; i < io->InputQueueCharacters.Size; i++) {
        unsigned int ch = io->InputQueueCharacters.Data[i];
        // '+' and the bevel's '-' are the keypad's segment keys; letters are the modals' own switches
        bool ok = (ch >= '0' && ch <= '9') || ch == '.' || ch == ',' || (ch == '-' && h->modal != HSM_BEVEL);
        if (ok) numinput_char(&h->num, ch == ',' ? '.' : ch);
    }
    if (h->num.active && igIsKeyPressed_Bool(ImGuiKey_Backspace, true)) numinput_backspace(&h->num, io->KeyCtrl);
    return h->num.active;
}

static void preview(App* app);

// The typed value into the call (and the preview when it changed).
static void typed_apply(App* app, HsState* h) {
    NumUnit unit;
    float scale;
    float* t = typed_target(h, &unit, &scale);
    double v;
    if (!t || !h->num.active || !numinput_value(&h->num, 0, &v, NULL, 0)) return;
    float f = (float)v * scale;
    if (h->modal == HSM_EDGE_SLIDE || h->modal == HSM_CREASE || h->modal == HSM_BWEIGHT) f = clampf(f, -1.0f, 1.0f);
    if (h->modal == HSM_OFFSET_LOOP) f = clampf(f, 0.01f, 0.99f);
    if (*t == f) return;
    *t = f;
    preview(app);
}

bool app_hs_hud(App* app, char* out, size_t cap) {
    HsState* h = app->hs;
    if (!h || h->modal == HSM_NONE || !cap) return false;
    const HsCall* c = &h->call;
    char typed[NUMINPUT_LEN + 8] = "";
    if (h->num.active && h->num_modal == h->modal) numinput_text(&h->num, 0, typed, sizeof typed);
    const char* v = typed;
    char num[64];
    switch (h->modal) {
    case HSM_BEVEL:
        if (!typed[0]) {
            if (c->p.bevel.offset_type == BEVEL_PERCENT) snprintf(num, sizeof num, "%.1f%%", c->p.bevel.offset_pct);
            else snprintf(num, sizeof num, "%.4f m", c->p.bevel.offset);
            v = num;
        }
        snprintf(out, cap, TR("%s  %d seg."), v, c->p.bevel.segments);
        return true;
    case HSM_INSET: snprintf(num, sizeof num, "%.4f m", c->p.inset.thickness); break;
    case HSM_SHRINK: snprintf(num, sizeof num, "%+.4f m", c->p.shrink.value); break;
    case HSM_CREASE:
    case HSM_BWEIGHT: snprintf(num, sizeof num, "%+.3f", c->p.edge.value); break;
    case HSM_EDGE_SLIDE: snprintf(num, sizeof num, "%.3f", c->op == HSOP_VERT_SLIDE ? c->p.vslide.factor : c->p.slide.factor); break;
    case HSM_VXF: snprintf(num, sizeof num, "%.4f", c->p.vxf.value); break;
    case HSM_OFFSET_LOOP: snprintf(num, sizeof num, "%.3f", c->p.offset.factor); break;
    case HSM_SPIN:
        if (!typed[0]) snprintf(num, sizeof num, "%.1f°", TL_RAD2DEG(c->p.spin.angle)), v = num;
        snprintf(out, cap, TR("%s  %d passos"), v, c->p.spin.steps);
        return true;
    case HSM_LOOPCUT:
    case HSM_LOOPSLIDE: snprintf(out, cap, TR("%d corte(s)"), h->loopcut_cuts); return true;
    case HSM_KNIFE: snprintf(out, cap, TR("%d ponto(s)"), h->kcount); return true;
    default: return false;
    }
    snprintf(out, cap, "%s", typed[0] ? typed : num);
    return true;
}

static void modal_end(App* app, bool confirm) {
    HsState* h = app->hs;
    h->num_modal = HSM_NONE;
    h->num.active = false;
    Mesh* m = app_edit_mesh(app);
    if (h->region_on && m) {
        if (confirm && h->region.result) {
            keep_as_last(app, &h->call, &h->region);
            xregion_end(app, true);
            undo_push(app, hs_op_label(h->call.op));
            h->last_serial = app->edit_serial;
        } else {
            mesh_local_apply(m, &h->region, NULL, NULL); // the region as it was
            mesh_local_free(&h->region);
        }
    }
    xregion_end(app, false); // the other objects back as they were (a confirmed modal kept them above)
    h->region_on = false;
    h->modal = HSM_NONE;
    h->kcount = 0;
    h->ring_count = 0;
    h->release_confirm = false;
    app->view.header[0] = '\0';
}

static HsCall s_pending; // the call app_hs_modal_begin_with hands to app_hs_modal_begin

void app_hs_modal_begin(App* app, int modal) {
    HsState* h = app_hs(app);
    if (!h || app->view.modal != MODAL_NONE || h->modal != HSM_NONE) return;
    // multi-object Edit Mode: start on an object with a selection (the toolbar tools set their call on the active one)
    if (modal != HSM_LOOPCUT && modal != HSM_KNIFE && modal != HSM_VXF && modal != HSM_OFFSET_LOOP && modal != HSM_SPIN &&
        modal != HSM_EXT)
        focus_selection(app);
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    h->start_mx = h->last_mx = mx;
    h->start_my = h->last_my = my;
    h->profile_drag = false;
    h->curv_drag = false;
    memset(&h->call, 0, sizeof h->call);
    vec3 med;
    bool has_sel = app_edit_median(app, &med);
    if (modal != HSM_LOOPCUT && modal != HSM_KNIFE && !has_sel) {
        app_set_status(app, "%s", TR("Selecione algo para a operação"));
        return;
    }
    if (has_sel) {
        h->center = world_of(app, med);
        float cx = mx, cy = my;
        view3d_project(&app->view, h->center, &cx, &cy);
        h->start_dist = hypotf(mx - cx, my - cy);
        if (h->start_dist < 20.0f) h->start_dist = 20.0f;
        h->unit_px = view3d_pixel_size(&app->view, h->center);
    }
    switch (modal) {
    case HSM_BEVEL:
        h->call.op = HSOP_BEVEL;
        h->call.p.bevel = h->bevel;
        h->call.p.bevel.offset = 0.0f;
        h->call.p.bevel.offset_pct = 0.0f;
        break;
    case HSM_INSET:
        h->call.op = HSOP_INSET;
        h->call.p.inset = h->inset;
        h->call.p.inset.thickness = 0.0f;
        h->call.p.inset.depth = 0.0f;
        break;
    case HSM_SHRINK:
        h->call.op = HSOP_SHRINK_FATTEN;
        h->call.p.shrink.even = true;
        break;
    case HSM_CREASE:
    case HSM_BWEIGHT:
        h->call.op = modal == HSM_CREASE ? HSOP_CREASE : HSOP_BWEIGHT;
        h->call.p.edge.relative = true;
        if (!mesh_selected_edge_count(m)) {
            app_set_status(app, "%s", TR("Selecione arestas"));
            return;
        }
        break;
    case HSM_EDGE_SLIDE:
        h->call.op = HSOP_EDGE_SLIDE;
        h->call.p.slide.clamp = true;
        break;
    case HSM_VXF:
    case HSM_OFFSET_LOOP:
    case HSM_SPIN:
    case HSM_EXT:
    case HSM_REBEVEL:
    case HSM_PRESS_PULL:
        h->call = s_pending; // app_hs_modal_begin_with
        break;
    case HSM_LOOPCUT:
    case HSM_KNIFE:
        if (!cache_mesh(h, m)) return;
        h->hover_edge = UINT32_MAX;
        h->ring_count = 0;
        h->kcount = 0;
        h->khover_ok = false;
        break;
    default: return;
    }
    h->modal = modal;
    if (modal != HSM_LOOPCUT && modal != HSM_KNIFE) {
        h->region_on = region_begin(app, m, &h->call, &h->region);
        if (!h->region_on) {
            h->modal = HSM_NONE;
            return;
        }
        xregion_begin(app, &h->call); // the other objects in Edit Mode with a selection
        preview(app);
    }
}

static uint32_t hover_edge(App* app, float mx, float my);
static void loopcut_modal(App* app, float mx, float my, ImGuiIO* io);
static void knife_modal(App* app, float mx, float my, ImGuiIO* io);

// A modal of the Edit Mode toolbar with its call ready (HSM_VXF, HSM_OFFSET_LOOP, HSM_SPIN).
bool app_hs_modal_begin_with(App* app, int modal, const HsCall* c, bool release_confirm) {
    s_pending = *c;
    app_hs_modal_begin(app, modal);
    HsState* h = app->hs;
    if (!h || h->modal != modal) return false;
    h->release_confirm = release_confirm;
    if (modal == HSM_SPIN) { // the angle is measured around the spin center on screen
        h->center = world_of(app, c->p.spin.center);
        float cx = h->start_mx, cy = h->start_my;
        view3d_project(&app->view, h->center, &cx, &cy);
        h->spin_angle0 = atan2f(h->start_my - cy, h->start_mx - cx);
        h->spin_acc = 0.0f;
        h->profile_drag = false;
    }
    return true;
}

const MeshTopo* app_hs_topo(App* app) {
    HsState* h = app_hs(app);
    Mesh* m = app_edit_mesh(app);
    return h && m && cache_mesh(h, m) ? &h->topo : NULL;
}
const MeshBvh* app_hs_bvh(App* app) {
    HsState* h = app_hs(app);
    Mesh* m = app_edit_mesh(app);
    return h && m && cache_mesh(h, m) ? &h->bvh : NULL;
}
void app_hs_modal_preview(App* app) {
    if (app->hs && app->hs->modal != HSM_NONE) preview(app);
}
void app_hs_modal_finish(App* app, bool confirm) {
    if (app->hs && app->hs->modal != HSM_NONE) modal_end(app, confirm);
}

// Loop Cut tool hover: the ring under the mouse (UINT32_MAX edge: none), for the preview.
void app_hs_loopcut_hover(App* app, float mx, float my) {
    HsState* h = app_hs(app);
    if (h && h->modal == HSM_NONE) focus_face(app, mx, my);
    Mesh* m = app_edit_mesh(app);
    if (!h || !m || h->modal != HSM_NONE) return;
    if (mx == h->last_mx && my == h->last_my && h->topo_mesh == m && h->topo_rev == m->revision) return;
    h->last_mx = mx;
    h->last_my = my;
    uint32_t e = hover_edge(app, mx, my);
    if (e != h->hover_edge || !h->ring_count) {
        h->hover_edge = e;
        if (e != UINT32_MAX) walk_ring(h, m, e);
        else h->ring_count = 0;
    }
}

void app_hs_hover_clear(App* app) {
    if (app->hs && app->hs->modal == HSM_NONE) {
        app->hs->ring_count = 0;
        app->hs->hover_edge = UINT32_MAX;
    }
}

// The Loop Cut and Knife tools start on a press: the modal begins and handles that same click (the cut and slide,
// or the knife's first point). release_confirm: the slide ends when the button is released.
bool app_hs_tool_press(App* app, int modal, float mx, float my, bool release_confirm) {
    HsState* h = app_hs(app);
    if (!h || !app_edit_mesh(app)) return false;
    if (modal == HSM_LOOPCUT) {
        app_hs_loopcut_hover(app, mx, my);
        if (h->hover_edge == UINT32_MAX || !h->ring_count) return false;
    }
    uint32_t keep_edge = h->hover_edge;
    app_hs_modal_begin(app, modal);
    if (h->modal != modal) return false;
    if (modal == HSM_LOOPCUT) {
        h->hover_edge = keep_edge;
        walk_ring(h, app_edit_mesh(app), keep_edge);
        h->last_mx = mx, h->last_my = my;
    }
    h->release_confirm = release_confirm;
    ImGuiIO* io = igGetIO_Nil();
    if (modal == HSM_LOOPCUT) loopcut_modal(app, mx, my, io);
    else if (modal == HSM_KNIFE) knife_modal(app, mx, my, io);
    return true;
}

// What is under the mouse in the edited mesh (Poly Build's preselection): a vertex within 12 px, else an edge within
// 8 px (face edges, then loose ones), else the face hit. Returns the PolyBuildKind and the index.
int app_hs_pick_element(App* app, float mx, float my, uint32_t* idx) {
    HsState* h = app_hs(app);
    focus_face(app, mx, my);
    Mesh* m = app_edit_mesh(app);
    if (!h || !m) return POLYBUILD_NONE;
    float sc = app->ui_scale;
    uint32_t best = UINT32_MAX;
    float bd = 12.0f * sc;
    for (uint32_t v = 0; v < m->vert_count; v++) { // vertices on screen (cheap enough per hover; the mesh is edited)
        float x, y;
        if (!view3d_project(&app->view, world_of(app, m->co[v]), &x, &y)) continue;
        float d = hypotf(x - mx, y - my);
        if (d < bd) bd = d, best = v;
    }
    uint32_t f = UINT32_MAX;
    float hit_t = -1.0f;
    if (cache_mesh(h, m) && m->face_count) {
        vec3 ro, rd;
        view3d_ray(&app->view, mx, my, &ro, &rd);
        mat4 inv = inv_obj(app);
        hit_t = mesh_bvh_ray(&h->bvh, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), &f, NULL);
    }
    if (best != UINT32_MAX) {
        *idx = best;
        return POLYBUILD_VERT;
    }
    bd = 8.0f * sc;
    for (uint32_t e = 0; e < m->edge_count + m->loose_count; e++) {
        const uint32_t* p = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
        float ax, ay, bx, by;
        if (!view3d_project(&app->view, world_of(app, m->co[p[0]]), &ax, &ay) ||
            !view3d_project(&app->view, world_of(app, m->co[p[1]]), &bx, &by))
            continue;
        float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        float t = l2 > 0.0f ? clampf(((mx - ax) * dx + (my - ay) * dy) / l2, 0.0f, 1.0f) : 0.0f;
        float d = hypotf(mx - (ax + dx * t), my - (ay + dy * t));
        if (d < bd) bd = d, best = e;
    }
    if (best != UINT32_MAX) {
        *idx = best;
        return POLYBUILD_EDGE;
    }
    if (hit_t >= 0.0f && f != UINT32_MAX) {
        *idx = f;
        return POLYBUILD_FACE;
    }
    return POLYBUILD_NONE;
}

static float mouse_dist(App* app, float mx, float my) {
    HsState* h = app->hs;
    float cx, cy;
    if (!view3d_project(&app->view, h->center, &cx, &cy)) return h->start_dist;
    return hypotf(mx - cx, my - cy);
}

static bool key(int k) { return igIsKeyPressed_Bool((ImGuiKey)k, false); }
static bool confirm_pressed(App* app) {
    if (app->hs && app->hs->release_confirm && !igIsMouseDown_Nil(ImGuiMouseButton_Left)) return true;
    return igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM) ||
           key(ImGuiKey_KeypadEnter);
}
static bool cancel_pressed(App* app) {
    return igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL);
}

// MR-D: Quad Chamfer (Q) and Curvature (K) after the Bevel's header
static void quad_header(App* app, const BevelParams* bp) {
    size_t n = strlen(app->view.header);
    if (n + 1 < sizeof app->view.header)
        snprintf(app->view.header + n, sizeof app->view.header - n, TR("  Quad Chamfer (Q) %s  Curvatura (K) %.2f"),
                 bp->quad ? TR("sim") : TR("não"), 1.0f - bp->flat);
}

static void bevel_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    BevelParams* bp = &h->call.p.bevel;
    bool changed = false;
    if (io->MouseWheel != 0.0f || key(ImGuiKey_KeypadAdd) || key(ImGuiKey_KeypadSubtract)) {
        int d = io->MouseWheel > 0.0f || key(ImGuiKey_KeypadAdd) ? 1 : -1;
        bp->segments = bp->segments + d < 1 ? 1 : (bp->segments + d > 100 ? 100 : bp->segments + d);
        changed = true;
    }
    if (key(ImGuiKey_P)) h->profile_drag = !h->profile_drag, h->curv_drag = false;
    if (key(ImGuiKey_K)) h->curv_drag = !h->curv_drag, h->profile_drag = false;
    if (key(ImGuiKey_Q)) bp->quad = !bp->quad, changed = true;
    if (key(ImGuiKey_C)) bp->clamp_overlap = !bp->clamp_overlap, changed = true;
    if (key(ImGuiKey_H)) bp->harden_normals = !bp->harden_normals, changed = true;
    if (key(ImGuiKey_V)) bp->vertices = !bp->vertices, changed = true;
    if (key(ImGuiKey_M)) bp->offset_type = (bp->offset_type + 1) % 5, changed = true;
    if (mx != h->last_mx || my != h->last_my || changed) {
        float d = mouse_dist(app, mx, my);
        if (h->profile_drag) {
            bp->profile = clampf(0.5f + (my - h->start_my) * -0.004f, 0.0f, 1.0f);
        } else if (h->curv_drag) {
            bp->flat = clampf((my - h->start_my) * 0.004f, 0.0f, 1.0f); // up: curved (1 - flat)
        } else {
            float amount = fmaxf(0.0f, (d - h->start_dist) * h->unit_px);
            if (io->KeyShift) amount *= 0.1f;
            if (io->KeyCtrl) amount = roundf(amount * 100.0f) / 100.0f;
            if (bp->offset_type == BEVEL_PERCENT) bp->offset_pct = clampf(amount / fmaxf(h->unit_px * h->start_dist, 1e-6f) * 25.0f, 0.0f, 100.0f);
            else bp->offset = amount;
        }
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    static const char* types[5] = { N_("Deslocamento"), N_("Largura"), N_("Profundidade"), N_("Porcentagem"), N_("Absoluto") };
    snprintf(app->view.header, sizeof app->view.header,
             TR("Bevel: %s %.4f  Segmentos (roda) %d  Perfil (P) %.2f  Tipo (M) %s  Limitar sobreposição (C) %s  "
                "Endurecer normais (H) %s  Vértices (V) %s"),
             TR(types[bp->offset_type]), bp->offset_type == BEVEL_PERCENT ? bp->offset_pct : bp->offset, bp->segments,
             bp->profile, TR(types[bp->offset_type]), bp->clamp_overlap ? TR("sim") : TR("não"),
             bp->harden_normals ? TR("sim") : TR("não"), bp->vertices ? TR("sim") : TR("não"));
    quad_header(app, bp);
    if (confirm_pressed(app)) {
        h->bevel = *bp; // the next bevel starts with these settings
        modal_end(app, true);
    } else if (cancel_pressed(app)) {
        modal_end(app, false);
    }
}

// MR-D: a bevel made again from its sharp edges (Rebevel): the mouse changes its width from the measured one, the wheel
// its segments (1 = chamfer, more = fillet), P the profile (Tension with Quad), Q Quad Chamfer, K Curvature.
static void rebevel_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    BevelParams* bp = &h->call.p.bevel;
    bool changed = false;
    if (io->MouseWheel != 0.0f || key(ImGuiKey_KeypadAdd) || key(ImGuiKey_KeypadSubtract)) {
        int d = io->MouseWheel > 0.0f || key(ImGuiKey_KeypadAdd) ? 1 : -1;
        bp->segments = bp->segments + d < 1 ? 1 : (bp->segments + d > 100 ? 100 : bp->segments + d);
        changed = true;
    }
    if (key(ImGuiKey_P)) h->profile_drag = !h->profile_drag, h->curv_drag = false;
    if (key(ImGuiKey_K)) h->curv_drag = !h->curv_drag, h->profile_drag = false;
    if (key(ImGuiKey_Q)) bp->quad = !bp->quad, changed = true;
    if (key(ImGuiKey_C)) bp->clamp_overlap = !bp->clamp_overlap, changed = true;
    if (mx != h->last_mx || my != h->last_my || changed) {
        if (h->profile_drag) {
            bp->profile = clampf(0.5f + (my - h->start_my) * -0.004f, 0.0f, 1.0f);
        } else if (h->curv_drag) {
            bp->flat = clampf((my - h->start_my) * 0.004f, 0.0f, 1.0f);
        } else {
            float dw = (mouse_dist(app, mx, my) - h->start_dist) * h->unit_px;
            if (io->KeyShift) dw *= 0.1f;
            float w = fmaxf(h->rebevel_w0 * 0.01f, h->rebevel_w0 + dw);
            if (io->KeyCtrl) w = fmaxf(0.01f, roundf(w * 100.0f) / 100.0f);
            bp->offset = w;
        }
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    snprintf(app->view.header, sizeof app->view.header,
             TR("Mudar bevel: largura %.4f m (era %.4f)  Segmentos (roda) %d (eram %d)  Perfil (P) %.2f"), bp->offset,
             h->rebevel_w0, bp->segments, h->rebevel_seg0, bp->profile);
    quad_header(app, bp);
    if (confirm_pressed(app)) {
        modal_end(app, true);
    } else if (cancel_pressed(app)) {
        modal_end(app, false);
    }
}

// MR-D: Press Pull on faces: the mouse along the faces' normal on screen extrudes them out (or in).
static void press_pull_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    float* val = &h->call.p.shrink.value;
    if (mx != h->last_mx || my != h->last_my) {
        float t = ((mx - h->start_mx) * h->pp_dx + (my - h->start_my) * h->pp_dy) / fmaxf(h->pp_px, 1e-6f);
        if (io->KeyShift) t *= 0.1f;
        if (io->KeyCtrl) t = roundf(t * 100.0f) / 100.0f;
        *val = t;
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    snprintf(app->view.header, sizeof app->view.header,
             TR("Press Pull (faces): %.4f m  arraste ao longo da normal; para dentro empurra  Shift fino, Ctrl passos de 0,01"),
             *val);
    if (confirm_pressed(app)) {
        modal_end(app, fabsf(*val) > 1e-6f); // no distance: nothing (no zero-length extrusion)
    } else if (cancel_pressed(app)) {
        modal_end(app, false);
    }
}

static void inset_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    InsetParams* ip = &h->call.p.inset;
    bool changed = false;
    if (input_action(app, KM_MESH_INSET) || key(ImGuiKey_I)) ip->use_individual = !ip->use_individual, changed = true;
    if (key(ImGuiKey_B)) ip->use_boundary = !ip->use_boundary, changed = true;
    if (key(ImGuiKey_O)) ip->use_outset = !ip->use_outset, changed = true;
    if (key(ImGuiKey_E)) ip->use_even_offset = !ip->use_even_offset, changed = true;
    if (mx != h->last_mx || my != h->last_my || changed) {
        float d = mouse_dist(app, mx, my);
        float amount = (h->start_dist - d) * h->unit_px; // toward the middle: thicker, as Blender
        if (io->KeyShift) amount *= 0.1f;
        if (io->KeyCtrl) ip->depth = (d - h->start_dist) * h->unit_px; // Ctrl: the depth
        else ip->thickness = fmaxf(0.0f, -amount < 0 ? fabsf(amount) : fabsf(amount));
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    snprintf(app->view.header, sizeof app->view.header,
             TR("Inset: espessura %.4f  profundidade (Ctrl) %.4f  Individual (I) %s  Borda (B) %s  Para fora (O) %s  Uniforme (E) %s"),
             ip->thickness, ip->depth, ip->use_individual ? TR("sim") : TR("não"), ip->use_boundary ? TR("sim") : TR("não"),
             ip->use_outset ? TR("sim") : TR("não"), ip->use_even_offset ? TR("sim") : TR("não"));
    if (confirm_pressed(app)) {
        h->inset = *ip;
        modal_end(app, true);
    } else if (cancel_pressed(app)) {
        modal_end(app, false);
    }
}

static int vslide_pick(App* app, const HsState* h, float dx, float dy, float* wx, float* wy);

static void value_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    if (mx != h->last_mx || my != h->last_my) {
        float d = mouse_dist(app, mx, my);
        if (h->modal == HSM_SHRINK) {
            float v = (d - h->start_dist) * h->unit_px;
            if (io->KeyShift) v *= 0.1f;
            h->call.p.shrink.value = v;
            h->call.p.shrink.even = !io->KeyAlt;
        } else if (h->modal == HSM_EDGE_SLIDE && h->call.op == HSOP_VERT_SLIDE) {
            // Vertex Slide (relatório #99: G G did nothing: the factor went into the edge slide's member of the union,
            // over the target): the edge whose direction on screen is nearest the mouse's from the vertex, the vertex
            // on it as far as the mouse is along it
            float dx = mx - h->vslide_sx, dy = my - h->vslide_sy, wx, wy;
            if (dx * dx + dy * dy > 64.0f) {
                int w = vslide_pick(app, h, dx, dy, &wx, &wy);
                if (w >= 0) {
                    h->call.p.vslide.target = h->vslide_nb[w];
                    h->slide_dx = wx - h->vslide_sx, h->slide_dy = wy - h->vslide_sy;
                }
            }
            float l2 = h->slide_dx * h->slide_dx + h->slide_dy * h->slide_dy;
            float f = l2 > 1e-6f ? (dx * h->slide_dx + dy * h->slide_dy) / l2 : 0.0f;
            h->call.p.vslide.factor = clampf(f, 0.0f, 1.0f);
        } else if (h->modal == HSM_EDGE_SLIDE) {
            float l2 = h->slide_dx * h->slide_dx + h->slide_dy * h->slide_dy;
            float f = l2 > 1e-6f ? ((mx - h->start_mx) * h->slide_dx + (my - h->start_my) * h->slide_dy) / l2 : 0.0f;
            h->call.p.slide.factor = clampf(f, -1.0f, 1.0f);
            if (key(ImGuiKey_E)) h->call.p.slide.even = !h->call.p.slide.even;
            if (key(ImGuiKey_F)) h->call.p.slide.flip = !h->call.p.slide.flip;
        } else {
            float v = clampf(d / h->start_dist - 1.0f, -1.0f, 1.0f);
            if (io->KeyCtrl) v = roundf(v * 10.0f) / 10.0f;
            h->call.p.edge.value = v;
        }
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    if (h->modal == HSM_SHRINK)
        snprintf(app->view.header, sizeof app->view.header, TR("Encolher / inflar: %.4f  (Alt: espessura não uniforme)"),
                 h->call.p.shrink.value);
    else if (h->modal == HSM_EDGE_SLIDE && h->call.op == HSOP_VERT_SLIDE)
        snprintf(app->view.header, sizeof app->view.header, TR("Deslizar vértice: %.3f  (a aresta segue a direção do mouse)"),
                 h->call.p.vslide.factor);
    else if (h->modal == HSM_EDGE_SLIDE)
        snprintf(app->view.header, sizeof app->view.header, TR("Deslizar arestas: %.3f  Uniforme (E) %s  Inverter (F) %s"),
                 h->call.p.slide.factor, h->call.p.slide.even ? TR("sim") : TR("não"), h->call.p.slide.flip ? TR("sim") : TR("não"));
    else
        snprintf(app->view.header, sizeof app->view.header, h->modal == HSM_CREASE ? TR("Crease: %+.3f") : TR("Peso de bevel: %+.3f"),
                 h->call.p.edge.value);
    if (confirm_pressed(app)) modal_end(app, true);
    else if (cancel_pressed(app)) modal_end(app, false);
}

// The Edit Mode toolbar's value tools (app_meshtool.c): Smooth / To Sphere follow the mouse to the right (a factor),
// Randomize too (a distance), Push/Pull its distance to the center, Shear its move along the handle's direction,
// Offset Edge Loop Cut its distance from the press along the rail.
static void vxf_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    float sc = app->ui_scale > 0.0f ? app->ui_scale : 1.0f;
    if (mx != h->last_mx || my != h->last_my || key(ImGuiKey_LeftCtrl) || key(ImGuiKey_RightCtrl)) {
        float dx = (mx - h->start_mx) / sc;
        float* val = h->modal == HSM_OFFSET_LOOP ? &h->call.p.offset.factor : &h->call.p.vxf.value;
        float v = 0.0f;
        switch (h->modal == HSM_OFFSET_LOOP ? -1 : h->call.op) {
        case -1: v = clampf(hypotf(mx - h->start_mx, my - h->start_my) / fmaxf(h->rail_px, 1.0f), 0.01f, 0.99f); break;
        case HSOP_SMOOTH:
        case HSOP_TO_SPHERE: v = clampf(dx / 300.0f, 0.0f, 1.0f); break;
        case HSOP_RANDOMIZE: v = fmaxf(0.0f, mx - h->start_mx) * h->unit_px; break;
        case HSOP_PUSH_PULL: v = (h->start_dist - mouse_dist(app, mx, my)) * h->unit_px; break;
        case HSOP_SHEAR: v = (mx - h->start_mx) * h->slide_dx + (my - h->start_my) * h->slide_dy; break;
        default: break;
        }
        if (io->KeyShift) v *= 0.1f;
        if (io->KeyCtrl) v = roundf(v * 10.0f) / 10.0f;
        if (h->modal == HSM_OFFSET_LOOP) v = clampf(v, 0.01f, 0.99f);
        *val = v;
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    if (h->modal == HSM_OFFSET_LOOP)
        snprintf(app->view.header, sizeof app->view.header, TR("Corte de loop deslocado: %.3f"), h->call.p.offset.factor);
    else
        snprintf(app->view.header, sizeof app->view.header, "%s: %.4f", TR(hs_op_label(h->call.op)), h->call.p.vxf.value);
    if (confirm_pressed(app)) modal_end(app, true);
    else if (cancel_pressed(app)) modal_end(app, false);
}

// Spin with the angle following the mouse around the 3D cursor (Blender's spin tool: steps from the tool settings).
static void spin_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    if (mx != h->last_mx || my != h->last_my || io->KeyCtrl != (h->profile_drag)) {
        float cx, cy;
        if (view3d_project(&app->view, h->center, &cx, &cy)) {
            float a = atan2f(my - cy, mx - cx), d = a - h->spin_angle0;
            while (d > TL_PI) d -= 2.0f * TL_PI;
            while (d < -TL_PI) d += 2.0f * TL_PI;
            h->spin_acc += d;
            h->spin_angle0 = a;
            // follow the mouse: the axis toward the viewer turns the other way on screen (spin goes clockwise)
            vec3 axis_w = v3_norm(mat4_mul_dir(object_matrix(app_mode_object(app)), h->call.p.spin.axis));
            vec3 to_eye = v3_scale(app->view.forward, -1.0f);
            float ang = h->spin_acc * (v3_dot(axis_w, to_eye) >= 0.0f ? 1.0f : -1.0f);
            if (io->KeyCtrl) ang = roundf(ang / TL_DEG2RAD(5.0f)) * TL_DEG2RAD(5.0f);
            h->call.p.spin.angle = ang;
        }
        h->profile_drag = io->KeyCtrl;
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    snprintf(app->view.header, sizeof app->view.header, TR("Girar (Spin): %.1f°  passos %d  (Ctrl: de 5 em 5°)"),
             TL_RAD2DEG(h->call.p.spin.angle), h->call.p.spin.steps);
    if (confirm_pressed(app)) modal_end(app, true);
    else if (cancel_pressed(app)) modal_end(app, false);
}

// The edge of the face under the mouse nearest to it on screen (Loop Cut hover).
static uint32_t hover_edge(App* app, float mx, float my) {
    HsState* h = app->hs;
    Mesh* m = app_edit_mesh(app);
    if (!m || !cache_mesh(h, m)) return UINT32_MAX;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    mat4 inv = inv_obj(app);
    vec3 lo = mat4_mul_point(inv, ro), ld = mat4_mul_dir(inv, rd);
    uint32_t f;
    if (mesh_bvh_ray(&h->bvh, lo, ld, &f, NULL) < 0.0f) return UINT32_MAX;
    uint32_t s = m->face_start[f], n = m->face_size[f], best_e = UINT32_MAX;
    float best = 1e30f;
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = world_of(app, m->co[m->loops[s + i]]), b = world_of(app, m->co[m->loops[s + (i + 1) % n]]);
        float ax, ay, bx, by;
        if (!view3d_project(&app->view, a, &ax, &ay) || !view3d_project(&app->view, b, &bx, &by)) continue;
        float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        float t = l2 > 0.0f ? clampf(((mx - ax) * dx + (my - ay) * dy) / l2, 0.0f, 1.0f) : 0.0f;
        float d = hypotf(mx - (ax + dx * t), my - (ay + dy * t));
        if (d < best) {
            best = d;
            best_e = h->topo.le[s + i];
        }
    }
    return best_e;
}

// The slide's direction on screen (Blender's edge slide: the side edges at the loop vertex nearest the mouse): moving
// the mouse by (slide_dx, slide_dy) gives factor +1, whatever way the loop's edges run. False without a slide there.
static bool slide_axis(App* app, const Mesh* m, float mx, float my) {
    HsState* h = app->hs;
    uint32_t best = UINT32_MAX;
    float bd = 1e30f;
    const uint8_t* touched = NULL;
    uint8_t* on = calloc(m->vert_count + 1, 1); // the vertices on a selected edge
    if (!on) return false;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]]) on[m->edges[e][0]] = on[m->edges[e][1]] = 1;
    touched = on;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float x, y;
        if (!touched[v] || !view3d_project(&app->view, world_of(app, m->co[v]), &x, &y)) continue;
        float d = (x - mx) * (x - mx) + (y - my) * (y - my);
        if (d < bd) bd = d, best = v;
    }
    free(on);
    vec3 f0, f1;
    bool h0, h1;
    if (best == UINT32_MAX || !mesh_edge_slide_sides(m, best, &f0, &h0, &f1, &h1)) return false;
    float vx, vy, ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
    if (!view3d_project(&app->view, world_of(app, m->co[best]), &vx, &vy)) return false;
    if (h0 && view3d_project(&app->view, world_of(app, f0), &ax, &ay)) ax -= vx, ay -= vy;
    else h0 = false;
    if (h1 && view3d_project(&app->view, world_of(app, f1), &bx, &by)) bx -= vx, by -= vy;
    else h1 = false;
    if (h0 && h1) { // across both sides: the mean of side 0 and the opposite of side 1
        h->slide_dx = (ax - bx) * 0.5f;
        h->slide_dy = (ay - by) * 0.5f;
    } else if (h0) {
        h->slide_dx = ax, h->slide_dy = ay;
    } else if (h1) {
        h->slide_dx = -bx, h->slide_dy = -by;
    } else {
        return false;
    }
    return h->slide_dx * h->slide_dx + h->slide_dy * h->slide_dy > 1e-6f;
}

static void loopcut_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    if (h->modal == HSM_LOOPCUT) focus_face(app, mx, my); // multi-object Edit Mode: the object under the mouse
    Mesh* m = app_edit_mesh(app);
    if (h->modal == HSM_LOOPCUT) {
        if (io->MouseWheel != 0.0f || key(ImGuiKey_KeypadAdd) || key(ImGuiKey_KeypadSubtract)) {
            int d = io->MouseWheel > 0.0f || key(ImGuiKey_KeypadAdd) ? 1 : -1;
            h->loopcut_cuts = h->loopcut_cuts + d < 1 ? 1 : (h->loopcut_cuts + d > 64 ? 64 : h->loopcut_cuts + d);
        }
        if (mx != h->last_mx || my != h->last_my || h->hover_edge == UINT32_MAX) {
            uint32_t e = hover_edge(app, mx, my);
            if (e != h->hover_edge) {
                h->hover_edge = e;
                if (e != UINT32_MAX) walk_ring(h, m, e);
                else h->ring_count = 0;
            }
            h->last_mx = mx;
            h->last_my = my;
        }
        snprintf(app->view.header, sizeof app->view.header, TR("Loop Cut: cortes %d (roda)  Clique: cortar e deslizar  Esc: sair"),
                 h->loopcut_cuts);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && h->hover_edge != UINT32_MAX && h->ring_count) {
            HsCall c;
            memset(&c, 0, sizeof c);
            c.op = HSOP_LOOPCUT;
            loopcut_params_default(&c.p.loopcut.lp);
            c.p.loopcut.lp.cuts = h->loopcut_cuts;
            c.p.loopcut.a = m->co[m->edges[h->hover_edge][0]];
            c.p.loopcut.b = m->co[m->edges[h->hover_edge][1]];
            // the slide's screen direction: along the hovered edge (from its first end toward the second)
            float ax, ay, bx, by;
            view3d_project(&app->view, world_of(app, c.p.loopcut.a), &ax, &ay);
            view3d_project(&app->view, world_of(app, c.p.loopcut.b), &bx, &by);
            h->call = c;
            h->region_on = region_begin(app, m, &h->call, &h->region);
            if (!h->region_on) {
                modal_end(app, false);
                return;
            }
            preview(app);
            // the slide follows the mouse: the new loop's sides on screen (along the hovered edge if it has none)
            if (!slide_axis(app, m, mx, my)) {
                h->slide_dx = (bx - ax) * 0.5f;
                h->slide_dy = (by - ay) * 0.5f;
            }
            h->start_mx = mx;
            h->start_my = my;
            h->ring_count = 0;
            h->modal = h->loopcut_cuts == 1 ? HSM_LOOPSLIDE : HSM_NONE;
            if (h->modal == HSM_NONE) {
                h->modal = HSM_LOOPSLIDE; // confirmed right away with several cuts (Blender doesn't slide them)
                modal_end(app, true);
            }
            return;
        }
        if (cancel_pressed(app)) modal_end(app, false);
        return;
    }
    // sliding the new loop
    if (mx != h->last_mx || my != h->last_my) {
        float l2 = h->slide_dx * h->slide_dx + h->slide_dy * h->slide_dy;
        float f = l2 > 1e-6f ? ((mx - h->start_mx) * h->slide_dx + (my - h->start_my) * h->slide_dy) / l2 : 0.0f;
        h->call.p.loopcut.lp.slide = clampf(f, -1.0f, 1.0f);
        h->last_mx = mx;
        h->last_my = my;
        preview(app);
    }
    if (key(ImGuiKey_E)) h->call.p.loopcut.lp.even = !h->call.p.loopcut.lp.even, preview(app);
    if (key(ImGuiKey_F)) h->call.p.loopcut.lp.flip = !h->call.p.loopcut.lp.flip, preview(app);
    snprintf(app->view.header, sizeof app->view.header, TR("Deslizar o loop: %.3f  Uniforme (E)  Inverter (F)  Clique: confirmar  "
                                                           "Botão direito: no meio"),
             h->call.p.loopcut.lp.slide);
    if (confirm_pressed(app)) {
        modal_end(app, true);
    } else if (cancel_pressed(app)) { // the cut stays, centered (Blender)
        h->call.p.loopcut.lp.slide = 0.0f;
        preview(app);
        modal_end(app, true);
    }
}

// The knife's snap under the mouse: a vertex of the face under it (12 px), its edge (8 px; Ctrl: the edge's middle),
// else the point on the face.
static bool knife_snap(App* app, float mx, float my, KnifePoint* out) {
    HsState* h = app->hs;
    Mesh* m = app_edit_mesh(app);
    if (!m || !cache_mesh(h, m)) return false;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    mat4 inv = inv_obj(app);
    vec3 lo = mat4_mul_point(inv, ro), ld = mat4_mul_dir(inv, rd);
    uint32_t f;
    vec3 hit;
    if (mesh_bvh_ray(&h->bvh, lo, ld, &f, &hit) < 0.0f) return false;
    float sc = app->ui_scale;
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = m->loops[s + i];
        float x, y;
        if (view3d_project(&app->view, world_of(app, m->co[v]), &x, &y) && hypotf(x - mx, y - my) < 12.0f * sc) {
            *out = (KnifePoint){ m->co[v], KNIFE_HIT_VERT, v };
            return true;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]];
        float ax, ay, bx, by;
        if (!view3d_project(&app->view, world_of(app, a), &ax, &ay) || !view3d_project(&app->view, world_of(app, b), &bx, &by))
            continue;
        float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        float t = l2 > 0.0f ? clampf(((mx - ax) * dx + (my - ay) * dy) / l2, 0.0f, 1.0f) : 0.0f;
        if (hypotf(mx - (ax + dx * t), my - (ay + dy * t)) < 8.0f * sc) {
            if (h->kmid) t = 0.5f;
            *out = (KnifePoint){ mo_lerp(a, b, t), KNIFE_HIT_EDGE, h->topo.le[s + i] };
            return true;
        }
    }
    *out = (KnifePoint){ hit, KNIFE_HIT_FACE, f };
    return true;
}

static void knife_modal(App* app, float mx, float my, ImGuiIO* io) {
    HsState* h = app->hs;
    if (h->kcount == 0) focus_face(app, mx, my); // multi-object Edit Mode: the object under the mouse
    Mesh* m = app_edit_mesh(app);
    h->kmid = io->KeyCtrl;
    if (key(ImGuiKey_Z)) h->kthrough = !h->kthrough;
    if (key(ImGuiKey_C)) h->kangle = !h->kangle;
    float px = mx, py = my;
    if (h->kangle && h->kcount > 0) { // the segment snaps to 45 degree steps on screen
        float lx, ly;
        if (view3d_project(&app->view, world_of(app, h->kpts[h->kcount - 1].co), &lx, &ly)) {
            float ang = atan2f(my - ly, mx - lx), len = hypotf(mx - lx, my - ly);
            ang = roundf(ang / (TL_PI / 4.0f)) * (TL_PI / 4.0f);
            px = lx + cosf(ang) * len;
            py = ly + sinf(ang) * len;
        }
    }
    h->khover_ok = knife_snap(app, px, py, &h->khover);
    snprintf(app->view.header, sizeof app->view.header,
             TR("Faca: clique adiciona pontos (Ctrl: meio da aresta)  Através (Z) %s  Ângulo (C) %s  Enter: cortar  Esc: cancelar"),
             h->kthrough ? TR("sim") : TR("não"), h->kangle ? TR("sim") : TR("não"));
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && h->khover_ok) {
        // clicking the first point again closes the cut
        if (h->kcount >= 3) {
            float fx, fy;
            if (view3d_project(&app->view, world_of(app, h->kpts[0].co), &fx, &fy) && hypotf(fx - mx, fy - my) < 10.0f * app->ui_scale) {
                h->call.p.knife.closed = true;
                goto confirm;
            }
        }
        if (h->kcount == h->kcap) {
            h->kcap = h->kcap ? h->kcap * 2 : 16;
            KnifePoint* np = realloc(h->kpts, sizeof *np * (size_t)h->kcap);
            if (!np) return;
            h->kpts = np;
        }
        h->kpts[h->kcount++] = h->khover;
        return;
    }
    if (input_action(app, KM_MODAL_CONFIRM) || key(ImGuiKey_KeypadEnter)) goto confirm;
    if (cancel_pressed(app)) modal_end(app, false);
    return;
confirm:
    if (h->kcount >= 2 && m) {
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_KNIFE;
        c.p.knife.pts = h->kpts;
        c.p.knife.count = h->kcount;
        c.p.knife.closed = h->call.p.knife.closed;
        c.p.knife.through = h->kthrough;
        vec3 vd = app->view.forward;
        mat4 inv = inv_obj(app);
        c.p.knife.view = v3_norm(mat4_mul_dir(inv, vd));
        h->modal = HSM_NONE;
        app->view.header[0] = '\0';
        app_hs_run(app, &c);
    } else {
        modal_end(app, false);
    }
    h->kcount = 0;
    h->call.p.knife.closed = false;
    h->modal = HSM_NONE;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void app_hs_simple(App* app, int op) {
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = op;
    switch (op) {
    case HSOP_BRIDGE: bridge_params_default(&c.p.bridge); break;
    case HSOP_DISSOLVE_LIMITED: c.p.limited.angle = TL_DEG2RAD(5.0f); break;
    case HSOP_TRIS_TO_QUADS: c.p.tq.face = c.p.tq.shape = TL_DEG2RAD(40.0f); break;
    case HSOP_SUBDIVIDE: c.p.subdiv.cuts = 1; break;
    case HSOP_RING_CONNECT: c.p.ring.cuts = 1; break;
    case HSOP_SPIN: {
        c.p.spin.steps = 12;
        c.p.spin.angle = TL_DEG2RAD(90.0f);
        mat4 inv = inv_obj(app);
        c.p.spin.center = mat4_mul_point(inv, app->scene.cursor);
        c.p.spin.axis = v3_norm(mat4_mul_dir(inv, v3_scale(app->view.forward, -1.0f)));
        break;
    }
    case HSOP_LT_CIRCLE: c.p.lt.influence = 1.0f, c.p.lt.regular = true, c.p.lt.flatten = true; break;
    case HSOP_LT_RELAX: c.p.lt.iterations = 1, c.p.lt.regular = true; break;
    case HSOP_LT_SPACE:
    case HSOP_LT_FLATTEN: c.p.lt.influence = 1.0f; break;
    case HSOP_EDGE_FLOW: c.p.flow.tension = 180.0f, c.p.flow.iterations = 1; break;
    case HSOP_EXTRUDE_NORMALS:
    case HSOP_EXTRUDE_INDIV: c.p.shrink.even = true; break;
    case HSOP_CREASE:
    case HSOP_BWEIGHT: c.p.edge.value = 1.0f; break;
    default: break;
    }
    uint32_t r = app_hs_run(app, &c);
    // the extrusions move along the normals right after, as Blender's Alt+E (the panel changes the offset too)
    if (r && (op == HSOP_EXTRUDE_NORMALS || op == HSOP_EXTRUDE_INDIV)) app_hs_modal_begin(app, HSM_SHRINK);
}

// Recalculate Outside (Shift+N) or Inside (Shift+Ctrl+N): the selected faces wound alike, each connected part facing out
// (or in) by its signed volume; the panel switches it after.
void app_hs_recalc_normals(App* app, bool inside) {
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_NORMALS;
    c.p.normals.inside = inside;
    app_hs_run(app, &c);
}

// Rip (V): the faces on the mouse's side get new vertices, then they move with the mouse (Blender's rip + grab).
void app_hs_rip(App* app, float mx, float my) {
    Mesh* m = app_edit_mesh(app);
    vec3 med;
    if (!m || !app_edit_median(app, &med)) return;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    mat4 inv = inv_obj(app);
    vec3 lo = mat4_mul_point(inv, ro), ld = v3_norm(mat4_mul_dir(inv, rd));
    // the mouse on the plane through the selection facing the view
    float t = v3_dot(v3_sub(med, lo), ld);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_RIP;
    c.p.rip.side = v3_add(lo, v3_scale(ld, t));
    c.p.rip.view = ld;
    if (app_hs_run(app, &c)) app_transform_begin(app, MODAL_GRAB, N_("Rasgar (Rip)"));
}

// Vertex Slide: of the vertex's neighbors (h->vslide_nb, mesh space), the one whose edge on screen points nearest the
// direction (dx, dy) from the vertex (vslide_sx, vslide_sy), leaving out edges a few pixels long (one seen end on, along
// the view, slides nowhere on screen) unless every edge is; -1 without neighbors. Its screen position in (*wx, *wy).
static int vslide_pick(App* app, const HsState* h, float dx, float dy, float* wx, float* wy) {
    int best = -1;
    float bd = -3.0f, sx = h->vslide_sx, sy = h->vslide_sy;
    for (int k = 0; k < h->vslide_nn; k++) {
        float px, py;
        view3d_project(&app->view, world_of(app, h->vslide_nb[k]), &px, &py);
        float ex = px - sx, ey = py - sy, el = hypotf(ex, ey);
        float d = (ex * dx + ey * dy) / (el * hypotf(dx, dy) + 1e-6f);
        if (el < 4.0f * app->ui_scale) d -= 2.0f; // end on: only when nothing else
        if (d > bd) {
            bd = d;
            best = k;
            *wx = px, *wy = py;
        }
    }
    return best;
}

// Edge Slide (with one vertex selected: Vertex Slide toward the edge whose direction on screen is nearest the mouse's;
// vertex: always that). False when the selection has nothing to slide.
bool app_hs_slide_begin(App* app, float mx, float my, bool vertex) {
    HsState* h = app_hs(app);
    Mesh* m = app_edit_mesh(app);
    if (!h || !m || h->modal != HSM_NONE) return false;
    uint32_t nsel = mesh_selected_vert_count(m);
    if (vertex && nsel != 1) {
        app_set_status(app, "%s", TR("Selecione um vértice"));
        return false;
    }
    if (nsel == 1) {
        uint32_t v = 0;
        while (v < m->vert_count && !m->vsel[v]) v++;
        // the neighbor whose direction on screen is nearest the mouse's from the vertex
        float vx, vy, wx = 0.0f, wy = 0.0f;
        view3d_project(&app->view, world_of(app, m->co[v]), &vx, &vy);
        h->vslide_sx = vx, h->vslide_sy = vy;
        h->vslide_nn = 0;
        for (uint32_t e = 0; e < m->edge_count && h->vslide_nn < 32; e++) {
            uint32_t w = m->edges[e][0] == v ? m->edges[e][1] : (m->edges[e][1] == v ? m->edges[e][0] : UINT32_MAX);
            if (w != UINT32_MAX) h->vslide_nb[h->vslide_nn++] = m->co[w];
        }
        int best = vslide_pick(app, h, mx - vx, my - vy, &wx, &wy);
        if (best >= 0) {
            vec3 target = h->vslide_nb[best];
            memset(&h->call, 0, sizeof h->call);
            h->call.op = HSOP_VERT_SLIDE;
            h->call.p.vslide.target = target;
            // reuse the edge slide's value loop: the factor follows the mouse along the edge on screen
            app_hs_modal_begin(app, HSM_EDGE_SLIDE);
            if (h->modal == HSM_EDGE_SLIDE) {
                h->call.op = HSOP_VERT_SLIDE;
                xregion_end(app, false); // the other objects keep their selection: Vertex Slide is one vertex
                h->call.p.vslide.target = target;
                h->call.p.vslide.factor = 0.0f;
                h->slide_dx = wx - vx;
                h->slide_dy = wy - vy;
            }
        }
    } else if (mesh_selected_edge_count(m)) {
        app_hs_modal_begin(app, HSM_EDGE_SLIDE);
        if (h->modal == HSM_EDGE_SLIDE && !slide_axis(app, m, mx, my)) { // the sides at the vertex nearest the mouse
            h->slide_dx = 100.0f * app->ui_scale;
            h->slide_dy = 0.0f;
        }
    }
    return h->modal == HSM_EDGE_SLIDE;
}

bool app_hs_input(App* app, float mx, float my, bool hover, bool keys_ok) {
    HsState* h = app_hs(app);
    ImGuiIO* io = igGetIO_Nil();
    if (!h) return false;
    if (h->modal != HSM_NONE) {
        if (!app_edit_mesh(app)) {
            h->modal = HSM_NONE;
            h->region_on = false;
            return false;
        }
        int running = h->modal;
        if (typing(h, io)) h->last_mx = mx, h->last_my = my; // a typed value: the mouse waits
        switch (h->modal) {
        case HSM_BEVEL: bevel_modal(app, mx, my, io); break;
        case HSM_INSET: inset_modal(app, mx, my, io); break;
        case HSM_LOOPCUT:
        case HSM_LOOPSLIDE: loopcut_modal(app, mx, my, io); break;
        case HSM_KNIFE: knife_modal(app, mx, my, io); break;
        case HSM_VXF:
        case HSM_OFFSET_LOOP: vxf_modal(app, mx, my, io); break;
        case HSM_SPIN: spin_modal(app, mx, my, io); break;
        case HSM_EXT: app_mrcut_modal(app, mx, my); break;
        case HSM_REBEVEL: rebevel_modal(app, mx, my, io); break;
        case HSM_PRESS_PULL: press_pull_modal(app, mx, my, io); break;
        default: value_modal(app, mx, my, io); break;
        }
        if (h->modal == running && h->num.active) typed_apply(app, h);
        return true;
    }
    Mesh* m = app_edit_mesh(app);
    // G G with edges selected: Edge Slide (with one vertex: Vertex Slide toward the edge nearest the mouse)
    if (m && app->view.modal == MODAL_GRAB && app->view.manip.part < 0 && input_action(app, KM_GRAB)) {
        app_transform_end(app, false);
        app_hs_slide_begin(app, mx, my, false);
        return true;
    }
    if (hover && app->view.modal == MODAL_NONE && app_mtool_click_input(app, mx, my)) return true; // MR-D
    if (!keys_ok || !hover || app->view.modal != MODAL_NONE) return false;
    if (m && input_action(app, KM_MESH_PROPORTIONAL)) {
        app_mtool_toggle_falloff(app);
        return true;
    }
    if (m && input_action(app, KM_MESH_PRESS_PULL)) {
        app_hs_press_pull(app, false);
        return true;
    }
    if (m && input_action(app, KM_MESH_UNBEVEL)) {
        app_hs_unbevel(app);
        return true;
    }
    if (m && input_action(app, KM_MESH_REBEVEL)) {
        app_hs_rebevel_begin(app, false);
        return true;
    }
    if (input_action(app, KM_SNAP_TOGGLE)) {
        app->scene.snap.on = !app->scene.snap.on;
        app_set_status(app, "%s", app->scene.snap.on ? TR("Snapping ligado") : TR("Snapping desligado"));
        return true;
    }
    if (!m) return false;
    if (input_action(app, KM_MESH_BEVEL)) {
        app_hs(app)->bevel.vertices = false;
        app_hs_modal_begin(app, HSM_BEVEL);
        return true;
    }
    if (input_action(app, KM_MESH_BEVEL_VERTS)) {
        HsState* hh = app_hs(app);
        hh->bevel.vertices = true;
        app_hs_modal_begin(app, HSM_BEVEL);
        hh->bevel.vertices = false;
        return true;
    }
    if (input_action(app, KM_MESH_INSET)) {
        app_hs_modal_begin(app, HSM_INSET);
        return true;
    }
    if (input_action(app, KM_MESH_LOOPCUT)) {
        app_hs_modal_begin(app, HSM_LOOPCUT);
        return true;
    }
    if (input_action(app, KM_MESH_KNIFE)) {
        app_hs_modal_begin(app, HSM_KNIFE);
        return true;
    }
    if (input_action(app, KM_MESH_SHRINK_FATTEN)) {
        app_hs_modal_begin(app, HSM_SHRINK);
        return true;
    }
    if (input_action(app, KM_MESH_CREASE)) {
        app_hs_modal_begin(app, HSM_CREASE);
        return true;
    }
    if (input_action(app, KM_MESH_BWEIGHT)) {
        app_hs_modal_begin(app, HSM_BWEIGHT);
        return true;
    }
    if (input_action(app, KM_MESH_RIP)) {
        app_hs_rip(app, mx, my);
        return true;
    }
    if (input_action(app, KM_MESH_RIP_EDGE)) {
        app_mtool_rip_edge(app, mx, my, false);
        return true;
    }
    if (input_action(app, KM_MESH_FILL)) app_hs_simple(app, HSOP_FILL);
    if (input_action(app, KM_MESH_CONNECT)) app_hs_simple(app, HSOP_CONNECT);
    if (input_action(app, KM_MESH_SPLIT)) app_hs_simple(app, HSOP_SPLIT);
    if (input_action(app, KM_MESH_TRIANGULATE)) app_hs_simple(app, HSOP_TRIANGULATE);
    if (input_action(app, KM_MESH_TRIS_TO_QUADS)) app_hs_simple(app, HSOP_TRIS_TO_QUADS);
    if (input_action(app, KM_MESH_NORMALS)) app_hs_recalc_normals(app, false);
    if (input_action(app, KM_MESH_NORMALS_INSIDE)) app_hs_recalc_normals(app, true);
    if (input_action(app, KM_MESH_DISSOLVE)) {
        app_hs_simple(app, app->select_mode == SELECT_VERTEX ? HSOP_DISSOLVE_VERTS
                           : app->select_mode == SELECT_EDGE ? HSOP_DISSOLVE_EDGES
                                                             : HSOP_DISSOLVE_FACES);
        return true;
    }
    if (input_action(app, KM_MESH_SELECT_MORE)) EDIT_EACH(app, true) {
            mesh_select_grow(app_edit_mesh(app), true);
            mesh_hide_deselect(app_edit_mesh(app));
        }
    if (input_action(app, KM_MESH_SELECT_LESS)) EDIT_EACH(app, true) mesh_select_shrink(app_edit_mesh(app), true);
    if (input_action(app, KM_MESH_REDO_PANEL)) h->redo_open = !h->redo_open;
    return false;
}

// ---------------------------------------------------------------------------
// Separate
// ---------------------------------------------------------------------------

void app_hs_separate(App* app, int mode) {
    EDIT_EACH_RETURN(app, true, app_hs_separate(app, mode));
    Mesh* m = app_edit_mesh(app);
    Object* src = app_mode_object(app);
    if (!m || !src) return;
    Scene* s = &app->scene;
    int made = object_separate(s, app->edit_object, mode, NULL, 0); // object_ops.h (the MCP's object_op uses it too)
    if (made == 0) {
        app_set_status(app, "%s", TR("Nada a separar"));
        return;
    }
    if (made > 0) {
        undo_push(app, N_("Separar"));
        app_set_status(app, TR("%d objeto(s) novo(s)"), made);
    }
}

// ---------------------------------------------------------------------------
// Snapping during transforms
// ---------------------------------------------------------------------------

bool app_hs_snap_increment(App* app, bool ctrl) {
    const SnapSettings* s = &app->scene.snap;
    bool on = s->on != ctrl;
    if (!on) return false;
    // Increment: the transform's own steps; with element snapping on, the elements decide
    return (s->elements & SNAP_INCREMENT) && !(s->elements & ~SNAP_INCREMENT) ? true : (!s->on && ctrl);
}

static const MeshBvh* object_bvh(HsState* h, Scene* s, int i) {
    if (i >= h->obj_bvh_cap) {
        int cap = s->object_count + 8;
        MeshBvh* nb = realloc(h->obj_bvh, sizeof *nb * (size_t)cap);
        uint32_t* nr = realloc(h->obj_bvh_rev, sizeof *nr * (size_t)cap);
        if (!nb || !nr) {
            if (nb) h->obj_bvh = nb;
            if (nr) h->obj_bvh_rev = nr;
            return NULL;
        }
        memset(nb + h->obj_bvh_cap, 0, sizeof *nb * (size_t)(cap - h->obj_bvh_cap));
        memset(nr + h->obj_bvh_cap, 0, sizeof *nr * (size_t)(cap - h->obj_bvh_cap));
        h->obj_bvh = nb;
        h->obj_bvh_rev = nr;
        h->obj_bvh_cap = cap;
    }
    const Mesh* m = object_eval_mesh(s, &s->objects[i]);
    if (!m) return NULL;
    if (h->obj_bvh[i].mesh != m || h->obj_bvh_rev[i] != m->revision + 1) {
        mesh_bvh_build(&h->obj_bvh[i], m);
        h->obj_bvh_rev[i] = m->revision + 1;
    }
    return &h->obj_bvh[i];
}

void app_hs_transform_end(App* app) {
    HsState* h = app->hs;
    if (!h) return;
    if (h->grid_on) snap_grid_free(&h->grid);
    h->grid_on = false;
    h->snap_shown = false;
}

void app_hs_snap_transform(App* app, float mx, float my, bool ctrl) {
    HsState* h = app_hs(app);
    View3D* v = &app->view;
    SnapSettings* s = &app->scene.snap;
    if (!h) return;
    h->snap_shown = false;
    bool on = s->on != ctrl;
    uint8_t el = s->elements & ~SNAP_INCREMENT;
    if (!on || !el || v->modal != MODAL_GRAB) return;
    Scene* sc = &app->scene;
    Mesh* em = app_edit_mesh(app);
    if (!h->grid_on) { // the targets: built once per transform
        SnapSource src[16];
        int n = 0;
        if (em) {
            free(h->skip);
            h->skip = malloc(sizeof *h->skip * (em->vert_count + 1));
            if (h->skip) memcpy(h->skip, em->vsel, sizeof *h->skip * em->vert_count);
            cache_mesh(h, em);
            src[n++] = (SnapSource){ em, object_matrix(app_mode_object(app)), h->skip, NULL };
        }
        for (int i = 0; i < sc->object_count && n < 16; i++) {
            Object* o = &sc->objects[i];
            if (!o->visible || o->type != OBJ_MESH || o->mesh < 0 || i == app->edit_object) continue;
            if (!em && o->selected) continue; // the moving objects
            const Mesh* m = object_eval_mesh(sc, o);
            if (!m) continue;
            src[n++] = (SnapSource){ m, object_matrix(o), NULL, (el & SNAP_FACE) ? object_bvh(h, sc, i) : NULL };
        }
        h->grid_on = snap_grid_build(&h->grid, v, src, n, el);
        if (!h->grid_on) return;
    }
    vec3 from = v->pivot;
    SnapHit hit = snap_find(&h->grid, v, mx, my, 12.0f * app->ui_scale, el, &from);
    if (!hit.found) return;
    h->snap_hit = hit;
    h->snap_shown = true;
    // the point of the selection that goes to the target (Snap Base): Closest = the original vertex / origin nearest
    vec3 base = v->pivot;
    if (s->target == SNAP_CLOSEST) {
        float best = 1e30f;
        if (em) {
            mat4 obj = object_matrix(app_mode_object(app));
            for (uint32_t i = 0; i < em->vert_count; i++) {
                if (!h->skip || !h->skip[i]) continue;
                // the vertex where it started: its current place minus the current move
                vec3 w = v3_sub(mat4_mul_point(obj, em->co[i]), v->xf_delta);
                float d = mo_dist(w, hit.co);
                if (d < best) {
                    best = d;
                    base = w;
                }
            }
        } else if (app->mode != MODE_EDIT_GPENCIL) { // Grease Pencil strokes snap by their pivot
            for (int i = 0; i < sc->object_count; i++) {
                if (!sc->objects[i].selected) continue;
                vec3 w = v3_sub(object_world_pos(&sc->objects[i]), v->xf_delta);
                float d = mo_dist(w, hit.co);
                if (d < best) {
                    best = d;
                    base = w;
                }
            }
        }
    } else if (s->target == SNAP_ACTIVE && !em && app->mode != MODE_EDIT_GPENCIL && sc->active >= 0 && sc->active < sc->object_count) {
        base = v3_sub(object_world_pos(&sc->objects[sc->active]), v->xf_delta);
    }
    vec3 delta = v3_sub(hit.co, base);
    // an axis constraint keeps only that component
    if (v->axis >= 0 && v->axis < 3) {
        vec3 ax = v->orient[v->axis];
        delta = v3_scale(ax, v3_dot(delta, ax));
    } else if (v->plane >= 0 && v->plane < 3) {
        vec3 ax = v->orient[v->plane];
        delta = v3_sub(delta, v3_scale(ax, v3_dot(delta, ax)));
    }
    v->xf_delta = delta;
    v->xf_coord = v3(v3_dot(delta, v->orient[0]), v3_dot(delta, v->orient[1]), v3_dot(delta, v->orient[2]));
}

void app_hs_snap_align(App* app) {
    HsState* h = app->hs;
    if (!h || !h->snap_shown || !app->scene.snap.align_rot || h->snap_hit.kind != SNAP_FACE || app->mode != MODE_OBJECT) return;
    Scene* s = &app->scene;
    float q[4];
    quat_between(v3(0, 0, 1), h->snap_hit.normal, q);
    vec3 e = mat4_to_euler_xyz(mat4_from_quat(q));
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected) s->objects[i].rot = e;
    scene_update_world(s);
}

// ---------------------------------------------------------------------------
// MR-D: Press Pull, Unbevel, Chamfer <-> Fillet, Rebevel
// ---------------------------------------------------------------------------

int app_hs_press_pull_kind(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return PP_NONE;
    switch (app->select_mode) {
    case SELECT_FACE: {
        uint8_t* fm = mesh_selected_faces_mask(m);
        bool any = false;
        for (uint32_t f = 0; fm && f < m->face_count && !any; f++) any = fm[f] != 0;
        free(fm);
        return any ? PP_FACES : PP_NONE;
    }
    case SELECT_EDGE: return mesh_selected_edge_count(m) ? PP_EDGES : PP_NONE;
    default:
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) return PP_VERTS;
        return PP_NONE;
    }
}

const char* app_hs_press_pull_label(int kind) {
    switch (kind) {
    case PP_FACES: return N_("Faces: extrudar pela normal");
    case PP_EDGES: return N_("Arestas: filete (bevel)");
    case PP_VERTS: return N_("Vértices: chanfro de vértice");
    default: return N_("Selecione faces, arestas ou vértices");
    }
}

bool app_hs_press_pull(App* app, bool release_confirm) {
    HsState* h = app_hs(app);
    int kind = app_hs_press_pull_kind(app);
    if (!h || kind == PP_NONE) {
        app_set_status(app, "%s", TR(app_hs_press_pull_label(PP_NONE)));
        return false;
    }
    if (kind == PP_FACES) {
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_EXTRUDE_NORMALS;
        c.p.shrink.even = true;
        s_pending = c;
        app_hs_modal_begin(app, HSM_PRESS_PULL);
        if (h->modal != HSM_PRESS_PULL) return false;
        // the faces' normal on screen: the mouse moves along it
        XformCtx xc = app_xform_ctx(app);
        vec3 nax[3];
        xform_axes(&xc, ORIENT_NORMAL, nax);
        float cx, cy, nx, ny;
        h->pp_dx = 0.0f, h->pp_dy = -1.0f, h->pp_px = 1.0f / fmaxf(h->unit_px, 1e-9f);
        float step = 100.0f * h->unit_px; // about 100 pixels of the view
        if (view3d_project(&app->view, h->center, &cx, &cy) &&
            view3d_project(&app->view, v3_add(h->center, v3_scale(v3_norm(nax[2]), step)), &nx, &ny)) {
            float len = hypotf(nx - cx, ny - cy);
            if (len > 8.0f) {
                h->pp_dx = (nx - cx) / len;
                h->pp_dy = (ny - cy) / len;
                h->pp_px = len / step;
            }
        }
    } else {
        BevelParams keep = h->bevel;
        h->bevel.vertices = kind == PP_VERTS;
        if (kind == PP_EDGES && h->bevel.segments < 2) { // a fillet (Plasticity / Fusion), a round profile
            h->bevel.segments = 3;
            h->bevel.profile = 0.5f;
        }
        app_hs_modal_begin(app, HSM_BEVEL);
        h->bevel = keep;
        if (h->modal != HSM_BEVEL) return false;
    }
    h->release_confirm = release_confirm;
    app_set_status(app, "%s: %s", TR("Press Pull"), TR(app_hs_press_pull_label(kind)));
    return true;
}

void app_hs_unbevel(App* app) {
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_UNBEVEL;
    if (!app_hs_run(app, &c)) app_set_status(app, "%s", TR("Selecione as faces de um chanfro ou bevel (as faixas e os cantos)"));
}

void app_hs_chamfer_fillet(App* app) {
    HsState* h = app_hs(app);
    Mesh* m = app_edit_mesh(app);
    float w;
    int seg;
    if (!h || !m || !mesh_bevel_measure(m, &w, &seg)) {
        app_set_status(app, "%s", TR("Selecione as faces de um chanfro ou bevel (as faixas e os cantos)"));
        return;
    }
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_REBEVEL;
    c.p.bevel = h->bevel;
    c.p.bevel.vertices = false;
    c.p.bevel.offset_type = BEVEL_WIDTH;
    c.p.bevel.offset = w;
    if (seg <= 1) { // chamfer -> fillet
        c.p.bevel.segments = h->bevel.segments > 1 ? h->bevel.segments : 3;
        c.p.bevel.profile = 0.5f;
        c.p.bevel.flat = 0.0f;
    } else { // fillet -> chamfer
        c.p.bevel.segments = 1;
    }
    if (app_hs_run(app, &c))
        app_set_status(app, TR("%s: %d segmento(s), largura %.4f m"), seg <= 1 ? TR("Chanfro em filete") : TR("Filete em chanfro"),
                       c.p.bevel.segments, w);
}

bool app_hs_rebevel_begin(App* app, bool release_confirm) {
    HsState* h = app_hs(app);
    Mesh* m = app_edit_mesh(app);
    float w;
    int seg;
    if (!h || !m || !mesh_bevel_measure(m, &w, &seg)) {
        app_set_status(app, "%s", TR("Selecione as faces de um chanfro ou bevel (as faixas e os cantos)"));
        return false;
    }
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_REBEVEL;
    c.p.bevel = h->bevel;
    c.p.bevel.vertices = false;
    c.p.bevel.offset_type = BEVEL_WIDTH;
    c.p.bevel.offset = w;
    c.p.bevel.segments = seg;
    h->rebevel_w0 = w;
    h->rebevel_seg0 = seg;
    s_pending = c;
    app_hs_modal_begin(app, HSM_REBEVEL);
    if (h->modal != HSM_REBEVEL) return false;
    h->release_confirm = release_confirm;
    return true;
}
