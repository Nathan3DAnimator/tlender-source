// The Edit Mode operators of app_hs.h run on a mesh (hs_exec) and their names (hs_op_label), without the app: the
// app's operators (app_hs.c) and the construction history's replay (history.c, plan item MI29) call the same code.
// Moved out of app_hs.c unchanged.
#include "app_hs.h"

#include <math.h>
#include <stdlib.h>

#include "i18n.h"
#include "mesh_ops_util.h"

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

const char* hs_op_label(int op) {
    static const char* const labels[HSOP_COUNT] = {
        "", N_("Bevel"), N_("Inset"), N_("Loop Cut e deslizar"), N_("Conectar anel"), N_("Bridge de loops de arestas"),
        N_("Preencher"), N_("Preenchimento em grade"), N_("Dissolver vértices"), N_("Dissolver arestas"),
        N_("Dissolver faces"), N_("Dissolver limitado"), N_("Conectar caminho de vértices"), N_("Separar faces (Split)"),
        N_("Duplicar"), N_("Extrudar ao longo das normais"), N_("Extrudar faces individuais"), N_("Encolher / inflar"),
        N_("Girar (Spin)"), N_("Furar faces (Poke)"), N_("Triangular faces"), N_("Triângulos em quads"), N_("Subdividir"),
        N_("Crease das arestas"), N_("Peso de bevel das arestas"), N_("LoopTools: círculo"), N_("LoopTools: relaxar"),
        N_("LoopTools: espaçar"), N_("LoopTools: achatar"), N_("Fluxo das arestas"), N_("Deslizar arestas"),
        N_("Deslizar vértice"), N_("Faca"), N_("Bisseção"), N_("Recalcular normais"), N_("Inverter normais"), N_("Rasgar (Rip)"),
        N_("Corte de loop deslocado"), N_("Suavizar vértices"), N_("Aleatorizar"), N_("Empurrar / puxar"), N_("Para esfera"),
        N_("Cisalhar"), N_("Multi-Cut"), N_("Inserir loop de arestas"), N_("Fechar furo"), N_("Costurar bordas"),
        N_("Connect"), N_("Smart Extrude"),
        N_("Desfazer bevel (Unchamfer)"), N_("Refazer bevel (chanfro / filete / largura)"),
    };
    return op > 0 && op < HSOP_COUNT ? labels[op] : "";
}

// The edge of m between the vertices at positions a and b (the region's own numbering), UINT32_MAX.
static uint32_t edge_at(const Mesh* m, vec3 a, vec3 b) {
    for (uint32_t e = 0; e < m->edge_count; e++) {
        vec3 p = m->co[m->edges[e][0]], q = m->co[m->edges[e][1]];
        if ((mo_dist(p, a) < 1e-6f && mo_dist(q, b) < 1e-6f) || (mo_dist(p, b) < 1e-6f && mo_dist(q, a) < 1e-6f)) return e;
    }
    return UINT32_MAX;
}

// Knife / Multi-Cut points with the whole mesh's indices found again in m by position (malloc'd).
static KnifePoint* knife_points_in(const Mesh* m, const KnifePoint* src, int count, vec3 view) {
    KnifePoint* pts = malloc(sizeof *pts * (size_t)(count + 1));
    if (!pts) return NULL;
    for (int i = 0; i < count; i++) {
        pts[i] = src[i];
        vec3 q = pts[i].co;
        if (pts[i].kind == KNIFE_HIT_VERT) {
            pts[i].index = UINT32_MAX;
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (mo_dist(m->co[v], q) < 1e-5f) pts[i].index = v;
        } else if (pts[i].kind == KNIFE_HIT_EDGE) {
            pts[i].index = UINT32_MAX;
            float best = 1e-4f;
            for (uint32_t e = 0; e < m->edge_count; e++) {
                vec3 pr;
                float t = mo_closest_to_line(q, m->co[m->edges[e][0]], m->co[m->edges[e][1]], &pr);
                float d = mo_dist(pr, q);
                if (t >= -1e-4f && t <= 1.0001f && d < best) {
                    best = d;
                    pts[i].index = e;
                }
            }
        } else {
            pts[i].index = UINT32_MAX;
            vec3 ro = v3_sub(q, v3_scale(view, 1.0f)), rd = view;
            uint32_t f = UINT32_MAX;
            if (mesh_ray_hit(m, ro, rd, &f) >= 0.0f) pts[i].index = f;
        }
    }
    return pts;
}

