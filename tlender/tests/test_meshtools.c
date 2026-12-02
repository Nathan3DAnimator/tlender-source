// Edit Mode tools (tlender_tests meshtools; included by test_core.c): Extrude with vertices, loose edges and mixed
// selections against Blender 5.1's mesh.extrude_context_move, the toolbar's operators (Smooth, To Sphere, Push/Pull
// and Offset Edge Loops against Blender; Shear, Randomize, Rip Edge and Poly Build by their own checks), the region
// runs behind Adjust Last Operation and the toolbar's table (Blender's slots and widgets). The reference is
// tests/meshtools_ref.inc (tools/meshtools_ref.py). Modes: meshtools (all; TLENDER_MT_VERBOSE=1 lists the cases),
// bench-meshtools [side] (a grid of side^2 quads).
#include "app_meshtool.h"
#include "app_hs.h"
#include "edit_toolbar.h"
#include "keymap.h"
#include "mesh_local.h"
#include "mesh_ops.h"

typedef struct ExMesh {
    const char* name;
    int nverts, nfaces, nloose;
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
    const uint32_t* loose;
} ExMesh;

typedef struct ExCase {
    const char* name;
    int mesh, mode, nsel;
    const uint32_t* sel;
    int nv, ne, nf, nloose;
    int hist[9];
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
    const uint32_t* loose;
    int nsel_out;
} ExCase;

typedef struct ExOpCase {
    const char* name;
    int mesh, mode, nsel;
    const uint32_t* sel;
    const char* op;
    float p[4];
    int nv, ne, nf, nloose;
    int hist[9];
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
    const uint32_t* loose;
    int nsel_out;
} ExOpCase;

#include "meshtools_ref.inc"

static bool mt_verbose(void) {
    const char* e = getenv("TLENDER_MT_VERBOSE");
    return e && e[0] == '1';
}

static void mt_mesh(Mesh* m, const ExMesh* r) {
    mesh_free(m);
    mesh_reset(m);
    for (int v = 0; v < r->nverts; v++) mesh_add_vert(m, v3(r->co[v * 3], r->co[v * 3 + 1], r->co[v * 3 + 2]));
    for (int f = 0, l = 0; f < r->nfaces; l += (int)r->size[f], f++) mesh_add_face(m, r->loops + l, r->size[f]);
    for (int e = 0; e < r->nloose; e++) mesh_add_loose_edge(m, r->loose[e * 2], r->loose[e * 2 + 1]);
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void mt_select(Mesh* m, const uint32_t* sel, int n) {
    for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = false;
    for (int i = 0; i < n; i++) m->vsel[sel[i]] = true;
}

static vec3 mt_co(const float* co, uint32_t i) { return v3(co[i * 3], co[i * 3 + 1], co[i * 3 + 2]); }

// Every face of the reference has a face of m with the same corners (by position, any start and direction).
static int mt_faces_missing(const Mesh* m, int nf, const float* co, const uint32_t* size, const uint32_t* loops) {
    int missing = 0;
    for (int f = 0, l = 0; f < nf; l += (int)size[f], f++) {
        bool found = false;
        for (uint32_t g = 0; g < m->face_count && !found; g++) {
            if (m->face_size[g] != size[f]) continue;
            bool all = true;
            for (uint32_t i = 0; i < size[f] && all; i++) {
                vec3 p = mt_co(co, loops[l + i]);
                bool any = false;
                for (uint32_t k = 0; k < m->face_size[g] && !any; k++)
                    any = v3_len(v3_sub(m->co[m->loops[m->face_start[g] + k]], p)) < 1e-4f;
                all = any;
            }
            found = all;
        }
        missing += found ? 0 : 1;
    }
    return missing;
}

// The farthest reference vertex from any vertex of m.
static float mt_point_dist(const Mesh* m, int nv, const float* co) {
    float worst = 0.0f;
    for (int i = 0; i < nv; i++) {
        vec3 p = mt_co(co, (uint32_t)i);
        float best = 1e30f;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            float d = v3_len(v3_sub(m->co[v], p));
            if (d < best) best = d;
        }
        if (best > worst) worst = best;
    }
    return worst;
}

static void mt_hist(const Mesh* m, int hist[9]) {
    memset(hist, 0, sizeof(int) * 9);
    for (uint32_t f = 0; f < m->face_count; f++) hist[m->face_size[f] > 8 ? 8 : m->face_size[f]]++;
}

