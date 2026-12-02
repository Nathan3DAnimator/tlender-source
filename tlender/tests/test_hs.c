// Hard surface tools (tlender_tests hs; included by test_core.c): the mesh operators of mesh_ops.h against Blender 5.1
// (tests/hs_ref.inc, from tools/hs_ref.py: counts, faces per size and every vertex position as a point set), the
// attributes they keep (UVs, groups, slots, flags, creases and bevel weights), the geometry swap behind Adjust Last
// Operation, snapping and .tlend v29. Modes: hs (all), hs-ref (only the Blender cases, verbose with
// TLENDER_HS_VERBOSE=1), bench-hs (bevel on ~200 k faces).
#include "mesh_ops.h"
#include "mesh_topo.h"
#include "mesh_local.h"
#include "snap.h"

typedef struct HsMesh {
    const char* name;
    int nverts, nfaces;
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
} HsMesh;

typedef struct HsCase {
    const char* name;
    int mesh;
    const char* op;
    float p[8];
    int nsel;
    const uint32_t* sel;
    int nv, ne, nf;
    int hist[9];
    const float* co;
    int nsel_out; // vertices selected after the operator
} HsCase;

#include "hs_ref.inc"

static void hs_mesh(Mesh* m, const HsMesh* r) {
    mesh_reset(m);
    for (int v = 0; v < r->nverts; v++) mesh_add_vert(m, v3(r->co[v * 3], r->co[v * 3 + 1], r->co[v * 3 + 2]));
    for (int f = 0, l = 0; f < r->nfaces; l += (int)r->size[f], f++) mesh_add_face(m, r->loops + l, r->size[f]);
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static uint32_t hs_run(Mesh* m, const HsCase* c) {
    const float* p = c->p;
    if (strcmp(c->op, "bevel") == 0) {
        BevelParams bp;
        bevel_params_default(&bp);
        bp.offset_type = (int)p[1];
        if (bp.offset_type == BEVEL_PERCENT) bp.offset_pct = p[0];
        else bp.offset = p[0];
        bp.segments = (int)p[2];
        bp.profile = p[3];
        bp.vertices = p[4] != 0.0f;
        bp.clamp_overlap = p[5] != 0.0f;
        bp.loop_slide = p[6] != 0.0f;
        return mesh_bevel(m, &bp);
    }
    if (strcmp(c->op, "inset") == 0) {
        InsetParams ip;
        inset_params_default(&ip);
        ip.thickness = p[0];
        ip.depth = p[1];
        ip.use_individual = p[2] != 0.0f;
        ip.use_boundary = p[3] != 0.0f;
        ip.use_even_offset = p[4] != 0.0f;
        ip.use_relative_offset = p[5] != 0.0f;
        ip.use_outset = p[6] != 0.0f;
        ip.use_edge_rail = p[7] != 0.0f;
        return mesh_inset(m, &ip);
    }
    if (strcmp(c->op, "loopcut") == 0) {
        // the edge between vertices p[0] and p[1]
        LoopCutParams lp;
        loopcut_params_default(&lp);
        lp.edge = UINT32_MAX;
        for (uint32_t e = 0; e < m->edge_count; e++)
            if ((m->edges[e][0] == (uint32_t)p[0] && m->edges[e][1] == (uint32_t)p[1]) ||
                (m->edges[e][1] == (uint32_t)p[0] && m->edges[e][0] == (uint32_t)p[1]))
                lp.edge = e;
        lp.cuts = (int)p[2];
        lp.smoothness = p[3];
        return mesh_loopcut(m, &lp);
    }
    if (strcmp(c->op, "bisect") == 0) {
        BisectParams bp = { v3(p[0], p[1], p[2]), v3(p[3], p[4], p[5]), p[6] != 0.0f, p[7] == 1.0f, p[7] == 2.0f, 0.0001f };
        return mesh_bisect(m, &bp);
    }
    if (strcmp(c->op, "bridge_edge_loops") == 0) {
        BridgeParams bp;
        bridge_params_default(&bp);
        bp.cuts = (int)p[0];
        return mesh_bridge_loops(m, &bp);
    }
    if (strcmp(c->op, "edge_face_add") == 0) return mesh_fill(m);
    if (strcmp(c->op, "fill_grid") == 0) {
        GridFillParams gp = { (int)p[0], (int)p[1] };
        return mesh_grid_fill(m, &gp);
    }
    if (strcmp(c->op, "dissolve_verts") == 0) return mesh_dissolve_verts(m, false);
    if (strcmp(c->op, "dissolve_edges") == 0) return mesh_dissolve_edges(m, p[0] != 0.0f);
    if (strcmp(c->op, "dissolve_faces") == 0) return mesh_dissolve_faces(m, p[0] != 0.0f);
    if (strcmp(c->op, "dissolve_limited") == 0) return mesh_dissolve_limited(m, p[0], false);
    if (strcmp(c->op, "quads_convert_to_tris") == 0) return mesh_triangulate(m);
    if (strcmp(c->op, "tris_convert_to_quads") == 0) return mesh_tris_to_quads(m, p[0], p[1]);
    if (strcmp(c->op, "poke") == 0) return mesh_poke(m, p[0]);
    if (strcmp(c->op, "subdivide") == 0) return mesh_subdivide(m, (int)p[0], 0.0f);
    if (strcmp(c->op, "split") == 0) return mesh_split(m);
    if (strcmp(c->op, "duplicate") == 0) return mesh_duplicate(m);
    if (strcmp(c->op, "spin") == 0) {
        SpinParams sp = { (int)p[0], p[1], v3(p[2], p[3], p[4]), v3(p[5], p[6], p[7]), false };
        return mesh_spin(m, &sp);
    }
    if (strcmp(c->op, "normals_make_consistent") == 0) return mesh_normals_make_consistent(m, p[0] != 0.0f);
    return 0;
}

// The largest distance from a vertex of a to the nearest of b (point set distance one way).
static float hs_set_dist(const float* a, int na, const float* b, int nb, int* worst_i) {
    float worst = 0.0f;
    *worst_i = -1;
    for (int i = 0; i < na; i++) {
        float best = 1e30f;
        for (int j = 0; j < nb; j++) {
            float dx = a[i * 3] - b[j * 3], dy = a[i * 3 + 1] - b[j * 3 + 1], dz = a[i * 3 + 2] - b[j * 3 + 2];
            float d = dx * dx + dy * dy + dz * dz;
            if (d < best) best = d;
        }
        if (best > worst) {
            worst = best;
            *worst_i = i;
        }
    }
    return sqrtf(worst);
}

static void test_hs_ref(void) {
    bool verbose = getenv("TLENDER_HS_VERBOSE") != NULL;
    int ncase = (int)(sizeof HS_CASE / sizeof HS_CASE[0]);
    for (int k = 0; k < ncase; k++) {
        const HsCase* c = &HS_CASE[k];
        Mesh m;
        hs_mesh(&m, &HS_MESH[c->mesh]);
        for (int i = 0; i < c->nsel; i++) m.vsel[c->sel[i]] = true;
        hs_run(&m, c);
        int hist[9] = { 0 };
        for (uint32_t f = 0; f < m.face_count; f++) hist[m.face_size[f] > 8 ? 8 : m.face_size[f]]++;
        bool hist_ok = memcmp(hist, c->hist, sizeof hist) == 0;
        float* co = malloc(sizeof(float) * 3 * (m.vert_count + 1));
        for (uint32_t v = 0; v < m.vert_count; v++) co[v * 3] = m.co[v].x, co[v * 3 + 1] = m.co[v].y, co[v * 3 + 2] = m.co[v].z;
        int wa = -1, wb = -1;
        float da = hs_set_dist(co, (int)m.vert_count, c->co, c->nv, &wa);
        float db = hs_set_dist(c->co, c->nv, co, (int)m.vert_count, &wb);
        float d = da > db ? da : db;
        bool counts = (int)m.vert_count == c->nv && (int)m.edge_count == c->ne && (int)m.face_count == c->nf;
        CHECK(counts && hist_ok && d < 2e-4f, "%s: %s V %u/%d E %u/%d F %u/%d, desvio %.6f", c->op, c->name, m.vert_count,
              c->nv, m.edge_count, c->ne, m.face_count, c->nf, d);
        if (verbose && (!counts || !hist_ok || d >= 2e-4f)) {
            printf("    faces por tamanho: tlender");
            for (int i = 3; i < 9; i++) printf(" %d", hist[i]);
            printf(" | blender");
            for (int i = 3; i < 9; i++) printf(" %d", c->hist[i]);
            printf("\n");
            if (wa >= 0) printf("    vértice %d do tlender (%.4f %.4f %.4f) longe de todos do blender (%.6f)\n", wa,
                                co[wa * 3], co[wa * 3 + 1], co[wa * 3 + 2], da);
            if (wb >= 0) printf("    vértice %d do blender (%.4f %.4f %.4f) longe de todos do tlender (%.6f)\n", wb,
                                c->co[wb * 3], c->co[wb * 3 + 1], c->co[wb * 3 + 2], db);
        }
        free(co);
        mesh_free(&m);
    }
}


static uint32_t hs_case_op(Mesh* m, const void* p) { return hs_run(m, (const HsCase*)p); }

// The same cases run on the region around the selection only (mesh_local.h): the same result as on the whole mesh,
// and applying again (Adjust Last Operation) gives it again.
static void test_hs_local(void) {
    int ncase = (int)(sizeof HS_CASE / sizeof HS_CASE[0]);
    int ok = 0, total = 0, again_ok = 0;
    for (int k = 0; k < ncase; k++) {
        const HsCase* c = &HS_CASE[k];
        if (strcmp(c->op, "loopcut") == 0) continue; // the edge is given by vertex indices of the whole mesh
        Mesh m;
        hs_mesh(&m, &HS_MESH[c->mesh]);
        for (int i = 0; i < c->nsel; i++) m.vsel[c->sel[i]] = true;
        uint8_t* fm = malloc(m.face_count + 1);
        mesh_local_selection_region(&m, fm);
        MeshLocal L;
        bool good = false, again = false;
        if (mesh_local_begin(&m, fm, &L)) {
            mesh_local_apply(&m, &L, hs_case_op, c);
            for (int pass = 0; pass < 2; pass++) {
                float* co = malloc(sizeof(float) * 3 * (m.vert_count + 1));
                for (uint32_t v = 0; v < m.vert_count; v++) co[v * 3] = m.co[v].x, co[v * 3 + 1] = m.co[v].y, co[v * 3 + 2] = m.co[v].z;
                int wa, wb;
                float d = fmaxf(hs_set_dist(co, (int)m.vert_count, c->co, c->nv, &wa), hs_set_dist(c->co, c->nv, co, (int)m.vert_count, &wb));
                bool same = (int)m.vert_count == c->nv && (int)m.edge_count == c->ne && (int)m.face_count == c->nf && d < 2e-4f;
                if (pass == 0) good = same;
                else again = same;
                if (!same && getenv("TLENDER_HS_VERBOSE"))
                    printf("    local %s (%s): V %u/%d E %u/%d F %u/%d desvio %.6f\n", c->name, pass ? "de novo" : "1ª", m.vert_count,
                           c->nv, m.edge_count, c->ne, m.face_count, c->nf, d);
                free(co);
                if (pass == 0) mesh_local_apply(&m, &L, hs_case_op, c);
            }
            mesh_local_free(&L);
        }
        free(fm);
        total++;
        ok += good;
        again_ok += again;
        mesh_free(&m);
    }
    CHECK(ok == total, "operadores na região da seleção: %d de %d iguais ao Blender", ok, total);
    CHECK(again_ok == total, "aplicar de novo na região (Ajustar última operação): %d de %d", again_ok, total);
}

// A grid of n x n quads (2 n^2 triangles), rebuilt, nothing selected.
static void hs_grid(Mesh* m, int n) {
    mesh_reset(m);
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) mesh_add_vert(m, v3((float)x / n * 2.0f - 1.0f, (float)y / n * 2.0f - 1.0f, 0.0f));
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t a = (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static uint32_t hs_bevel_op(Mesh* m, const void* p) { return mesh_bevel(m, (const BevelParams*)p); }
static uint32_t hs_inset_op(Mesh* m, const void* p) { return mesh_inset(m, (const InsetParams*)p); }
static uint32_t hs_fill_op(Mesh* m, const void* p) {
    (void)p;
    return mesh_fill(m);
}

// The region-local path on the same grid: begin (cut the region out) + apply, then apply again (one Adjust Last
// Operation step), as the app runs them.
static void bench_hs_local(const Mesh* snap, int n) {
    Mesh m;
    mesh_copy(&m, snap);
    for (int x = 400; x <= 420; x++) m.vsel[500 * (n + 1) + x] = true;
    BevelParams bp;
    bevel_params_default(&bp);
    bp.offset = 0.0005f;
    bp.segments = 3;
    uint8_t* fm = malloc(m.face_count + 1);
    double t0 = tl_time_seconds();
    mesh_local_selection_region(&m, fm);
    MeshLocal L;
    mesh_local_begin(&m, fm, &L);
    double t1 = tl_time_seconds();
    uint32_t r = mesh_local_apply(&m, &L, hs_bevel_op, &bp);
    double t2 = tl_time_seconds();
    bp.offset = 0.0007f;
    mesh_local_apply(&m, &L, hs_bevel_op, &bp);
    double t3 = tl_time_seconds();
    printf("  local: bevel de 20 arestas: recorte %.1f ms + aplicar %.1f ms (%u faces); ajustar de novo %.1f ms "
           "(região guardada: %u faces)\n", (t1 - t0) * 1000.0, (t2 - t1) * 1000.0, r, (t3 - t2) * 1000.0, L.sub.face_count);
    mesh_local_free(&L);
    mesh_free(&m);
    mesh_copy(&m, snap);
    for (int x = 400; x <= 410; x++)
        for (int y = 400; y <= 410; y++) m.vsel[y * (n + 1) + x] = true;
    InsetParams ip;
    inset_params_default(&ip);
    ip.thickness = 0.0005f;
    t0 = tl_time_seconds();
    mesh_local_selection_region(&m, fm);
    mesh_local_begin(&m, fm, &L);
    t1 = tl_time_seconds();
    mesh_local_apply(&m, &L, hs_inset_op, &ip);
    t2 = tl_time_seconds();
    ip.thickness = 0.0002f;
    mesh_local_apply(&m, &L, hs_inset_op, &ip);
    t3 = tl_time_seconds();
    printf("  local: inset de 100 faces: recorte %.1f ms + aplicar %.1f ms; ajustar de novo %.1f ms\n", (t1 - t0) * 1000.0,
           (t2 - t1) * 1000.0, (t3 - t2) * 1000.0);
    mesh_local_free(&L);
    mesh_free(&m);
    free(fm);
    MeshTopo t;
    t0 = tl_time_seconds();
    mesh_topo_build(&t, snap);
    printf("  topologia (mesh_topo_build) da malha inteira: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    mesh_topo_free(&t);
    // the hover / snapping structures: BVH (Loop Cut, Knife, face snapping) and the screen grid (vertex / edge snapping)
    MeshBvh bvh = { 0 };
    t0 = tl_time_seconds();
    mesh_bvh_build(&bvh, snap);
    double tb = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    uint32_t hits = 0, face;
    for (int i = 0; i < 1000; i++) hits += mesh_bvh_ray(&bvh, v3(-0.9f + 0.0018f * (float)i, 0.3f, 1.0f), v3(0, 0, -1), &face, NULL) > 0.0f;
    double tr = (tl_time_seconds() - t0) / 1000.0;
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1600, 900, 1, 1);
    view3d_axis_view(&v, 7, false);
    v.target = v3(0, 0, 0);
    v.dist = 2.5f;
    view3d_update(&v);
    SnapSource src = { snap, mat4_identity(), NULL, &bvh };
    SnapGrid g;
    t0 = tl_time_seconds();
    snap_grid_build(&g, &v, &src, 1, SNAP_VERTEX | SNAP_EDGE | SNAP_EDGE_MID | SNAP_FACE);
    double tg = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    for (int i = 0; i < 1000; i++) snap_find(&g, &v, 300.0f + (float)i, 450.0f, 12.0f, SNAP_VERTEX | SNAP_EDGE | SNAP_FACE, NULL);
    double tq = (tl_time_seconds() - t0) / 1000.0;
    printf("  BVH de triângulos: %.1f ms, raio %.4f ms (%u acertos); grade de snapping %.1f ms, busca %.4f ms\n", tb * 1000.0,
           tr * 1000.0, hits, tg * 1000.0, tq * 1000.0);
    snap_grid_free(&g);
    mesh_bvh_free(&bvh);
}


// --- Attributes, edge data, the other tools, snapping, file ---------------------------------------------------------

static Mesh* hs_cube_mesh(Mesh* m) {
    hs_mesh(m, &HS_MESH[0]); // Blender's cube (2 m)
    return m;
}

static uint32_t hs_top_face(const Mesh* m) {
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mesh_face_normal(m, f).z > 0.9f) return f;
    return 0;
}

// The operators keep UVs, material slots, smooth shading, seams, creases, bevel weights and vertex groups.
static void test_hs_attributes(void) {
    Mesh m;
    hs_cube_mesh(&m);
    for (uint32_t l = 0; l < m.loop_count; l++) {
        m.uv[l][0] = m.co[m.loops[l]].x * 0.5f + 0.5f;
        m.uv[l][1] = m.co[m.loops[l]].y * 0.5f + 0.5f;
    }
    for (uint32_t f = 0; f < m.face_count; f++) m.face_mat[f] = (uint16_t)(f % 2);
    mesh_set_smooth(&m, true);
    int g = mesh_vgroup_add(&m, "Grupo");
    for (uint32_t v = 0; v < m.vert_count; v++) mesh_set_weight(&m, g, v, 1.0f);
    uint32_t pair[1][2] = { { m.edges[0][0], m.edges[0][1] } };
    float one = 1.0f, half = 0.5f;
    mesh_set_seam_pairs(&m, (const uint32_t(*)[2])pair, 1, true);
    mesh_set_edge_crease_pairs(&m, (const uint32_t(*)[2])pair, &one, 1);
    mesh_set_edge_bweight_pairs(&m, (const uint32_t(*)[2])pair, &half, 1);
    m.vsel[m.edges[1][0]] = m.vsel[m.edges[1][1]] = true;
    BevelParams bp;
    bevel_params_default(&bp);
    bp.offset = 0.2f;
    bp.segments = 2;
    uint32_t r = mesh_bevel(&m, &bp);
    uint32_t smooth = mesh_smooth_face_count(&m), slots1 = 0, seams = 0, creased = 0, weighted = 0;
    float wmin = 1.0f, umin = 1.0f, umax = 0.0f;
    for (uint32_t f = 0; f < m.face_count; f++) slots1 += m.face_mat[f] == 1;
    for (uint32_t e = 0; e < m.edge_count; e++) {
        seams += mesh_edge_seam(&m, e);
        creased += mesh_edge_crease(&m, e) == 1.0f;
        weighted += mesh_edge_bweight(&m, e) == 0.5f;
    }
    for (uint32_t v = 0; v < m.vert_count; v++) wmin = fminf(wmin, mesh_weight(&m, g, v));
    for (uint32_t l = 0; l < m.loop_count; l++) {
        umin = fminf(umin, m.uv[l][0]);
        umax = fmaxf(umax, m.uv[l][0]);
    }
    CHECK(r > 0 && smooth == m.face_count && slots1 >= 3 && seams >= 1 && creased >= 1 && weighted >= 1 && wmin == 1.0f &&
              umin > -0.01f && umax < 1.01f && umax > 0.9f,
          "bevel mantém atributos: %u suaves de %u, slot 1 em %u, seams %u, crease %u, peso %u, grupo min %.2f, UV %.2f..%.2f",
          smooth, m.face_count, slots1, seams, creased, weighted, wmin, umin, umax);
    mesh_select_all(&m, false);
    m.vsel[m.edges[2][0]] = m.vsel[m.edges[2][1]] = true;
    uint32_t c1 = mesh_edge_crease_set(&m, 0.3f, false), c2 = mesh_edge_crease_set(&m, 0.5f, true);
    CHECK(c1 >= 1 && c2 >= 1 && fabsf(mesh_edge_values_mean(&m, true) - 0.8f) < 1e-5f, "crease: definir 0,3 e somar 0,5 dá %.3f",
          mesh_edge_values_mean(&m, true));
    mesh_free(&m);
}

// The edge of the cube's top face (z = 1) whose ends both have x = side (-1 or 1).
static uint32_t hs_top_edge(const Mesh* m, float side) {
    for (uint32_t e = 0; e < m->edge_count; e++) {
        vec3 a = m->co[m->edges[e][0]], b = m->co[m->edges[e][1]];
        if (a.z > 0.9f && b.z > 0.9f && fabsf(a.x - side) < 1e-4f && fabsf(b.x - side) < 1e-4f) return e;
    }
    return UINT32_MAX;
}

// Knife cuts, loop tools, slide, selection tools, normals, ring connect.
static void test_hs_tools(void) {
    Mesh m;
    hs_cube_mesh(&m);
    uint32_t top = hs_top_face(&m);
    KnifePoint kp[2] = { { v3(-1.0f, 0.0f, 1.0f), KNIFE_HIT_EDGE, hs_top_edge(&m, -1.0f) },
                         { v3(1.0f, 0.0f, 1.0f), KNIFE_HIT_EDGE, hs_top_edge(&m, 1.0f) } };
    uint32_t r = mesh_knife_cut(&m, kp, 2, false, v3(0, 0, -1), false);
    CHECK(r == 1 && m.face_count == 7 && m.vert_count == 10, "faca: um corte na face de cima (V %u, F %u)", m.vert_count, m.face_count);
    mesh_free(&m);
    hs_cube_mesh(&m);
    kp[0] = (KnifePoint){ v3(-1.0f, 0.3f, 1.0f), KNIFE_HIT_EDGE, hs_top_edge(&m, -1.0f) };
    kp[1] = (KnifePoint){ v3(1.0f, 0.3f, 1.0f), KNIFE_HIT_EDGE, hs_top_edge(&m, 1.0f) };
    mesh_knife_cut(&m, kp, 2, false, v3(0, 0, -1), true);
    CHECK(m.face_count == 8 && m.vert_count == 12, "faca através (Z): corta em cima e embaixo (V %u, F %u)", m.vert_count,
          m.face_count);
    mesh_free(&m);
    hs_cube_mesh(&m);
    top = hs_top_face(&m);
    KnifePoint sq[4] = { { v3(-0.4f, -0.4f, 1), KNIFE_HIT_FACE, top }, { v3(0.4f, -0.4f, 1), KNIFE_HIT_FACE, top },
                         { v3(0.4f, 0.4f, 1), KNIFE_HIT_FACE, top }, { v3(-0.4f, 0.4f, 1), KNIFE_HIT_FACE, top } };
    mesh_knife_cut(&m, sq, 4, true, v3(0, 0, -1), false);
    bool inner = false;
    for (uint32_t f = 0; f < m.face_count; f++) {
        vec3 c = mesh_face_center(&m, f);
        inner = inner || (m.face_size[f] == 4 && c.z > 0.99f && fabsf(c.x) < 1e-4f && fabsf(c.y) < 1e-4f);
    }
    CHECK(inner && m.vert_count == 12, "faca: laço fechado dentro da face vira uma face interna (V %u, F %u)", m.vert_count,
          m.face_count);
    mesh_free(&m);
    // LoopTools: Circle on the ring of a cylinder squashed into an ellipse, Flatten
    hs_mesh(&m, &HS_MESH[2]);
    for (uint32_t v = 0; v < m.vert_count; v++) {
        m.co[v].x *= 2.0f;
        if (fabsf(m.co[v].z) < 1e-4f) m.vsel[v] = true;
    }
    mesh_update_positions(&m);
    mesh_looptools_circle(&m, 1.0f, true, 0.0f, true);
    float rmin = 1e9f, rmax = 0.0f;
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (m.vsel[v]) {
            float rr = hypotf(m.co[v].x, m.co[v].y);
            rmin = fminf(rmin, rr);
            rmax = fmaxf(rmax, rr);
        }
    CHECK(rmax - rmin < 1e-3f && rmax > 1.0f, "LoopTools Círculo: raio %.4f..%.4f", rmin, rmax);
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (m.vsel[v]) m.co[v].z = (float)(v % 3) * 0.1f;
    mesh_looptools_flatten(&m, 1.0f);
    // all on one plane: the plane through three of them holds the others
    vec3 pts[64];
    uint32_t np = 0;
    for (uint32_t v = 0; v < m.vert_count && np < 64; v++)
        if (m.vsel[v]) pts[np++] = m.co[v];
    vec3 pn = v3_norm(v3_cross(v3_sub(pts[np / 3], pts[0]), v3_sub(pts[2 * np / 3], pts[0])));
    float off = 0.0f;
    for (uint32_t i = 0; i < np; i++) off = fmaxf(off, fabsf(v3_dot(v3_sub(pts[i], pts[0]), pn)));
    CHECK(off < 0.05f, "LoopTools Achatar: %.5f fora do plano", off);
    mesh_free(&m);
    // Loop cut with the new loop slid halfway
    hs_mesh(&m, &HS_MESH[3]);
    LoopCutParams lp;
    loopcut_params_default(&lp);
    lp.edge = 0;
    lp.slide = 0.5f;
    uint32_t fb = m.face_count;
    mesh_loopcut(&m, &lp);
    CHECK(mesh_selected_vert_count(&m) >= 5 && m.face_count > fb, "loop cut + deslizar: %u vértices selecionados, %u faces",
          mesh_selected_vert_count(&m), m.face_count);
    mesh_free(&m);
    // selection: grow / shrink, linked, sharp edges, similar, checker
    hs_mesh(&m, &HS_MESH[3]);
    m.vsel[15] = true;
    uint32_t grown = mesh_select_grow(&m, true);
    uint32_t shrunk = mesh_select_shrink(&m, true);
    CHECK(grown == 8 && mesh_selected_vert_count(&m) == 1 && shrunk == 8, "aumentar/diminuir seleção: +%u -%u", grown, shrunk);
    mesh_select_all(&m, false);
    m.vsel[0] = true;
    uint32_t linked = mesh_ops_select_linked(&m, -1, false);
    CHECK(linked == m.vert_count - 1, "selecionar ligados: %u de %u", linked + 1, m.vert_count);
    mesh_select_all(&m, true);
    uint32_t chk = mesh_select_checker(&m, SELECT_VERTEX, 1, 1, 0);
    CHECK(chk > 0 && chk < m.vert_count, "desmarcar alternados: %u de %u", chk, m.vert_count);
    mesh_free(&m);
    hs_cube_mesh(&m);
    uint32_t sharp = mesh_select_sharp_edges(&m, TL_DEG2RAD(30.0f));
    CHECK(sharp == 12 && mesh_selected_vert_count(&m) == 8, "arestas vivas: %u", sharp);
    mesh_select_all(&m, false);
    mesh_select_face(&m, hs_top_face(&m), true);
    uint32_t sim = mesh_select_similar(&m, SELECT_FACE, SIMILAR_AREA, 0.01f);
    CHECK(sim == 5, "selecionar semelhantes (área): %u faces a mais", sim);
    mesh_free(&m);
    // normals: two faces flipped are made consistent and outwards
    hs_mesh(&m, &HS_MESH[12]);
    mesh_select_all(&m, true);
    mesh_normals_make_consistent(&m, false);
    bool out = true;
    for (uint32_t f = 0; f < m.face_count; f++) out = out && v3_dot(mesh_face_normal(&m, f), mesh_face_center(&m, f)) > 0.0f;
    CHECK(out, "recalcular normais para fora");
    mesh_normals_make_consistent(&m, true); // Recalculate Inside (Shift+Ctrl+N, sugestão 15)
    bool in = true;
    for (uint32_t f = 0; f < m.face_count; f++) in = in && v3_dot(mesh_face_normal(&m, f), mesh_face_center(&m, f)) < 0.0f;
    CHECK(in, "recalcular normais para dentro");
    // Flip: only the selected faces turn over
    mesh_select_all(&m, false);
    mesh_select_face(&m, 0, true);
    vec3 n0 = mesh_face_normal(&m, 0), n1 = mesh_face_normal(&m, 1);
    uint32_t flipped = mesh_flip_normals(&m);
    CHECK(flipped == 1 && v3_dot(mesh_face_normal(&m, 0), n0) < -0.99f && v3_dot(mesh_face_normal(&m, 1), n1) > 0.99f,
          "inverter normais: só a face selecionada (%u)", flipped);
    mesh_free(&m);
    // ring connect (Swift Loop): the edges of one column of the grid get a loop through them
    hs_mesh(&m, &HS_MESH[3]);
    for (uint32_t e = 0; e < m.edge_count; e++) {
        vec3 a = m.co[m.edges[e][0]], b = m.co[m.edges[e][1]];
        if (fabsf(a.x - b.x) > 1e-4f && fminf(a.x, b.x) > -1.01f && fmaxf(a.x, b.x) < -0.59f)
            m.vsel[m.edges[e][0]] = m.vsel[m.edges[e][1]] = true;
    }
    // only the horizontal edges of the first column are selected: their quads get one cut each
    uint32_t fbefore = m.face_count;
    mesh_ring_connect(&m, 1);
    CHECK(m.face_count == fbefore + 4, "conectar anel: %u faces (antes %u)", m.face_count, fbefore);
    mesh_free(&m);
}

static void test_hs_snap_bvh(void) {
    Mesh m;
    hs_grid(&m, 40);
    MeshBvh b = { 0 };
    mesh_bvh_build(&b, &m);
    int same = 0, total = 0;
    for (int i = 0; i < 50; i++) {
        vec3 ro = v3(-1.2f + 0.05f * (float)i, 0.7f - 0.03f * (float)i, 2.0f);
        vec3 rd = v3(0.01f * (float)(i % 7), -0.02f * (float)(i % 5), -1.0f);
        uint32_t f1 = UINT32_MAX, f2 = UINT32_MAX;
        float t1 = mesh_bvh_ray(&b, ro, rd, &f1, NULL);
        float t2 = mesh_ray_hit(&m, ro, rd, &f2);
        total++;
        same += (t1 < 0.0f && t2 < 0.0f) || fabsf(t1 - t2) < 1e-4f; // on a shared edge the face may differ
    }
    CHECK(same == total, "BVH de triângulos = força bruta em %d de %d raios", same, total);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 800, 600, 1, 1);
    view3d_axis_view(&v, 7, false);
    v.target = v3(0, 0, 0);
    v.dist = 3.0f;
    view3d_update(&v);
    SnapSource src = { &m, mat4_identity(), NULL, &b };
    SnapGrid g;
    bool built = snap_grid_build(&g, &v, &src, 1, SNAP_VERTEX | SNAP_EDGE | SNAP_EDGE_MID | SNAP_FACE);
    float sx = 0, sy = 0;
    view3d_project(&v, m.co[300], &sx, &sy);
    SnapHit h = snap_find(&g, &v, sx + 3.0f, sy - 2.0f, 12.0f, SNAP_VERTEX | SNAP_EDGE | SNAP_FACE, NULL);
    CHECK(built && h.found && h.kind == SNAP_VERTEX && h.index == 300, "snap no vértice perto do mouse (%d, %u)", h.kind, h.index);
    vec3 mid = v3_scale(v3_add(m.co[m.edges[50][0]], m.co[m.edges[50][1]]), 0.5f);
    view3d_project(&v, mid, &sx, &sy);
    h = snap_find(&g, &v, sx, sy, 6.0f, SNAP_EDGE_MID | SNAP_FACE, NULL);
    CHECK(h.found && h.kind == SNAP_EDGE_MID && v3_len(v3_sub(h.co, mid)) < 1e-5f, "snap no meio da aresta");
    h = snap_find(&g, &v, 403.0f, 301.0f, 0.5f, SNAP_FACE, NULL);
    CHECK(h.found && h.kind == SNAP_FACE && fabsf(h.co.z) < 1e-5f, "snap na face sob o mouse (%d, %d, z %.6f)", h.found, h.kind, h.co.z);
    snap_grid_free(&g);
    mesh_bvh_free(&b);
    mesh_free(&m);
}

