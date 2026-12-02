// Modeling tests (tlender_tests modeling; included by test_core.c): the Weighted Normal against Blender 5.1's
// modifier (tests/wnormal_ref.inc, from tools/wnormal_ref.py), edge loops / rings / face loops and the Select Loops
// operators against Blender (tests/loopsel_ref.inc, from tools/loopsel_ref.py), adding and removing the UV map, seams,
// and .tlend v21. Modes: modeling (all), wnormal, loopsel, uvmap.
#include "io_obj.h"
#include "uv_edit.h"

typedef struct WnRefCase {
    const char* name;
    int nverts, nfaces, nloops, nsharp, smooth, mode, weight;
    float thresh;
    int keep_sharp, face_influence;
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
    const uint32_t* sharp; // vertex pairs
    const uint8_t* strength; // per face, MeshFaceStrength (NULL: none)
    const float* nrm;        // per corner
} WnRefCase;

#include "wnormal_ref.inc"

// A mesh from flat arrays (faces in order), rebuilt.
static void md_mesh(Mesh* m, const float* co, int nv, const uint32_t* size, int nf, const uint32_t* loops) {
    mesh_reset(m);
    for (int v = 0; v < nv; v++) mesh_add_vert(m, v3(co[v * 3], co[v * 3 + 1], co[v * 3 + 2]));
    for (int f = 0, l = 0; f < nf; l += (int)size[f], f++) mesh_add_face(m, loops + l, size[f]);
    mesh_rebuild(m);
}

static void md_ref_mesh(Mesh* m, const WnRefCase* c) {
    md_mesh(m, c->co, c->nverts, c->size, c->nfaces, c->loops);
    if (c->nsharp) mesh_set_sharp_pairs(m, (const uint32_t(*)[2])c->sharp, (uint32_t)c->nsharp, true);
    for (int f = 0; c->strength && f < c->nfaces; f++) mesh_set_face_strength(m, (uint32_t)f, (MeshFaceStrength)c->strength[f]);
    mesh_set_smooth(m, c->smooth != 0);
}

// Largest angle (degrees) between the corner normals and the reference.
static float md_worst_deg(const Mesh* m, const float* want) {
    vec3* n = malloc(sizeof *n * m->loop_count);
    mesh_corner_normals(m, n);
    float worst = 0.0f;
    for (uint32_t l = 0; l < m->loop_count; l++) {
        float d = v3_dot(v3_norm(n[l]), v3_norm(v3(want[l * 3], want[l * 3 + 1], want[l * 3 + 2])));
        float deg = acosf(d > 1.0f ? 1.0f : d < -1.0f ? -1.0f : d) * 180.0f / TL_PI;
        worst = deg > worst ? deg : worst;
    }
    free(n);
    return worst;
}

// Largest angle (degrees) between the corner normals of two meshes with the same corners.
static float md_worst_deg_mesh(const Mesh* a, const Mesh* b) {
    if (a->loop_count != b->loop_count) return 180.0f;
    float* want = malloc(sizeof(float) * 3 * b->loop_count);
    vec3* n = malloc(sizeof *n * b->loop_count);
    mesh_corner_normals(b, n);
    for (uint32_t l = 0; l < b->loop_count; l++) want[l * 3] = n[l].x, want[l * 3 + 1] = n[l].y, want[l * 3 + 2] = n[l].z;
    float d = md_worst_deg(a, want);
    free(want);
    free(n);
    return d;
}

static void test_wnormal_blender(void) {
    printf("Weighted Normal: normais contra o modificador do Blender 5.1\n");
    for (size_t k = 0; k < sizeof WN_REF / sizeof WN_REF[0]; k++) {
        const WnRefCase* c = &WN_REF[k];
        static Mesh m;
        md_ref_mesh(&m, c);
        MeshWeightedNormal wn;
        mesh_wnormal_defaults(&wn);
        wn.on = true;
        wn.mode = (uint8_t)c->mode;
        wn.weight = c->weight;
        wn.thresh = c->thresh;
        wn.keep_sharp = c->keep_sharp != 0;
        wn.face_influence = c->face_influence != 0;
        mesh_set_wnormal(&m, &wn);
        float deg = md_worst_deg(&m, c->nrm);
        CHECK((int)m.loop_count == c->nloops && deg < 0.05f, "%s: desvio máximo %.4f graus (%u cantos)", c->name, deg,
              m.loop_count);
        // the deformed copy (mesh_copy + mesh_update_positions) keeps it
        static Mesh cp;
        mesh_copy(&cp, &m);
        float dc = md_worst_deg(&cp, c->nrm);
        if (k == 0) CHECK(cp.wn.on && dc < 0.05f, "cópia da malha mantém o Weighted Normal (%.4f graus)", dc);
        mesh_free(&cp);
        mesh_free(&m);
    }
}