static uint32_t mt_selected(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) n += m->vsel[v] ? 1 : 0;
    return n;
}

static void test_mt_extrude_ref(void) {
    printf("\n== Extrudar (contra o Blender 5.1) ==\n");
    int cases = (int)(sizeof EX_CASE / sizeof EX_CASE[0]);
    vec3 move = v3(EX_MOVE[0], EX_MOVE[1], EX_MOVE[2]);
    for (int k = 0; k < cases; k++) {
        const ExCase* c = &EX_CASE[k];
        Mesh m = { 0 };
        mt_mesh(&m, &EX_MESH[c->mesh]);
        mt_select(&m, c->sel, c->nsel);
        vec3 n;
        ExtrudeResult r = mesh_extrude_mode(&m, c->mode, &n);
        for (uint32_t v = 0; v < m.vert_count; v++)
            if (m.vsel[v]) m.co[v] = v3_add(m.co[v], move);
        mesh_rebuild(&m);
        int hist[9];
        mt_hist(&m, hist);
        bool hist_ok = memcmp(hist, c->hist, sizeof hist) == 0;
        int missing = mt_faces_missing(&m, c->nf, c->co, c->size, c->loops);
        float pd = mt_point_dist(&m, c->nv, c->co);
        if (mt_verbose())
            printf("  %s: %u/%d vértices, %u/%d arestas, %u/%d faces, %u/%d soltas, %u/%d selecionados, dist %.2g, faltam %d\n",
                   c->name, m.vert_count, c->nv, m.edge_count + m.loose_count, c->ne, m.face_count, c->nf, m.loose_count,
                   c->nloose, mt_selected(&m), c->nsel_out, pd, missing);
        CHECK(r != EXTRUDE_NONE, "%s: extrudou", c->name);
        CHECK((int)m.vert_count == c->nv && (int)(m.edge_count + m.loose_count) == c->ne && (int)m.face_count == c->nf,
              "%s: %u vértices, %u arestas, %u faces (Blender %d, %d, %d)", c->name, m.vert_count,
              m.edge_count + m.loose_count, m.face_count, c->nv, c->ne, c->nf);
        CHECK((int)m.loose_count == c->nloose && hist_ok, "%s: %u arestas soltas (Blender %d), faces por tamanho %s", c->name,
              m.loose_count, c->nloose, hist_ok ? "iguais" : "diferentes");
        CHECK(pd < 1e-4f && missing == 0, "%s: vértices a %.2g e %d face(s) sem par no Blender", c->name, pd, missing);
        CHECK((int)mt_selected(&m) == c->nsel_out, "%s: %u selecionados (Blender %d)", c->name, mt_selected(&m), c->nsel_out);
        mesh_free(&m);
    }
}

// The center of the selected vertices' bounding box: Blender's transforms without a 3D view (the reference runs in
// the background) ignore the scene's pivot and use it (the app passes its pivot, Median Point by default).
static vec3 mt_bounds_center(const Mesh* m) {
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) lo = v3_min(lo, m->co[v]), hi = v3_max(hi, m->co[v]);
    return v3_scale(v3_add(lo, hi), 0.5f);
}