static void test_hs_file(void) {
    static Scene s, t;
    View3D view;
    view3d_init(&view);
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    uint32_t pairs[2][2] = { { m->edges[0][0], m->edges[0][1] }, { m->edges[3][0], m->edges[3][1] } };
    float cr[2] = { 1.0f, 0.25f }, bw[2] = { 0.5f, 0.0f };
    mesh_set_edge_crease_pairs(m, (const uint32_t(*)[2])pairs, cr, 2);
    mesh_set_edge_bweight_pairs(m, (const uint32_t(*)[2])pairs, bw, 2);
    s.snap.on = true;
    s.snap.elements = SNAP_VERTEX | SNAP_EDGE_MID;
    s.snap.target = SNAP_MEDIAN;
    s.snap.align_rot = true;
    char err[256] = "";
    bool saved = scene_save_file(&s, &view, "hs_v29.tlend", err, sizeof err);
    scene_init_empty(&t);
    bool loaded = saved && scene_load_file(&t, NULL, "hs_v29.tlend", err, sizeof err);
    bool ok = loaded && t.object_count == 1;
    float sum_cr = 0.0f, sum_bw = 0.0f;
    if (ok) {
        Mesh* n = &t.meshes[t.objects[0].mesh];
        for (uint32_t e = 0; e < n->edge_count; e++) {
            sum_cr += mesh_edge_crease(n, e);
            sum_bw += mesh_edge_bweight(n, e);
        }
    }
    CHECK(ok && fabsf(sum_cr - 1.25f) < 1e-5f && fabsf(sum_bw - 0.5f) < 1e-5f && t.snap.on &&
              t.snap.elements == (SNAP_VERTEX | SNAP_EDGE_MID) && t.snap.target == SNAP_MEDIAN && t.snap.align_rot,
          ".tlend v29: crease %.2f, peso de bevel %.2f, snapping (%s)", sum_cr, sum_bw, err);
    scene_clear(&s);
    scene_clear(&t);
    tl_remove_file("hs_v29.tlend");
}