typedef struct LsMesh {
    const char* name;
    int nverts, nfaces;
    const float* co;
    const uint32_t* size;
    const uint32_t* loops;
} LsMesh;
typedef struct LsCase {
    int mesh;
    uint32_t start[2];
    int nloop, nring, ninner;
    const uint32_t *loop, *ring, *inner; // vertex pairs, pairs, faces
} LsCase;
typedef struct LsRegion {
    int mesh, nfaces, nedges;
    const uint32_t *faces, *edges;
} LsRegion;

#include "loopsel_ref.inc"

static uint32_t md_find_edge(const Mesh* m, uint32_t a, uint32_t b) {
    for (uint32_t e = 0; e < m->edge_count; e++)
        if ((m->edges[e][0] == a && m->edges[e][1] == b) || (m->edges[e][0] == b && m->edges[e][1] == a)) return e;
    return UINT32_MAX;
}

// The walk (mark per edge) equals the reference pairs.
static bool md_same_edges(const Mesh* m, const uint8_t* mark, const uint32_t* pairs, int n) {
    int count = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) count += mark[e] ? 1 : 0;
    if (count != n) return false;
    for (int i = 0; i < n; i++) {
        uint32_t e = md_find_edge(m, pairs[i * 2], pairs[i * 2 + 1]);
        if (e == UINT32_MAX || !mark[e]) return false;
    }
    return true;
}

// The selection lives on the vertices: the edges (faces) of the reference compare as the edges (faces) whose vertices
// are all selected, from the vertices of the reference's edges (faces).
static void md_select_pairs(Mesh* m, const uint32_t* pairs, int n) {
    mesh_select_all(m, false);
    for (int i = 0; i < n * 2; i++) m->vsel[pairs[i]] = true;
}
static bool md_closure_matches_edges(Mesh* m, const uint32_t* pairs, int n) {
    // the edges a vertex selection of these pairs shows equal these pairs
    md_select_pairs(m, pairs, n);
    int count = (int)mesh_selected_edge_count(m);
    return count == n;
}
static bool md_same_faces_closure(Mesh* m, const uint32_t* faces, int n) {
    // the selected faces equal the faces whose vertices are all among the reference faces' vertices
    bool* want = calloc(m->vert_count, 1);
    for (int i = 0; i < n; i++)
        for (uint32_t k = 0; k < m->face_size[faces[i]]; k++) want[m->loops[m->face_start[faces[i]] + k]] = true;
    bool ok = true;
    for (uint32_t f = 0; f < m->face_count && ok; f++) {
        bool all = true;
        for (uint32_t k = 0; k < m->face_size[f]; k++) all = all && want[m->loops[m->face_start[f] + k]];
        ok = mesh_face_selected(m, f) == all;
    }
    free(want);
    return ok;
}