static void test_mt_ops_ref(void) {
    printf("\n== Suavizar, para esfera, empurrar/puxar e loop deslocado (contra o Blender 5.1) ==\n");
    int cases = (int)(sizeof EX_OP / sizeof EX_OP[0]);
    for (int k = 0; k < cases; k++) {
        const ExOpCase* c = &EX_OP[k];
        Mesh m = { 0 };
        mt_mesh(&m, &EX_MESH[c->mesh]);
        mt_select(&m, c->sel, c->nsel);
        if (strcmp(c->op, "offset") == 0) {
            uint32_t nv0 = m.vert_count;
            vec3* before = malloc(sizeof *before * nv0);
            memcpy(before, m.co, sizeof *before * nv0);
            uint32_t r = mesh_offset_edge_loops(&m, 0.25f, c->p[0] != 0.0f);
            int hist[9];
            mt_hist(&m, hist);
            bool hist_ok = memcmp(hist, c->hist, sizeof hist) == 0;
            CHECK(r > 0, "%s: cortou", c->name);
            CHECK((int)m.vert_count == c->nv && (int)(m.edge_count + m.loose_count) == c->ne && (int)m.face_count == c->nf &&
                      hist_ok,
                  "%s: %u vértices, %u arestas, %u faces (Blender %d, %d, %d), faces por tamanho %s", c->name, m.vert_count,
                  m.edge_count + m.loose_count, m.face_count, c->nv, c->ne, c->nf, hist_ok ? "iguais" : "diferentes");
            CHECK((int)mt_selected(&m) == c->nsel_out, "%s: %u selecionados (Blender %d)", c->name, mt_selected(&m),
                  c->nsel_out);
            // every new vertex sits a quarter along an old edge from one of its ends
            int off = 0;
            for (uint32_t v = 0; v < m.vert_count; v++) {
                bool old = false;
                for (uint32_t i = 0; i < nv0 && !old; i++) old = v3_len(v3_sub(m.co[v], before[i])) < 1e-5f;
                if (old) continue;
                bool on = false;
                for (uint32_t a = 0; a < nv0 && !on; a++)
                    for (uint32_t b = 0; b < nv0 && !on; b++) {
                        if (a == b) continue;
                        vec3 p = v3_add(before[a], v3_scale(v3_sub(before[b], before[a]), 0.25f));
                        on = v3_len(v3_sub(p, m.co[v])) < 1e-5f;
                    }
                off += on ? 0 : 1;
            }
            CHECK(off == 0, "%s: %d vértice(s) novo(s) fora de 1/4 de uma aresta", c->name, off);
            free(before);
            mesh_free(&m);
            continue;
        }
        VertXformParams p;
        int kind = strcmp(c->op, "smooth") == 0 ? VXF_SMOOTH : strcmp(c->op, "tosphere") == 0 ? VXF_TO_SPHERE : VXF_PUSH_PULL;
        vert_xform_params_default(&p, kind);
        p.value = c->p[0];
        p.repeat = (int)c->p[1];
        p.center = mt_bounds_center(&m);
        mesh_vert_xform(&m, &p);
        float worst = 0.0f;
        for (int v = 0; v < c->nv && v < (int)m.vert_count; v++) {
            float d = v3_len(v3_sub(m.co[v], mt_co(c->co, (uint32_t)v)));
            if (d > worst) worst = d;
        }
        CHECK((int)m.vert_count == c->nv && worst < 1e-4f, "%s: vértices a %.2g do Blender", c->name, worst);
        mesh_free(&m);
    }
}

static void mt_grid(Mesh* m, int side) {
    if (side <= 3) {
        mt_mesh(m, &EX_MESH[0]);
        return;
    }
    mesh_free(m);
    mesh_reset(m);
    for (int y = 0; y <= side; y++)
        for (int x = 0; x <= side; x++) mesh_add_vert(m, v3((float)x / side * 2 - 1, (float)y / side * 2 - 1, 0));
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            uint32_t a = (uint32_t)(y * (side + 1) + x);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)side + 1, a + (uint32_t)side + 1 };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void test_mt_xform_own(void) {
    printf("\n== Cisalhar, aleatorizar ==\n");
    Mesh m = { 0 };
    mt_grid(&m, 3);
    mesh_select_all(&m, true);
    VertXformParams p;
    vert_xform_params_default(&p, VXF_SHEAR);
    p.value = 0.5f;
    p.center = v3(0, 0, 0);
    p.shear_x = v3(1, 0, 0);
    p.shear_y = v3(0, 1, 0);
    vec3 before[16];
    memcpy(before, m.co, sizeof before);
    mesh_vert_xform(&m, &p);
    float worst = 0.0f;
    for (int v = 0; v < 16; v++) {
        vec3 e = v3(before[v].x + 0.5f * before[v].y, before[v].y, before[v].z);
        float d = v3_len(v3_sub(e, m.co[v]));
        if (d > worst) worst = d;
    }
    CHECK(worst < 1e-6f, "cisalhar: x += 0,5 y (erro %.2g)", worst);
    // Randomize: the same seed moves the same way, another seed elsewhere; uniform 1 = every move the full amount;
    // normal 1 on a flat grid = only along Z
    Mesh a = { 0 }, b = { 0 };
    mt_grid(&a, 3), mt_grid(&b, 3);
    mesh_select_all(&a, true), mesh_select_all(&b, true);
    vert_xform_params_default(&p, VXF_RANDOMIZE);
    p.value = 0.2f;
    p.seed = 7;
    mesh_vert_xform(&a, &p);
    mesh_vert_xform(&b, &p);
    bool same = memcmp(a.co, b.co, sizeof(vec3) * 16) == 0;
    float maxd = 0.0f;
    for (int v = 0; v < 16; v++) maxd = fmaxf(maxd, v3_len(v3_sub(a.co[v], before[v])));
    mt_grid(&b, 3), mesh_select_all(&b, true);
    p.seed = 8;
    mesh_vert_xform(&b, &p);
    bool differ = memcmp(a.co, b.co, sizeof(vec3) * 16) != 0;
    CHECK(same && differ && maxd <= 0.2f + 1e-6f, "aleatorizar: semente repete (%d), outra muda (%d), até 0,2 (%.3f)", same,
          differ, maxd);
    mt_grid(&b, 3), mesh_select_all(&b, true);
    p.seed = 3, p.uniform = 1.0f, p.normal = 1.0f;
    mesh_vert_xform(&b, &p);
    bool full = true;
    for (int v = 0; v < 16; v++) {
        vec3 d = v3_sub(b.co[v], before[v]);
        full = full && fabsf(v3_len(d) - 0.2f) < 1e-5f && fabsf(d.x) < 1e-5f && fabsf(d.y) < 1e-5f;
    }
    CHECK(full, "aleatorizar: uniforme 1 e normal 1 = 0,2 pela normal");
    mesh_free(&a), mesh_free(&b), mesh_free(&m);
}