static int bench_hs(void) {
    int n = 1000;
    Mesh m;
    double t0 = tl_time_seconds();
    hs_grid(&m, n);
    printf("grade %dx%d: %u faces, %u triângulos, montagem %.1f ms\n", n, n, m.face_count, m.tri_count,
           (tl_time_seconds() - t0) * 1000.0);
    Mesh snap;
    t0 = tl_time_seconds();
    mesh_copy(&snap, &m);
    printf("  cópia da malha (snapshot inteiro): %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    t0 = tl_time_seconds();
    mesh_rebuild(&m);
    printf("  mesh_rebuild: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    bench_hs_local(&snap, n);
    // a short edge row in the middle (20 edges)
    for (int x = 400; x <= 420; x++) m.vsel[500 * (n + 1) + x] = true;
    BevelParams bp;
    bevel_params_default(&bp);
    bp.offset = 0.0005f;
    bp.segments = 3;
    t0 = tl_time_seconds();
    uint32_t r = mesh_bevel(&m, &bp);
    printf("  bevel de 20 arestas: %.1f ms (%u faces novas)\n", (tl_time_seconds() - t0) * 1000.0, r);
    mesh_free(&m);
    mesh_copy(&m, &snap);
    for (int x = 0; x <= n; x++) m.vsel[500 * (n + 1) + x] = true;
    t0 = tl_time_seconds();
    r = mesh_bevel(&m, &bp);
    printf("  bevel de uma linha (1000 arestas): %.1f ms (%u faces novas)\n", (tl_time_seconds() - t0) * 1000.0, r);
    mesh_free(&m);
    mesh_copy(&m, &snap);
    for (int x = 400; x <= 410; x++)
        for (int y = 400; y <= 410; y++) m.vsel[y * (n + 1) + x] = true;
    InsetParams ip;
    inset_params_default(&ip);
    ip.thickness = 0.0005f;
    t0 = tl_time_seconds();
    r = mesh_inset(&m, &ip);
    printf("  inset de 100 faces: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    mesh_free(&m);
    mesh_copy(&m, &snap);
    LoopCutParams lp;
    loopcut_params_default(&lp);
    lp.edge = 5;
    t0 = tl_time_seconds();
    r = mesh_loopcut(&m, &lp);
    printf("  loop cut (1000 quads): %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    mesh_free(&m);
    mesh_free(&snap);
    return 0;
}

// F on one boundary edge (Blender's F2, relatório #98: "F doesn't fill"): a 5 x 3 grid with its three middle faces
// deleted leaves a hole of 8 edges; one edge at its end selected, F three times fills it back, a quad at a time, the
// far edge selected for the next F.
static void test_hs_fill_one_edge(void) {
    printf("hard surface: F numa aresta de borda (como o F2 do Blender)\n");
    static Mesh m;
    hs_grid(&m, 5); // 5 x 5 faces; the hole: faces 1..3 of row 2
    for (int x = 1; x <= 3; x++) mesh_select_face(&m, (uint32_t)(2 * 5 + x), true);
    mesh_delete(&m, SELECT_FACE);
    mesh_select_all(&m, false);
    uint32_t faces = m.face_count, a = 2 * 6 + 1, b = 3 * 6 + 1; // the hole's left edge (x = 1, rows 2..3)
    m.vsel[a] = m.vsel[b] = true;
    uint32_t done = 0;
    for (int k = 0; k < 3; k++) done += mesh_fill(&m);
    MeshTopo t;
    uint32_t boundary = 0;
    if (mesh_topo_build(&t, &m)) {
        for (uint32_t e = 0; e < m.edge_count; e++) boundary += mt_eboundary(&t, e);
        mesh_topo_free(&t);
    }
    CHECK(faces == 22 && done == 3 && m.face_count == 25, "três F preenchem o buraco de volta (%u faces)", m.face_count);
    CHECK(boundary == 20, "sobra só a borda de fora da grade (%u arestas de borda)", boundary);
    mesh_free(&m);
}

// Loose vertices at the corners of a square (and two more off to the side): loose edges between them as asked.
static void hs_loose_square(Mesh* m, const uint32_t (*edges)[2], uint32_t ne) {
    mesh_reset(m);
    vec3 p[6] = { v3(0, 0, 0), v3(1, 0, 0), v3(1, 1, 0), v3(0, 1, 0), v3(3, 0, 0), v3(3, 1, 0) };
    for (int i = 0; i < 6; i++) mesh_add_vert(m, p[i]);
    for (uint32_t e = 0; e < ne; e++) mesh_add_loose_edge(m, edges[e][0], edges[e][1]);
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

// F as Blender's contextual create (pedido de 04/11: "F não dá fill igual ao Blender, arestas sem face não
// selecionam"): loose edges count, several loops, two chains, chain + vertex, selected faces merge, no face twice.
static void test_hs_fill_contextual(void) {
    printf("hard surface: F como o do Blender (arestas soltas, dois loops, duas correntes, faces)\n");
    static Mesh m;
    // a square of loose edges: one face, the edges no longer loose
    static const uint32_t sq[4][2] = { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 } };
    hs_loose_square(&m, sq, 4);
    CHECK(m.loose_count == 4 && mesh_edge_selected(&m, m.edge_count + 2) == false, "quadrado de arestas soltas");
    for (int v = 0; v < 4; v++) m.vsel[v] = true;
    CHECK(mesh_edge_selected(&m, m.edge_count + 2), "aresta solta selecionada pelos vértices (índice depois das de face)");
    uint32_t r = mesh_fill(&m);
    CHECK(r == 1 && m.face_count == 1 && m.face_size[0] == 4 && m.loose_count == 0,
          "F no quadrado de arestas soltas faz a face (%u faces, %u soltas)", m.face_count, m.loose_count);
    CHECK(mesh_fill(&m) == 0 && m.face_count == 1, "F de novo na face que já existe não faz outra");
    // two loose edges apart (0-1 and 3-2): one quad joining their ends, not a bow tie
    static const uint32_t two[2][2] = { { 0, 1 }, { 3, 2 } };
    hs_loose_square(&m, two, 2);
    for (int v = 0; v < 4; v++) m.vsel[v] = true;
    r = mesh_fill(&m);
    bool bowtie = false;
    if (m.face_count == 1)
        for (uint32_t k = 0; k < 4; k++) { // the corners of the square in order: neighbors 1 apart
            vec3 a = m.co[m.loops[k]], b = m.co[m.loops[(k + 1) % 4]];
            bowtie = bowtie || v3_len(v3_sub(a, b)) > 1.01f;
        }
    CHECK(r == 1 && m.face_count == 1 && m.face_size[0] == 4 && !bowtie && m.loose_count == 0,
          "F em duas arestas soltas separadas faz o quad (%u faces)", m.face_count);
    // one loose edge and one vertex off it: a triangle
    static const uint32_t one[1][2] = { { 0, 1 } };
    hs_loose_square(&m, one, 1);
    m.vsel[0] = m.vsel[1] = m.vsel[2] = true;
    r = mesh_fill(&m);
    CHECK(r == 1 && m.face_count == 1 && m.face_size[0] == 3, "F numa aresta e um vértice faz o triângulo");
    // two vertices: an edge (loose), and F again on them makes nothing more
    hs_loose_square(&m, NULL, 0);
    m.vsel[4] = m.vsel[5] = true;
    CHECK(mesh_fill(&m) == 1 && m.loose_count == 1 && mesh_fill(&m) == 0 && m.loose_count == 1,
          "F em dois vértices faz uma aresta só uma vez");
    // Alt+click on a loose edge: the chain of loose edges (0-1-2-3 open, 4-5 apart)
    static const uint32_t chain[4][2] = { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 4, 5 } };
    hs_loose_square(&m, chain, 4);
    mesh_select_loop_click(&m, m.edge_count + 1, SELECT_EDGE, false, LOOPSEL_SET);
    CHECK(m.vsel[0] && m.vsel[1] && m.vsel[2] && m.vsel[3] && !m.vsel[4] && !m.vsel[5],
          "Alt+clique numa aresta solta seleciona a corrente dela");
    mesh_select_all(&m, false);
    CHECK(mesh_select_linked_pick(&m, SELECT_EDGE, m.edge_count + 3, false, true) == 2 && m.vsel[4] && m.vsel[5] && !m.vsel[0],
          "L numa aresta solta seleciona a parte dela");

    // two holes in a grid, both rims selected: two faces
    hs_grid(&m, 5);
    mesh_select_face(&m, 6, true);  // (1, 1)
    mesh_select_face(&m, 18, true); // (3, 3)
    mesh_delete(&m, SELECT_FACE);
    mesh_select_all(&m, false);
    uint32_t rim[2][4] = { { 7, 8, 14, 13 }, { 21, 22, 28, 27 } };
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 4; k++) m.vsel[rim[h][k]] = true;
    r = mesh_fill(&m);
    CHECK(r == 2 && m.face_count == 25, "F nas bordas de dois buracos faz as duas faces (%u faces)", m.face_count);
    // two faces next to each other selected: they merge (no face over them)
    hs_grid(&m, 2);
    mesh_select_face(&m, 0, true);
    mesh_select_face(&m, 1, true);
    r = mesh_fill(&m);
    CHECK(r >= 1 && m.face_count == 3, "F em duas faces vizinhas junta as duas (%u faces)", m.face_count);
    // the four vertices of a face: nothing (the face is there)
    hs_grid(&m, 2);
    m.vsel[0] = m.vsel[1] = m.vsel[3] = m.vsel[4] = true;
    CHECK(mesh_fill(&m) == 0 && m.face_count == 4, "F nos vértices de uma face que existe não faz nada");
    // two boundary edges facing each other across a gap (two strips): the quad between them
    mesh_reset(&m);
    for (int i = 0; i < 8; i++) mesh_add_vert(&m, v3((float)(i % 2), (float)(i / 2), 0.0f));
    uint32_t q0[4] = { 0, 1, 3, 2 }, q1[4] = { 4, 5, 7, 6 };
    mesh_add_face(&m, q0, 4);
    mesh_add_face(&m, q1, 4);
    mesh_rebuild(&m);
    mesh_select_all(&m, false);
    m.vsel[2] = m.vsel[3] = m.vsel[4] = m.vsel[5] = true;
    r = mesh_fill(&m);
    MeshTopo t;
    uint32_t manifold = 0;
    if (mesh_topo_build(&t, &m)) {
        for (uint32_t e = 0; e < m.edge_count; e++) manifold += mt_emanifold(&t, e);
        mesh_topo_free(&t);
    }
    CHECK(r == 1 && m.face_count == 3 && manifold == 2, "F em duas arestas de borda frente a frente faz a ponte (%u faces)", m.face_count);

    // Through the region the app cuts out (mesh_op_local, as app_hs_run): two loose edges selected next to a face (the
    // face stays out of the selection) and two loose edges alone, F makes the quad between them; nothing else changes
    for (int alone = 0; alone < 2; alone++) {
        mesh_reset(&m);
        for (int i = 0; i < 8; i++) mesh_add_vert(&m, v3((float)(i % 2), (float)(i / 2), 0.0f));
        if (!alone) {
            uint32_t q[4] = { 0, 1, 3, 2 };
            mesh_add_face(&m, q, 4);
        }
        mesh_add_loose_edge(&m, 4, 5);
        mesh_add_loose_edge(&m, 6, 7);
        mesh_add_loose_edge(&m, 0, 6); // not selected: stays loose
        mesh_rebuild(&m);
        mesh_select_all(&m, false);
        m.vsel[4] = m.vsel[5] = m.vsel[6] = m.vsel[7] = true;
        uint32_t faces0 = m.face_count;
        r = mesh_op_local(&m, NULL, hs_fill_op, NULL);
        CHECK(r == 1 && m.face_count == faces0 + 1 && m.loose_count == 1 && m.vert_count == 8,
              "F em duas arestas soltas pela região do app%s (%u faces, %u soltas, %u vértices)", alone ? " (sem faces)" : "",
              m.face_count, m.loose_count, m.vert_count);
    }

    // The report of 04/11: the default cube, a corner vertex extruded up (a loose edge), that edge and a cube edge at
    // the same corner selected, F (through the app's region): the triangle between them
    mesh_reset(&m);
    for (int i = 0; i < 8; i++) mesh_add_vert(&m, v3((float)(i & 1), (float)(i >> 1 & 1), (float)(i >> 2 & 1)));
    static const uint32_t cube[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int f = 0; f < 6; f++) mesh_add_face(&m, cube[f], 4);
    uint32_t top = mesh_add_vert(&m, v3(1, 1, 2));
    mesh_add_loose_edge(&m, 7, top);
    mesh_rebuild(&m);
    mesh_select_all(&m, false);
    m.vsel[7] = m.vsel[top] = m.vsel[6] = true;
    r = mesh_op_local(&m, NULL, hs_fill_op, NULL);
    uint32_t tris = 0;
    for (uint32_t f = 0; f < m.face_count; f++) tris += m.face_size[f] == 3;
    CHECK(r == 1 && m.face_count == 7 && tris == 1 && m.loose_count == 0 && m.vert_count == 9,
          "cubo com vértice extrudado: F na aresta nova e numa do cubo faz o triângulo (%u faces)", m.face_count);

    // Nets with branches (Blender's edgenet fill): a 3 x 3 grid of loose edges makes its 9 squares (not the outside)
    mesh_reset(&m);
    for (int y = 0; y <= 3; y++)
        for (int x = 0; x <= 3; x++) mesh_add_vert(&m, v3((float)x, (float)y, 0.0f));
    for (int y = 0; y <= 3; y++)
        for (int x = 0; x <= 3; x++) {
            uint32_t a = (uint32_t)(y * 4 + x);
            if (x < 3) mesh_add_loose_edge(&m, a, a + 1);
            if (y < 3) mesh_add_loose_edge(&m, a, a + 4);
        }
    mesh_rebuild(&m);
    mesh_select_all(&m, true);
    r = mesh_fill(&m);
    uint32_t quads = 0;
    for (uint32_t f = 0; f < m.face_count; f++) quads += m.face_size[f] == 4;
    manifold = 0;
    uint32_t boundary = 0;
    if (mesh_topo_build(&t, &m)) {
        for (uint32_t e = 0; e < m.edge_count; e++) manifold += mt_emanifold(&t, e), boundary += mt_eboundary(&t, e);
        mesh_topo_free(&t);
    }
    CHECK(r == 9 && m.face_count == 9 && quads == 9 && m.loose_count == 0, "F na rede 3x3 de arestas soltas faz 9 quads (%u faces)", m.face_count);
    CHECK(manifold == 12 && boundary == 12, "as 9 faces viradas para o mesmo lado (%u internas, %u de borda)", manifold, boundary);
    // a hole of 6 edges with a loose edge across it: two quads
    hs_grid(&m, 4);
    mesh_select_face(&m, 5, true); // (1, 1) and (2, 1)
    mesh_select_face(&m, 6, true);
    mesh_delete(&m, SELECT_FACE);
    mesh_select_all(&m, false);
    mesh_add_loose_edge(&m, 7, 12); // the middle of the hole, x = 2
    mesh_rebuild(&m);
    uint32_t ring[6] = { 6, 7, 8, 13, 12, 11 };
    for (int k = 0; k < 6; k++) m.vsel[ring[k]] = true;
    r = mesh_fill(&m);
    boundary = 0;
    if (mesh_topo_build(&t, &m)) {
        for (uint32_t e = 0; e < m.edge_count; e++) boundary += mt_eboundary(&t, e);
        mesh_topo_free(&t);
    }
    CHECK(r == 2 && m.face_count == 16 && m.loose_count == 0 && boundary == 16,
          "F no buraco com uma aresta solta no meio faz as duas metades (%u faces)", m.face_count);
    mesh_free(&m);
}

static void test_hs_all(void) {
    test_hs_fill_one_edge();
    test_hs_fill_contextual();
    test_hs_ref();
    test_hs_local();
    test_hs_attributes();
    test_hs_tools();
    test_hs_snap_bvh();
    test_hs_file();
}

static int test_hs_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-hs") == 0) return bench_hs();
    if (strcmp(argv[1], "hs-ref") == 0) test_hs_ref();
    else if (strcmp(argv[1], "hs-local") == 0) test_hs_local();
    else if (strcmp(argv[1], "hs-attr") == 0) test_hs_attributes();
    else if (strcmp(argv[1], "hs-tools") == 0) test_hs_tools();
    else if (strcmp(argv[1], "hs-snap") == 0) test_hs_snap_bvh();
    else if (strcmp(argv[1], "hs-file") == 0) test_hs_file();
    else test_hs_all();
    (void)argc;
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