static void test_loopsel_blender(void) {
    printf("seleção de loops: edge loop, edge ring e Select Loops contra o Blender 5.1\n");
    int nm = (int)(sizeof LS_MESH / sizeof LS_MESH[0]);
    for (int k = 0; k < nm; k++) {
        const LsMesh* r = &LS_MESH[k];
        static Mesh m;
        md_mesh(&m, r->co, r->nverts, r->size, r->nfaces, r->loops);
        int loops_ok = 0, rings_ok = 0, inner_ok = 0, inner_n = 0, total = 0;
        char bad[256] = "";
        uint8_t* mark = calloc(m.edge_count + m.face_count + 1, 1);
        for (size_t c = 0; c < sizeof LS_CASE / sizeof LS_CASE[0]; c++) {
            const LsCase* lc = &LS_CASE[c];
            if (lc->mesh != k) continue;
            total++;
            uint32_t e = md_find_edge(&m, lc->start[0], lc->start[1]);
            memset(mark, 0, m.edge_count + m.face_count + 1);
            mesh_walk_edge_loop(&m, e, mark);
            if (md_same_edges(&m, mark, lc->loop, lc->nloop)) loops_ok++;
            else if (strlen(bad) < 200) snprintf(bad + strlen(bad), sizeof bad - strlen(bad), " loop %u-%u", lc->start[0], lc->start[1]);
            memset(mark, 0, m.edge_count + m.face_count + 1);
            mesh_walk_edge_ring(&m, e, mark);
            if (md_same_edges(&m, mark, lc->ring, lc->nring)) rings_ok++;
            else if (strlen(bad) < 200) snprintf(bad + strlen(bad), sizeof bad - strlen(bad), " ring %u-%u", lc->start[0], lc->start[1]);
            // Inner-Region from the loop (when the vertex selection shows exactly the loop's edges)
            if (md_closure_matches_edges(&m, lc->loop, lc->nloop)) {
                inner_n++;
                mesh_select_loop_inner_region(&m, false);
                if (md_same_faces_closure(&m, lc->inner, lc->ninner)) inner_ok++;
                else if (strlen(bad) < 200) snprintf(bad + strlen(bad), sizeof bad - strlen(bad), " inner %u-%u", lc->start[0], lc->start[1]);
            }
        }
        CHECK(loops_ok == total && rings_ok == total && inner_ok == inner_n,
              "%s: loops %d/%d, rings %d/%d, inner-region %d/%d iguais ao Blender%s", r->name, loops_ok, total, rings_ok,
              total, inner_ok, inner_n, bad);
        // Select Boundary Loop from face regions
        for (size_t c = 0; c < sizeof LS_REGION / sizeof LS_REGION[0]; c++) {
            const LsRegion* rg = &LS_REGION[c];
            if (rg->mesh != k) continue;
            mesh_select_all(&m, false);
            for (int i = 0; i < rg->nfaces; i++) mesh_select_face(&m, rg->faces[i], true);
            uint32_t nsel = 0;
            for (uint32_t f = 0; f < m.face_count; f++) nsel += mesh_face_selected(&m, f) ? 1 : 0;
            if ((int)nsel != rg->nfaces) continue; // the vertices also select other faces: not comparable
            mesh_select_boundary_loop(&m);
            // compare against the vertex closure of Blender's edges
            bool* want = calloc(m.vert_count, 1);
            for (int i = 0; i < rg->nedges * 2; i++) want[rg->edges[i]] = true;
            bool ok = true;
            for (uint32_t v = 0; v < m.vert_count; v++) ok = ok && m.vsel[v] == want[v];
            free(want);
            CHECK(ok, "%s: Select Boundary Loop de %d faces igual ao Blender (%d arestas)", r->name, rg->nfaces, rg->nedges);
        }
        free(mark);
        mesh_free(&m);
    }
}