static void test_mt_rip_polybuild(void) {
    printf("\n== Rasgar aresta e Poly Build ==\n");
    Mesh m = { 0 };
    // Rip Edge on a border vertex of the grid (index 1: x = -1/3, y = -1): the ray from below picks the border edge
    mt_grid(&m, 3);
    m.vsel[1] = true;
    vec3 c1 = m.co[1];
    uint32_t r = mesh_rip_edge(&m, v3(c1.x + 5.0f, c1.y - 0.01f, 10.0f), v3(0, 0, -1));
    int five = 0;
    for (uint32_t f = 0; f < m.face_count; f++) five += m.face_size[f] == 5;
    CHECK(r == 1 && m.vert_count == 17 && five == 1 && !m.vsel[1] && m.vsel[16] && v3_len(v3_sub(m.co[16], c1)) < 1e-6f,
          "rasgar aresta: um vértice novo no lugar, dentro da aresta da borda (%u vértices, %d face(s) de 5)", m.vert_count,
          five);
    // both ends of one selected edge: two new vertices on it, in order
    mt_grid(&m, 3);
    m.vsel[0] = m.vsel[1] = true;
    r = mesh_rip_edge(&m, v3(0, -5, 0), v3(0, 1, 0));
    int six = 0;
    for (uint32_t f = 0; f < m.face_count; f++) six += m.face_size[f] == 6;
    CHECK(r == 2 && m.vert_count == 18 && six == 1 && m.vsel[16] && m.vsel[17] && !m.vsel[0] && !m.vsel[1],
          "rasgar aresta: as duas pontas de uma aresta (%u vértices, %d face(s) de 6)", m.vert_count, six);
    // Poly Build: a triangle on a border edge; a quad at a corner vertex (two boundary edges); an edge from an inner
    // vertex; a lone vertex; a triangle's edge split (create quads); delete a face; dissolve a vertex
    mt_grid(&m, 3);
    uint32_t e = 0;
    while (e < m.edge_count && !(m.edges[e][0] == 0 && m.edges[e][1] == 1)) e++;
    uint32_t nv = mesh_polybuild_face_at(&m, POLYBUILD_EDGE, e, v3(-0.66f, -1.5f, 0), true);
    CHECK(m.face_count == 10 && m.face_size[9] == 3 && nv == 16 && m.vsel[16] && mt_selected(&m) == 1,
          "poly build: triângulo numa aresta da borda");
    vec3 tn = mesh_face_normal(&m, 9), qn = mesh_face_normal(&m, 0);
    CHECK(v3_dot(tn, qn) > 0.9f, "poly build: o triângulo tem a normal da vizinha");
    // the triangle's other edge: split, making it a quad
    uint32_t e2 = 0;
    for (e2 = 0; e2 < m.edge_count; e2++)
        if ((m.edges[e2][0] == 16 || m.edges[e2][1] == 16) && (m.edges[e2][0] == 0 || m.edges[e2][1] == 0)) break;
    mesh_polybuild_face_at(&m, POLYBUILD_EDGE, e2, v3(-0.9f, -1.3f, 0), true);
    CHECK(m.face_count == 10 && m.face_size[9] == 4 && m.vert_count == 18, "poly build: aresta de triângulo dividida (quad)");
    mt_grid(&m, 3);
    mesh_polybuild_face_at(&m, POLYBUILD_VERT, 15, v3(1.5f, 1.5f, 0), true); // the corner (1, 1)
    CHECK(m.face_count == 10 && m.face_size[9] == 4 && v3_dot(mesh_face_normal(&m, 9), mesh_face_normal(&m, 0)) > 0.9f,
          "poly build: quad no canto (duas arestas de borda)");
    mt_grid(&m, 3);
    mesh_polybuild_face_at(&m, POLYBUILD_VERT, 5, v3(0, 0, 1), true);
    CHECK(m.face_count == 9 && m.loose_count == 1 && m.vert_count == 17, "poly build: aresta nova num vértice interno");
    mesh_polybuild_face_at(&m, POLYBUILD_NONE, 0, v3(3, 3, 3), true);
    CHECK(m.vert_count == 18 && m.vsel[17] && mt_selected(&m) == 1, "poly build: vértice solto");
    mt_grid(&m, 3);
    mesh_polybuild_delete_at(&m, POLYBUILD_FACE, 4);
    CHECK(m.face_count == 8 && m.vert_count == 16, "poly build: apagar uma face (os vértices ficam)");
    mt_grid(&m, 3);
    mesh_polybuild_delete_at(&m, POLYBUILD_VERT, 5);
    CHECK(m.vert_count == 15 && m.face_count == 6, "poly build: dissolver um vértice interno (%u vértices, %u faces)",
          m.vert_count, m.face_count);
    mesh_free(&m);
}