uint32_t hs_exec(Mesh* m, const void* cp) {
    const HsCall* c = cp;
    switch (c->op) {
    case HSOP_BEVEL: return mesh_bevel(m, &c->p.bevel);
    case HSOP_INSET: return mesh_inset(m, &c->p.inset);
    case HSOP_LOOPCUT: {
        LoopCutParams lp = c->p.loopcut.lp;
        lp.edge = edge_at(m, c->p.loopcut.a, c->p.loopcut.b);
        return lp.edge == UINT32_MAX ? 0 : mesh_loopcut(m, &lp);
    }
    case HSOP_RING_CONNECT: return mesh_ring_connect(m, c->p.ring.cuts);
    case HSOP_BRIDGE: return mesh_bridge_loops(m, &c->p.bridge);
    case HSOP_FILL: return mesh_fill(m);
    case HSOP_GRID_FILL: return mesh_grid_fill(m, &c->p.grid);
    case HSOP_DISSOLVE_VERTS: return mesh_dissolve_verts(m, false);
    case HSOP_DISSOLVE_EDGES: return mesh_dissolve_edges(m, c->p.dissolve.use_verts);
    case HSOP_DISSOLVE_FACES: return mesh_dissolve_faces(m, c->p.dissolve.use_verts);
    case HSOP_DISSOLVE_LIMITED: return mesh_dissolve_limited(m, c->p.limited.angle, c->p.limited.boundaries);
    case HSOP_CONNECT: return mesh_connect_vert_path(m, NULL, 0);
    case HSOP_SPLIT: return mesh_split(m);
    case HSOP_DUPLICATE: return mesh_duplicate(m);
    case HSOP_EXTRUDE_NORMALS: return mesh_extrude_along_normals(m, c->p.shrink.value, c->p.shrink.even);
    case HSOP_EXTRUDE_INDIV: return mesh_extrude_individual(m, c->p.shrink.value);
    case HSOP_SHRINK_FATTEN: return mesh_shrink_fatten(m, c->p.shrink.value, c->p.shrink.even);
    case HSOP_SPIN: return mesh_spin(m, &c->p.spin);
    case HSOP_POKE: return mesh_poke(m, c->p.poke.offset);
    case HSOP_TRIANGULATE: return mesh_triangulate(m);
    case HSOP_TRIS_TO_QUADS: return mesh_tris_to_quads(m, c->p.tq.face, c->p.tq.shape);
    case HSOP_SUBDIVIDE: return mesh_subdivide(m, c->p.subdiv.cuts, c->p.subdiv.smooth);
    case HSOP_CREASE: return mesh_edge_crease_set(m, c->p.edge.value, c->p.edge.relative);
    case HSOP_BWEIGHT: return mesh_edge_bweight_set(m, c->p.edge.value, c->p.edge.relative);
    case HSOP_LT_CIRCLE: return mesh_looptools_circle(m, c->p.lt.influence, c->p.lt.regular, c->p.lt.radius, c->p.lt.flatten);
    case HSOP_LT_RELAX: return mesh_looptools_relax(m, c->p.lt.iterations, c->p.lt.regular);
    case HSOP_LT_SPACE: return mesh_looptools_space(m, c->p.lt.influence);
    case HSOP_LT_FLATTEN: return mesh_looptools_flatten(m, c->p.lt.influence);
    case HSOP_EDGE_FLOW: return mesh_set_edge_flow(m, c->p.flow.tension, c->p.flow.iterations);
    case HSOP_EDGE_SLIDE: return mesh_edge_slide(m, &c->p.slide);
    case HSOP_VERT_SLIDE: { // the selected vertex's neighbor nearest the target (indices differ in a region cut out)
        uint32_t s = UINT32_MAX, t = UINT32_MAX;
        for (uint32_t v = 0; v < m->vert_count && s == UINT32_MAX; v++)
            if (m->vsel[v]) s = v;
        float best = 1e30f;
        for (uint32_t e = 0; s != UINT32_MAX && e < m->edge_count; e++) {
            uint32_t w = m->edges[e][0] == s ? m->edges[e][1] : (m->edges[e][1] == s ? m->edges[e][0] : UINT32_MAX);
            float d = w == UINT32_MAX ? 1e30f : mo_dist(m->co[w], c->p.vslide.target);
            if (d < best) best = d, t = w;
        }
        return t == UINT32_MAX || best > 1e-3f ? 0 : mesh_vertex_slide(m, t, c->p.vslide.factor);
    }
    case HSOP_KNIFE: {
        // the points' indices are of the whole mesh: in the region they are found again by position
        KnifePoint* pts = knife_points_in(m, c->p.knife.pts, c->p.knife.count, c->p.knife.view);
        if (!pts) return 0;
        uint32_t r = mesh_knife_cut(m, pts, c->p.knife.count, c->p.knife.closed, c->p.knife.view, c->p.knife.through);
        free(pts);
        return r;
    }
    case HSOP_BISECT: return mesh_bisect(m, &c->p.bisect);
    case HSOP_NORMALS: return mesh_normals_make_consistent(m, c->p.normals.inside);
    case HSOP_FLIP: return mesh_flip_normals(m);
    case HSOP_RIP: return mesh_rip(m, c->p.rip.side, c->p.rip.view);
    case HSOP_OFFSET_LOOP: return mesh_offset_edge_loops(m, c->p.offset.factor, c->p.offset.cap);
    case HSOP_SMOOTH:
    case HSOP_RANDOMIZE:
    case HSOP_PUSH_PULL:
    case HSOP_TO_SPHERE:
    case HSOP_SHEAR: return mesh_vert_xform(m, &c->p.vxf);
    case HSOP_MULTICUT: {
        KnifePoint* pts = knife_points_in(m, c->p.multicut.pts, c->p.multicut.count, c->p.multicut.view);
        if (!pts) return 0;
        uint32_t r = mesh_multicut(m, pts, c->p.multicut.count, c->p.multicut.view);
        free(pts);
        return r;
    }
    case HSOP_INSERT_LOOP: {
        uint32_t e = edge_at(m, c->p.iloop.a, c->p.iloop.b);
        if (e == UINT32_MAX) return 0;
        uint32_t from = mo_dist(m->co[m->edges[e][0]], c->p.iloop.a) < 1e-6f ? m->edges[e][0] : m->edges[e][1];
        return mesh_insert_loop(m, e, from, c->p.iloop.t);
    }
    case HSOP_CLOSE_HOLE: {
        uint32_t e = edge_at(m, c->p.hole.a, c->p.hole.b);
        return e == UINT32_MAX ? 0 : mesh_close_hole(m, e, c->p.hole.fill);
    }
    case HSOP_STITCH: {
        uint32_t ea = edge_at(m, c->p.stitch.a0, c->p.stitch.a1), eb = edge_at(m, c->p.stitch.b0, c->p.stitch.b1);
        return ea == UINT32_MAX || eb == UINT32_MAX ? 0 : mesh_stitch(m, ea, eb, c->p.stitch.mode);
    }
    case HSOP_MT_CONNECT: {
        ConnectParams cp = c->p.connect.cp;
        cp.active_edge = c->p.connect.has_active ? edge_at(m, c->p.connect.a, c->p.connect.b) : UINT32_MAX;
        return mesh_connect(m, &cp);
    }
    case HSOP_SMART_EXTRUDE: return mesh_smart_extrude(m, &c->p.smart.sx);
    case HSOP_UNBEVEL: return mesh_unbevel(m);
    case HSOP_REBEVEL: return mesh_rebevel(m, &c->p.bevel);
    default: return 0;
    }
}