// Alt+click / Shift+Alt / Ctrl+Alt on a grid, the face loop, the boundary cycle.
static void test_loopsel_click(void) {
    printf("seleção de loops: clique (Alt, Shift+Alt, Ctrl+Alt, modo face, ciclo da borda)\n");
    const LsMesh* g = &LS_MESH[0]; // the 7 x 6 grid: vertex i at column i % 8, row i / 8
    static Mesh m;
    md_mesh(&m, g->co, g->nverts, g->size, g->nfaces, g->loops);
    uint32_t inner = md_find_edge(&m, 9, 10); // a horizontal edge in the second row
    mesh_select_all(&m, true);
    mesh_select_loop_click(&m, inner, SELECT_EDGE, false, LOOPSEL_SET);
    bool row = true;
    for (uint32_t v = 0; v < m.vert_count; v++) row = row && m.vsel[v] == (v / 8 == 1);
    CHECK(row, "Alt+clique: a fileira inteira de arestas, o resto desmarcado");
    uint32_t other = md_find_edge(&m, 25, 26);
    mesh_select_loop_click(&m, other, SELECT_EDGE, false, LOOPSEL_TOGGLE);
    bool two = true;
    for (uint32_t v = 0; v < m.vert_count; v++) two = two && m.vsel[v] == (v / 8 == 1 || v / 8 == 3);
    CHECK(two, "Shift+Alt+clique soma o loop");
    mesh_select_loop_click(&m, other, SELECT_EDGE, false, LOOPSEL_TOGGLE);
    bool back = true;
    for (uint32_t v = 0; v < m.vert_count; v++) back = back && m.vsel[v] == (v / 8 == 1);
    CHECK(back, "Shift+Alt+clique num loop selecionado o tira");
    // Ctrl+Alt: the ring of a horizontal edge = the vertical column of edges between columns 1 and 2
    mesh_select_loop_click(&m, inner, SELECT_VERTEX, true, LOOPSEL_SET);
    bool ring = true;
    for (uint32_t v = 0; v < m.vert_count; v++) ring = ring && m.vsel[v] == (v % 8 == 1 || v % 8 == 2);
    CHECK(ring, "Ctrl+Alt+clique: o edge ring");
    // face mode: the faces across the edge, column 1
    mesh_select_loop_click(&m, inner, SELECT_FACE, false, LOOPSEL_SET);
    uint32_t nf = 0;
    bool col = true;
    for (uint32_t f = 0; f < m.face_count; f++) {
        bool sel = mesh_face_selected(&m, f);
        nf += sel;
        col = col && sel == (f % 7 == 1);
    }
    CHECK(col && nf == 6, "modo face: Alt+clique seleciona o loop de faces (%u faces)", nf);
    // a boundary edge: its side, then the whole boundary, then the side again
    uint32_t border = md_find_edge(&m, 1, 2);
    mesh_select_loop_click(&m, border, SELECT_EDGE, false, LOOPSEL_SET);
    uint32_t a = mesh_selected_vert_count(&m);
    mesh_select_loop_click(&m, border, SELECT_EDGE, false, LOOPSEL_SET);
    uint32_t b = mesh_selected_vert_count(&m);
    mesh_select_loop_click(&m, border, SELECT_EDGE, false, LOOPSEL_SET);
    uint32_t c = mesh_selected_vert_count(&m);
    CHECK(a == 8 && b == 26 && c == 8, "borda: o lado (%u vértices), de novo a borda inteira (%u), de novo o lado (%u)", a, b, c);
    mesh_free(&m);
}

// Weighted Normal on the deformed mesh, Face Strength operator, the render's corner normals.
static void test_wnormal_use(void) {
    printf("Weighted Normal: força das faces, render e malha movida\n");
    static Scene s;
    scene_init_default(&s);
    int cube = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    Mesh* m = &s.meshes[s.objects[cube].mesh];
    mesh_select_all(m, false);
    m->vsel[0] = true; // no face selected: nothing changes
    CHECK(mesh_set_face_strength_selected(m, MESH_STRENGTH_STRONG) == 0, "força sem faces selecionadas: nada");
    mesh_select_face(m, 0, true);
    CHECK(mesh_set_face_strength_selected(m, MESH_STRENGTH_STRONG) == 1 && mesh_face_strength(m, 0) == MESH_STRENGTH_STRONG &&
              mesh_face_strength(m, 1) == MESH_STRENGTH_MEDIUM && !mesh_face_smooth(m, 0),
          "força da face (forte na face 0), sem mexer no sombreamento");
    MeshWeightedNormal wn;
    mesh_wnormal_defaults(&wn);
    wn.on = true;
    wn.face_influence = true;
    mesh_set_wnormal(m, &wn);
    vec3* n = malloc(sizeof *n * m->loop_count);
    mesh_corner_normals(m, n);
    vec3 f0 = mesh_face_normal(m, 0);
    bool strong = true;
    for (uint32_t k = 0; k < m->face_size[0]; k++) strong = strong && v3_dot(n[m->face_start[0] + k], f0) > 0.9999f;
    CHECK(strong, "influência da face: os cantos dos vértices da face forte seguem só ela");
    // the render takes the corner normals of a flat mesh with Weighted Normal (smooth in the kernel)
    RenderScene rs;
    char err[256] = "";
    bool built = render_scene_build(&s, &rs, err, sizeof err);
    CHECK(built, "render: %s", err);
    if (built) {
        uint32_t custom = 0;
        for (uint32_t t = 0; t < rs.ntris; t++) {
            const float* a = rs.tri_attr + (size_t)t * RENDER_TRI_ATTR;
            vec3 n0 = v3(a[0], a[1], a[2]), n1 = v3(a[3], a[4], a[5]);
            custom += v3_dot(n0, n1) < 0.9999f;
        }
        CHECK(custom > 0, "render: triângulos com as normais por canto do Weighted Normal (%u)", custom);
        render_scene_free(&rs);
    }
    // moving the vertices (as the Armature deformation does) recomputes it
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].z *= 3.0f;
    mesh_update_positions(m);
    mesh_corner_normals(m, n);
    MeshWeightedNormal off = m->wn;
    off.on = false;
    static Mesh plain;
    mesh_copy(&plain, m);
    mesh_set_wnormal(&plain, &off);
    vec3* p = malloc(sizeof *p * m->loop_count);
    mesh_corner_normals(&plain, p);
    float worst = 0.0f;
    for (uint32_t l = 0; l < m->loop_count; l++) worst = fmaxf(worst, v3_len(v3_sub(n[l], p[l])));
    CHECK(worst > 0.1f && m->wn.on, "malha esticada: o Weighted Normal acompanha as posições novas");
    CHECK(memcmp(plain.rverts, m->rverts, sizeof *m->rverts * m->rvert_count) != 0, "desligar volta às normais facetadas");
    free(n);
    free(p);
    mesh_free(&plain);
    scene_clear(&s);
}