static uint32_t mt_smooth_op(Mesh* m, const void* p) { return mesh_vert_xform(m, p); }
static uint32_t mt_offset_op(Mesh* m, const void* p) { return mesh_offset_edge_loops(m, *(const float*)p, false); }

static void test_mt_region(void) {
    printf("\n== Na região (Ajustar última operação) ==\n");
    // Smooth and Offset Edge Loops run on the faces around the selection give the whole mesh's result
    Mesh a = { 0 }, b = { 0 };
    mt_grid(&a, 40);
    mt_grid(&b, 40);
    for (uint32_t v = 0; v < a.vert_count; v++) a.vsel[v] = b.vsel[v] = fabsf(a.co[v].y) < 0.3f && a.co[v].x < 0.5f;
    VertXformParams p;
    vert_xform_params_default(&p, VXF_SMOOTH);
    p.repeat = 3;
    for (uint32_t v = 0; v < a.vert_count; v++) a.co[v].z = b.co[v].z = 0.1f * sinf(a.co[v].x * 9.0f) * cosf(a.co[v].y * 7.0f);
    mesh_rebuild(&a), mesh_rebuild(&b);
    mesh_vert_xform(&a, &p);
    mesh_op_local(&b, NULL, mt_smooth_op, &p);
    // the region's vertices come back after the kept ones: compare as point sets
    float worst = 0.0f;
    for (uint32_t v = 0; v < a.vert_count; v++) {
        float best = 1e30f;
        for (uint32_t w = 0; w < b.vert_count; w++) best = fminf(best, v3_len(v3_sub(a.co[v], b.co[w])));
        worst = fmaxf(worst, best);
    }
    CHECK(a.vert_count == b.vert_count && a.face_count == b.face_count && worst < 1e-6f,
          "suavizar na região = na malha inteira (%.2g)", worst);
    mesh_free(&a), mesh_free(&b);
}

static void test_mt_table(void) {
    printf("\n== Barra de ferramentas ==\n");
    // Blender 5.1's EDIT_MESH slots in order and each tool's widget (space_toolsystem_toolbar.py)
    static const struct { int tool, group, gizmo; } expect[] = {
        { MTOOL_EXTRUDE, 0, MTG_EXTRUDE }, { MTOOL_EXTRUDE_NORMALS, 0, MTG_HANDLE_NORMAL },
        { MTOOL_EXTRUDE_INDIV, 0, MTG_HANDLE_NORMAL }, { MTOOL_EXTRUDE_CURSOR, 0, MTG_NONE },
        { MTOOL_INSET, 1, MTG_HANDLE_FREE }, { MTOOL_BEVEL, 2, MTG_HANDLE_NORMAL }, { MTOOL_LOOPCUT, 3, MTG_EDGERING },
        { MTOOL_OFFSET_LOOP, 3, MTG_NONE }, { MTOOL_KNIFE, 4, MTG_NONE }, { MTOOL_BISECT, 4, MTG_NONE },
        { MTOOL_POLYBUILD, 5, MTG_ELEMENT }, { MTOOL_SPIN, 6, MTG_SPIN }, { MTOOL_SMOOTH, 7, MTG_HANDLE_NORMAL },
        { MTOOL_RANDOMIZE, 7, MTG_HANDLE_NORMAL }, { MTOOL_EDGE_SLIDE, 8, MTG_HANDLE_NORMAL },
        { MTOOL_VERT_SLIDE, 8, MTG_HANDLE_FREE }, { MTOOL_SHRINK, 9, MTG_HANDLE_NORMAL },
        { MTOOL_PUSH_PULL, 9, MTG_HANDLE_NORMAL }, { MTOOL_SHEAR, 10, MTG_SHEAR }, { MTOOL_TO_SPHERE, 10, MTG_NONE },
        { MTOOL_RIP_REGION, 11, MTG_HANDLE_FREE }, { MTOOL_RIP_EDGE, 11, MTG_HANDLE_FREE },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof expect / sizeof expect[0]; i++) {
        const MeshToolInfo* t = mesh_tool_info(expect[i].tool);
        if (!t || t->group != expect[i].group || t->gizmo != expect[i].gizmo || !t->label || !t->tip || t->icon <= 0) bad++;
    }
    CHECK(bad == 0 && mesh_tool_info(MTOOL_NONE) == NULL && mesh_tool_info(MTOOL_COUNT) == NULL &&
              (int)(sizeof expect / sizeof expect[0]) == MTOOL_RIP_EDGE, // Blender's; MR-C's after them (test_mrcorte.c)
          "as %d ferramentas nos grupos e com os gizmos do Blender (%d diferentes)", (int)MTOOL_RIP_EDGE, bad);
}