static bool md_file_has(const char* path, const char* text) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (!found && fgets(line, sizeof line, f)) found = strstr(line, text) != NULL;
    fclose(f);
    return found;
}

static void test_uvmap(void) {
    printf("mapa UV: adicionar, remover, seams no Editor de UV, exportadores\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    CHECK(mesh_has_uv(m) && strcmp(mesh_uv_name(m), "UVMap") == 0, "primitiva com o mapa UVMap");
    m->lflag[0] |= MESH_LOOP_UV_PIN | MESH_LOOP_UV_SELECT;
    uint32_t rev = m->uv_revision;
    CHECK(mesh_uv_map_remove(m) && !mesh_has_uv(m) && m->uv_revision != rev && !mesh_uv_map_remove(m),
          "remover: sem mapa (remover de novo não faz nada)");
    bool zero = true;
    for (uint32_t l = 0; l < m->loop_count; l++) zero = zero && m->uv[l][0] == 0.0f && m->uv[l][1] == 0.0f && m->lflag[l] == 0;
    CHECK(zero, "remover: UVs zeradas, pins e seleção de UV limpos");
    static Mesh cp;
    mesh_copy(&cp, m);
    CHECK(!mesh_has_uv(&cp), "cópia (desfazer, malha deformada) sem mapa");
    mesh_free(&cp);
    // exporters write no UVs
    IoExportOptions eo;
    io_export_options_default(&eo);
    eo.animation = false; // one file, not one per frame
    IoReport rep;
    char err[256] = "";
    const char* obj = "tlender_test_nouv.obj";
    CHECK(obj_export_file(&s, obj, &eo, &rep, err, sizeof err) && !md_file_has(obj, "vt "), "OBJ sem mapa: nenhuma linha vt");
    tl_remove_file(obj);
    tl_remove_file("tlender_test_nouv.mtl");
    CHECK(mesh_uv_map_add(m, NULL) && mesh_has_uv(m) && !mesh_uv_map_add(m, NULL), "adicionar de novo");
    bool square = true;
    for (uint32_t f = 0; f < m->face_count; f++) {
        static const float sq[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        for (uint32_t k = 0; k < 4; k++)
            square = square && m->uv[m->face_start[f] + k][0] == sq[k][0] && m->uv[m->face_start[f] + k][1] == sq[k][1];
    }
    CHECK(square, "adicionar: cada face no quadrado inteiro (como o Blender)");
    bool ex2 = obj_export_file(&s, obj, &eo, &rep, err, sizeof err);
    CHECK(ex2 && md_file_has(obj, "vt "), "OBJ com mapa: linhas vt (%s, %d objetos, %d faces)", ex2 ? "" : err, rep.objects, rep.faces);
    tl_remove_file(obj);
    tl_remove_file("tlender_test_nouv.mtl");
    // UV Editor: Mark Seam on the edges of the selected UV corners
    for (uint32_t l = 0; l < m->loop_count; l++) m->lflag[l] = 0;
    for (uint32_t k = 0; k < 4; k++) m->lflag[m->face_start[2] + k] |= MESH_LOOP_UV_SELECT;
    CHECK(uvedit_mark_seams(m, NULL, true) == 4 && mesh_seam_count(m) == 4, "Editor de UV: Marcar seam nas 4 arestas da face");
    CHECK(uvedit_mark_seams(m, NULL, true) == 0, "marcar de novo: nada muda");
    m->lflag[m->face_start[2]] &= (uint8_t)~MESH_LOOP_UV_SELECT; // 3 corners: the 2 edges between them
    CHECK(uvedit_mark_seams(m, NULL, false) == 2 && mesh_seam_count(m) == 2, "Limpar seam só nas arestas com os dois cantos");
    // Edit Mode: Mark / Clear Seam on the selected edges (the U menu and the context menu)
    mesh_select_all(m, true);
    CHECK(mesh_mark_seams(m, true) == m->edge_count - 2 && mesh_mark_seams(m, false) == m->edge_count, "Modo Edição: marcar e limpar");
    scene_clear(&s);
}

static void test_modeling_file(void) {
    printf("modelagem: .tlend v21 e .blend (Weighted Normal, força das faces, mapa UV)\n");
    static Scene a, b;
    scene_init_empty(&a);
    int c1 = scene_add_primitive(&a, PRIM_CUBE, v3(0, 0, 0));
    int c2 = scene_add_primitive(&a, PRIM_CYLINDER, v3(3, 0, 0));
    int c3 = scene_add_primitive(&a, PRIM_UV_SPHERE, v3(-3, 0, 0));
    Mesh* m1 = &a.meshes[a.objects[c1].mesh];
    mesh_set_face_strength(m1, 1, MESH_STRENGTH_STRONG);
    mesh_set_face_strength(m1, 4, MESH_STRENGTH_WEAK);
    MeshWeightedNormal wn = { true, MESH_WN_FACE_AREA_ANGLE, true, true, 70, 0.5f };
    mesh_set_smooth(m1, true);
    mesh_set_wnormal(m1, &wn);
    mesh_uv_map_remove(&a.meshes[a.objects[c2].mesh]);
    snprintf(a.meshes[a.objects[c3].mesh].uv_name, TL_VGROUP_NAME_LEN, "%s", "Tiles");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_modeling.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    if (b.object_count == a.object_count) {
        const Mesh* b1 = &b.meshes[b.objects[c1].mesh];
        CHECK(b1->wn.on && b1->wn.mode == MESH_WN_FACE_AREA_ANGLE && b1->wn.keep_sharp && b1->wn.face_influence &&
                  b1->wn.weight == 70 && fabsf(b1->wn.thresh - 0.5f) < 1e-6f,
              "v21: Weighted Normal com os ajustes");
        CHECK(mesh_face_strength(b1, 1) == MESH_STRENGTH_STRONG && mesh_face_strength(b1, 4) == MESH_STRENGTH_WEAK &&
                  mesh_face_strength(b1, 0) == MESH_STRENGTH_MEDIUM && mesh_smooth_face_count(b1) == b1->face_count,
              "v21: força das faces (e as faces suaves)");
        CHECK(memcmp(b1->rverts, m1->rverts, sizeof *b1->rverts * b1->rvert_count) == 0, "v21: as mesmas normais por canto");
        CHECK(!mesh_has_uv(&b.meshes[b.objects[c2].mesh]), "v21: malha sem mapa UV");
        CHECK(strcmp(mesh_uv_name(&b.meshes[b.objects[c3].mesh]), "Tiles") == 0, "v21: nome do mapa UV");
    }
    scene_clear(&b);
    tl_remove_file(path);

    // .blend: exported (5.1) and imported back
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    eo.target_version = 501;
    BlendExportReport rep;
    const char* bpath = "tlender_test_modeling.blend";
    bool ok = blend_export_file(&a, bpath, &eo, &rep, err, sizeof err);
    CHECK(ok, "exportar .blend 5.1: %s", err);
    if (ok) {
        scene_init_empty(&b);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        ok = blend_import_file(&b, bpath, &io, &imp, err, sizeof err);
        CHECK(ok, "importar o .blend de volta: %s", err);
        if (ok) {
            blend_import_free(&imp);
            const Mesh *r1 = NULL, *r2 = NULL, *r3 = NULL;
            for (int i = 0; i < b.object_count; i++) {
                const Object* o = &b.objects[i];
                if (o->type != OBJ_MESH || o->mesh < 0) continue;
                if (strcmp(o->name, a.objects[c1].name) == 0) r1 = &b.meshes[o->mesh];
                if (strcmp(o->name, a.objects[c2].name) == 0) r2 = &b.meshes[o->mesh];
                if (strcmp(o->name, a.objects[c3].name) == 0) r3 = &b.meshes[o->mesh];
            }
            CHECK(r1 && r1->wn.on && r1->wn.mode == MESH_WN_FACE_AREA_ANGLE && r1->wn.keep_sharp && r1->wn.face_influence &&
                      r1->wn.weight == 70 && fabsf(r1->wn.thresh - 0.5f) < 1e-6f,
                  ".blend: modificador Weighted Normal de ida e volta");
            CHECK(r1 && mesh_face_strength(r1, 1) == MESH_STRENGTH_STRONG && mesh_face_strength(r1, 4) == MESH_STRENGTH_WEAK,
                  ".blend: força das faces (atributo do Blender)");
            float rd = r1 ? md_worst_deg_mesh(r1, m1) : 180.0f;
            CHECK(rd < 0.05f, ".blend: as mesmas normais (%.4f graus; %u / %u cantos, %u / %u faces suaves)", rd, r1 ? r1->loop_count : 0,
                  m1->loop_count, r1 ? mesh_smooth_face_count(r1) : 0, mesh_smooth_face_count(m1));
            CHECK(r2 && !mesh_has_uv(r2) && r3 && mesh_has_uv(r3) && strcmp(mesh_uv_name(r3), "Tiles") == 0,
                  ".blend: malha sem mapa UV e o nome do mapa");
        }
        scene_clear(&b);
        tl_remove_file(bpath);
    }
    scene_clear(&a);
}

// tlender_tests modeling-blend <folder>: the hard surface cube of test_modeling_file as .blend for each export target
// plus wn_normals.txt (its corner normals), for tools/wnormal_verify.py to open in each Blender.
static int modeling_blend(const char* dir) {
    static Scene a;
    scene_init_empty(&a);
    int c1 = scene_add_primitive(&a, PRIM_CUBE, v3(0, 0, 0));
    int c2 = scene_add_primitive(&a, PRIM_CYLINDER, v3(3, 0, 0));
    Mesh* m1 = &a.meshes[a.objects[c1].mesh];
    mesh_set_face_strength(m1, 1, MESH_STRENGTH_STRONG);
    mesh_set_face_strength(m1, 4, MESH_STRENGTH_WEAK);
    for (uint32_t v = 0; v < m1->vert_count; v++) m1->co[v].x *= 1.7f; // faces of different areas
    mesh_update_positions(m1);
    MeshWeightedNormal wn = { true, MESH_WN_FACE_AREA_ANGLE, true, true, 70, 0.5f };
    mesh_set_smooth(m1, true);
    mesh_set_wnormal(m1, &wn);
    mesh_uv_map_remove(&a.meshes[a.objects[c2].mesh]);
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s/wn_normals.txt", dir);
    FILE* f = fopen(path, "w");
    if (!f) return 1;
    vec3* n = malloc(sizeof *n * m1->loop_count);
    mesh_corner_normals(m1, n);
    for (uint32_t l = 0; l < m1->loop_count; l++) fprintf(f, "%.7f %.7f %.7f\n", n[l].x, n[l].y, n[l].z);
    free(n);
    fclose(f);
    int fails = 0;
    for (int t = 0; t < blend_export_target_count(); t++) {
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = blend_export_target(t)->version;
        BlendExportReport rep;
        snprintf(path, sizeof path, "%s/wn_%d.blend", dir, eo.target_version);
        bool ok = blend_export_file(&a, path, &eo, &rep, err, sizeof err);
        printf("%s: %s\n", path, ok ? "ok" : err);
        fails += !ok;
    }
    scene_clear(&a);
    return fails ? 1 : 0;
}

// tlender_tests modeling-scene <file.tlend>: a bevelled cube (smooth, no Weighted Normal yet) and the 7 x 6 grid of the
// loop tests, to try both in the app.
static int modeling_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) {
            Mesh* m = &s.meshes[s.objects[i].mesh];
            mesh_free(m);
            md_ref_mesh(m, &WN_REF[3]); // the cube with 2 bevel segments
            mesh_set_smooth(m, true);
            m->used = true;
            m->refcount = 1;
        }
    int g = scene_add_primitive(&s, PRIM_PLANE, v3(3.5f, 0, 0));
    Mesh* gm = &s.meshes[s.objects[g].mesh];
    mesh_free(gm);
    md_mesh(gm, LS_MESH[0].co, LS_MESH[0].nverts, LS_MESH[0].size, LS_MESH[0].nfaces, LS_MESH[0].loops);
    gm->used = true;
    gm->refcount = 1;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// tlender_tests bench-wnormal: mesh_update_positions (what each deformed frame costs) on a 512 x 400 grid of smooth
// quads (205 k vertices), without and with each Weighted Normal mode; and an Alt+click loop on it.
static int bench_wnormal(void) {
    static Mesh m;
    mesh_reset(&m);
    const uint32_t nx = 512, ny = 400;
    for (uint32_t y = 0; y <= ny; y++)
        for (uint32_t x = 0; x <= nx; x++) mesh_add_vert(&m, v3((float)x * 0.01f, (float)y * 0.01f, 0.05f * sinf((float)x * 0.1f) * cosf((float)y * 0.13f)));
    for (uint32_t y = 0; y < ny; y++)
        for (uint32_t x = 0; x < nx; x++) {
            uint32_t a = y * (nx + 1) + x, q[4] = { a, a + 1, a + nx + 2, a + nx + 1 };
            mesh_add_face(&m, q, 4);
        }
    mesh_rebuild(&m);
    mesh_set_smooth(&m, true);
    const char* names[4] = { "sem Weighted Normal", "área da face", "ângulo do canto", "área e ângulo" };
    for (int k = 0; k < 4; k++) {
        MeshWeightedNormal wn;
        mesh_wnormal_defaults(&wn);
        wn.on = k > 0;
        wn.mode = (uint8_t)(k > 0 ? k - 1 : 0);
        mesh_set_wnormal(&m, &wn);
        double best = 1e9;
        for (int r = 0; r < 5; r++) {
            double t0 = tl_time_seconds();
            mesh_update_positions(&m);
            double t = tl_time_seconds() - t0;
            best = t < best ? t : best;
        }
        printf("  %-20s %u vértices: %.2f ms por atualização\n", names[k], m.vert_count, best * 1000.0);
    }
    uint32_t e = m.edge_count / 2;
    double t0 = tl_time_seconds();
    mesh_select_loop_click(&m, e, SELECT_EDGE, false, LOOPSEL_SET);
    printf("  Alt+clique (edge loop) na grade: %.2f ms, %u vértices selecionados\n", (tl_time_seconds() - t0) * 1000.0,
           mesh_selected_vert_count(&m));
    mesh_free(&m);
    return 0;
}

static int test_modeling_main(int argc, char** argv) {
    (void)argc;
    const char* mode = argv[1];
    if (strcmp(mode, "bench-wnormal") == 0) return bench_wnormal();
    if (strcmp(mode, "modeling-scene") == 0) return argc > 2 ? modeling_scene(argv[2]) : 1;
    if (strcmp(mode, "modeling-blend") == 0) return argc > 2 ? modeling_blend(argv[2]) : 1;
    bool all = strcmp(mode, "modeling") == 0;
    if (all || strcmp(mode, "wnormal") == 0) {
        test_wnormal_blender();
        test_wnormal_use();
    }
    if (all || strcmp(mode, "uvmap") == 0) {
        test_uvmap();
        test_modeling_file();
    }
    if (all || strcmp(mode, "loopsel") == 0) {
        test_loopsel_blender();
        test_loopsel_click();
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

static void test_modeling_all(void) {
    test_wnormal_blender();
    test_wnormal_use();
    test_uvmap();
    test_modeling_file();
    test_loopsel_blender();
    test_loopsel_click();
}