// The modeling bar (revisão da modelagem, MR-B): one Edit Mode bar by categories, without repeats, each tool in one
// slot only, categories in order and contiguous, every tool with a name, a tip and how to use it; the Object Mode group
// likewise; and the modeling pie's shortcut free of conflicts.
static void test_edit_toolbar_layout(void) {
    printf("\n== Barra única de modelagem ==\n");
    int n = edit_toolbar_count(), slots = edit_toolbar_slot_count();
    CHECK(slots <= ET_SLOT_MAX && n > 0 && object_toolbar_count() > 0, "%d ferramentas em %d botões (máximo %d)", n, slots, ET_SLOT_MAX);
    // every MeshTool once, nothing twice (the same operator, modal, merge variant or label)
    int seen_tool[MTOOL_COUNT] = { 0 }, dups = 0, no_text = 0, bad_slot = 0;
    for (int i = 0; i < n; i++) {
        const EditToolEntry* e = edit_toolbar_entry(i);
        if (e->kind == ET_TOOL && e->what > MTOOL_NONE && e->what < MTOOL_COUNT) seen_tool[e->what]++;
        for (int j = 0; j < i; j++) {
            const EditToolEntry* f = edit_toolbar_entry(j);
            bool same = (e->kind == f->kind && e->what == f->what) || strcmp(edit_toolbar_label(e), edit_toolbar_label(f)) == 0;
            if (same) {
                dups++;
                printf("    repetida: %s / %s\n", edit_toolbar_label(f), edit_toolbar_label(e));
            }
        }
        // the old two bars had Bevel, Inset, Loop Cut and Knife twice: as a tool and as an operator / modal
        if ((e->kind == ET_OP && (e->what == HSOP_BEVEL || e->what == HSOP_INSET || e->what == HSOP_LOOPCUT || e->what == HSOP_KNIFE)) ||
            (e->kind == ET_MODAL && (e->what == HSM_BEVEL || e->what == HSM_INSET || e->what == HSM_LOOPCUT || e->what == HSM_KNIFE))) {
            dups++;
            printf("    repetida como operador: %s\n", edit_toolbar_label(e));
        }
        if (!edit_toolbar_label(e)[0] || !e->tip || !e->tip[0] || !e->howto || !e->howto[0] || edit_toolbar_icon(e) <= 0) no_text++;
        if (e->slot < 0 || e->slot >= slots || edit_toolbar_slot_object(e->slot)) bad_slot++;
        if (e->action >= KM_ACTION_COUNT) bad_slot++;
    }
    int missing = 0;
    for (int t = MTOOL_NONE + 1; t < MTOOL_COUNT; t++)
        if (seen_tool[t] != 1) missing++, printf("    ferramenta %d aparece %d vez(es)\n", t, seen_tool[t]);
    CHECK(dups == 0, "nenhuma ferramenta repetida na barra (%d)", dups);
    CHECK(missing == 0, "cada ferramenta de malha (%d) num botão só (%d fora)", MTOOL_COUNT - 1, missing);
    CHECK(no_text == 0 && bad_slot == 0, "cada uma com nome, ícone, o que faz e como usar (%d sem); botões válidos (%d ruins)", no_text, bad_slot);
    // the old hard surface strip's tools are in the one bar now
    static const int hs_ops[] = { HSOP_BRIDGE, HSOP_GRID_FILL, HSOP_POKE, HSOP_SUBDIVIDE, HSOP_DISSOLVE_LIMITED, HSOP_LT_CIRCLE,
                                  HSOP_EDGE_FLOW };
    int found = 0;
    for (size_t k = 0; k < sizeof hs_ops / sizeof hs_ops[0]; k++)
        for (int i = 0; i < n; i++) found += edit_toolbar_entry(i)->kind == ET_OP && edit_toolbar_entry(i)->what == hs_ops[k];
    int crease = 0, merge = 0;
    for (int i = 0; i < n; i++) {
        const EditToolEntry* e = edit_toolbar_entry(i);
        crease += e->kind == ET_MODAL && (e->what == HSM_CREASE || e->what == HSM_BWEIGHT);
        merge += e->kind == ET_MERGE;
    }
    CHECK(found == (int)(sizeof hs_ops / sizeof hs_ops[0]) && crease == 2 && merge == 3, // Target Weld is a tool of its own now (MR-C: Fechar e costurar)
          "as ferramentas da antiga barra hard surface estão na barra única (%d operadores, %d de arestas, %d de mesclar)", found, crease,
          merge);
    // slots: each with tools, all of one category, categories in the bar's order and never split
    int empty = 0, order = 0, mixed = 0, last_cat = -1, cats_seen = 0;
    bool cat_done[ETC_COUNT] = { false };
    for (int s = 0; s < slots; s++) {
        bool object = edit_toolbar_slot_object(s);
        int cat = edit_toolbar_slot_category(s), count = 0;
        int tn = object ? object_toolbar_count() : n;
        for (int i = 0; i < tn; i++) {
            const EditToolEntry* e = object ? object_toolbar_entry(i) : edit_toolbar_entry(i);
            if (e->slot == s) count++;
        }
        if (!count || edit_toolbar_slot_first(s) < 0) empty++;
        if (cat != last_cat) {
            if (cat < 0 || cat >= ETC_COUNT || cat_done[cat] || cat < last_cat) order++;
            if (last_cat >= 0) cat_done[last_cat] = true;
            cats_seen++;
            last_cat = cat;
        }
        if (cat < 0 || cat >= ETC_COUNT || object != (cat >= ETC_EDIT_COUNT) || !edit_toolbar_category_name(cat)[0]) mixed++;
    }
    CHECK(empty == 0 && order == 0 && mixed == 0 && cats_seen == ETC_COUNT,
          "%d categorias em ordem, sem botão vazio (%d), sem categoria partida (%d) ou misturada (%d)", cats_seen, empty, order, mixed);
    // the frequent tools are their slot's button; the rare ones wait in the flyouts
    static const int first_tools[] = { MTOOL_EXTRUDE, MTOOL_INSET, MTOOL_LOOPCUT, MTOOL_KNIFE, MTOOL_BEVEL, MTOOL_SMOOTH,
                                       MTOOL_POLYBUILD };
    int not_first = 0;
    for (size_t k = 0; k < sizeof first_tools / sizeof first_tools[0]; k++) {
        int e = edit_toolbar_find_tool(first_tools[k]);
        if (e < 0 || edit_toolbar_slot_first(edit_toolbar_entry(e)->slot) != e) not_first++;
    }
    CHECK(not_first == 0 && slots - 3 < n, "as frequentes à vista, as raras no flyout: %d botões para %d ferramentas (%d fora do lugar)",
          slots - 3, n, not_first);
    // Object Mode: booleans, the drawn cut, the quick modifiers and joining, nothing twice
    int on = object_toolbar_count(), odups = 0, otext = 0;
    for (int i = 0; i < on; i++) {
        const EditToolEntry* e = object_toolbar_entry(i);
        for (int j = 0; j < i; j++) odups += object_toolbar_entry(j)->kind == e->kind && object_toolbar_entry(j)->what == e->what;
        if (!e->label || !e->tip || !e->howto || e->icon <= 0 || !edit_toolbar_slot_object(e->slot)) otext++;
    }
    CHECK(odups == 0 && otext == 0, "Modo Objeto: %d ferramentas sem repetir (%d) e com dica (%d sem)", on, odups, otext);
    CHECK(edit_toolbar_object_default(0) && edit_toolbar_object_default(5) && edit_toolbar_object_default(7) &&
              !edit_toolbar_object_default(3) && !edit_toolbar_object_default(9),
          "o grupo Modelagem aparece em Layout, Hard Surface e Retopo; nas outras abas pelo menu Vista");
    // the modeling pie's shortcut: Shift+Q, free in the factory keymap
    Keymap km;
    keymap_default(&km);
    char chord[32] = "";
    keymap_display_chord(km.chord[KM_MESH_PIE][0], chord, sizeof chord);
    CHECK(keymap_conflict(&km, KM_MESH_PIE, 0, NULL) < 0 && strcmp(chord, "Shift+Q") == 0, "pizza de modelagem em %s, sem conflito", chord);
}

static void bench_meshtools(int side) {
    Mesh m = { 0 };
    mt_grid(&m, side);
    printf("grade %dx%d: %u vértices, %u faces\n", side, side, m.vert_count, m.face_count);
    mesh_select_all(&m, true);
    VertXformParams p;
    vert_xform_params_default(&p, VXF_SMOOTH);
    double t0 = tl_time_seconds();
    mesh_vert_xform(&m, &p);
    printf("suavizar tudo: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    vert_xform_params_default(&p, VXF_TO_SPHERE);
    p.value = 0.5f;
    t0 = tl_time_seconds();
    mesh_vert_xform(&m, &p);
    printf("para esfera tudo: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    // extrude the vertices of one row (loose edges), then a block of faces as a region
    mt_grid(&m, side);
    for (uint32_t v = 0; v < (uint32_t)side; v++) m.vsel[v * 3 % m.vert_count] = true;
    vec3 n;
    t0 = tl_time_seconds();
    mesh_extrude_mode(&m, SELECT_VERTEX, &n);
    printf("extrudar %d vértices soltos: %.1f ms\n", side, (tl_time_seconds() - t0) * 1000.0);
    mt_grid(&m, side);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = m.co[v].x < 0.0f && m.co[v].y < 0.0f;
    t0 = tl_time_seconds();
    mesh_extrude_mode(&m, SELECT_FACE, &n);
    printf("extrudar 1/4 das faces: %.1f ms (%u faces)\n", (tl_time_seconds() - t0) * 1000.0, m.face_count);
    mt_grid(&m, side);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = fabsf(m.co[v].y) < 0.5f / side;
    t0 = tl_time_seconds();
    uint32_t r = mesh_offset_edge_loops(&m, 0.3f, false);
    printf("loop deslocado (uma linha de %d arestas): %.1f ms (%u)\n", side, (tl_time_seconds() - t0) * 1000.0, r);
    // what the app runs: the operator on the faces around the selection (mesh_local), then the whole mesh's rebuild
    mt_grid(&m, side);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = fabsf(m.co[v].y) < 0.5f / side;
    float f = 0.3f;
    t0 = tl_time_seconds();
    r = mesh_op_local(&m, NULL, mt_offset_op, &f);
    printf("loop deslocado na região: %.1f ms (%u)\n", (tl_time_seconds() - t0) * 1000.0, r);
    mt_grid(&m, side);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = v3_len(m.co[v]) < 0.3f;
    vert_xform_params_default(&p, VXF_SMOOTH);
    t0 = tl_time_seconds();
    r = mesh_op_local(&m, NULL, mt_smooth_op, &p);
    printf("suavizar %u vértices na região: %.1f ms\n", r, (tl_time_seconds() - t0) * 1000.0);
    mesh_free(&m);
}

static void test_meshtools_all(void) {
    test_mt_extrude_ref();
    test_mt_ops_ref();
    test_mt_xform_own();
    test_mt_rip_polybuild();
    test_mt_region();
    test_mt_table();
    test_edit_toolbar_layout();
}

static int test_meshtools_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-meshtools") == 0) {
        bench_meshtools(argc > 2 ? atoi(argv[2]) : 1000);
        return 0;
    }
    test_meshtools_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
