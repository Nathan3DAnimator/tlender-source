// Named mesh attributes (mesh_attr.h): made and found by name, kept by the topology functions (added vertices and
// faces, duplicated and interpolated vertices, deleted faces and vertices), copied with the mesh, kept by the undo
// snapshots, given to the deformed copy, saved in the .tlend v48. Included by test_core.c (`tlender_tests meshattr`).
#include "mesh_attr.h"
#include "mesh_undo.h"

// A 3 x 1 strip of quads (8 vertices): x = 0..3, y = 0..1
static void ma_strip(Mesh* m) {
    memset(m, 0, sizeof *m);
    mesh_reset(m);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) mesh_add_vert(m, v3((float)x, (float)y, 0.0f));
    for (uint32_t x = 0; x < 3; x++) {
        uint32_t q[4] = { x, x + 1, x + 5, x + 4 };
        mesh_add_face(m, q, 4);
    }
    mesh_rebuild(m);
}

static void test_mesh_attr_topology(void) {
    printf("atributos da malha: nomes, topologia, cópia, desfazer\n");
    Mesh m;
    ma_strip(&m);
    float* w = mesh_attr_ensure(&m, "wetness", MESH_ATTR_POINT, 1, false);
    float* c = mesh_attr_ensure(&m, "Col", MESH_ATTR_CORNER, 4, true);
    float* f = mesh_attr_ensure(&m, "age", MESH_ATTR_FACE, 1, false);
    CHECK(w && c && f && mesh_attr_find(&m, "wetness") && !mesh_attr_find(&m, "foam") && mesh_attr_first_color(&m) == mesh_attr_find(&m, "Col"),
          "criados, achados pelo nome; o primeiro atributo de cor");
    CHECK(!mesh_attr_ensure(&m, "", MESH_ATTR_POINT, 1, false) && !mesh_attr_ensure(&m, "x", MESH_ATTR_POINT, 5, false) &&
              !mesh_attr_ensure(&m, "x", MESH_ATTR_POINT, 0, false),
          "nome vazio, 0 ou 5 componentes: recusados");
    CHECK(mesh_attr_ensure(&m, "UVMap2", MESH_ATTR_CORNER, 2, false) && mesh_attr_remove(&m, "UVMap2"),
          "2 componentes (outro mapa UV, M6c): aceito");
    for (uint32_t v = 0; v < m.vert_count; v++) w[v] = m.co[v].x; // wetness = x
    for (uint32_t l = 0; l < m.loop_count; l++) c[l * 4] = (float)l, c[l * 4 + 1] = c[l * 4 + 2] = 0.0f, c[l * 4 + 3] = 1.0f;
    for (uint32_t i = 0; i < m.face_count; i++) f[i] = 10.0f + (float)i;
    mesh_attr_changed(&m, "wetness");
    // added, duplicated and interpolated vertices
    uint32_t nv = mesh_add_vert(&m, v3(9, 9, 9));
    uint32_t dv = mesh_dup_vert(&m, 3);
    uint32_t src[2] = { 0, 3 };
    float wt[2] = { 0.5f, 0.5f };
    uint32_t iv = mesh_vert_interp(&m, src, wt, 2);
    const MeshAttr* a = mesh_attr_find(&m, "wetness");
    CHECK(a && a->count == m.vert_count && a->data[nv] == 0.0f && a->data[dv] == 3.0f && fabsf(a->data[iv] - 1.5f) < 1e-6f,
          "vértice novo 0, duplicado copia, interpolado mistura (%.2f)", a ? a->data[iv] : -1.0f);
    // an added face: its corners and itself zero
    uint32_t tri[3] = { nv, dv, iv };
    mesh_add_face(&m, tri, 3);
    const MeshAttr* ac = mesh_attr_find(&m, "Col");
    const MeshAttr* af = mesh_attr_find(&m, "age");
    CHECK(ac && af && ac->count == m.loop_count && af->count == m.face_count && af->data[3] == 0.0f && ac->data[(m.loop_count - 1) * 4] == 0.0f,
          "face nova: cantos e face com zero");
    // select exactly the triangle's vertices: the face mode deletes the triangle, the compaction drops its vertices
    mesh_select_all(&m, false);
    for (int k = 0; k < 3; k++) m.vsel[tri[k]] = true;
    mesh_delete(&m, SELECT_FACE);
    a = mesh_attr_find(&m, "wetness");
    ac = mesh_attr_find(&m, "Col");
    af = mesh_attr_find(&m, "age");
    bool kept = a && ac && af && m.face_count == 3 && af->count == 3 && ac->count == 12 && a->count == m.vert_count;
    for (uint32_t v = 0; kept && v < m.vert_count; v++) kept = a->data[v] == m.co[v].x;
    for (uint32_t i = 0; kept && i < 3; i++) kept = af->data[i] == 10.0f + (float)i;
    for (uint32_t l = 0; kept && l < 12; l++) kept = ac->data[l * 4] == (float)l;
    CHECK(kept, "excluir a face e os vértices dela: os outros mantêm os valores (%u vértices)", m.vert_count);
    // delete the first quad (face mode): the corners and faces after it move down
    mesh_select_all(&m, false);
    m.vsel[0] = m.vsel[1] = m.vsel[4] = m.vsel[5] = true;
    mesh_delete(&m, SELECT_FACE);
    af = mesh_attr_find(&m, "age");
    ac = mesh_attr_find(&m, "Col");
    a = mesh_attr_find(&m, "wetness");
    kept = af && ac && a && m.face_count == 2 && af->data[0] == 11.0f && af->data[1] == 12.0f && ac->data[0] == 4.0f;
    for (uint32_t v = 0; kept && v < m.vert_count; v++) kept = a->data[v] == m.co[v].x;
    CHECK(kept, "excluir a primeira face: faces, cantos e vértices seguintes descem");
    // copy
    Mesh cp;
    memset(&cp, 0, sizeof cp);
    mesh_copy(&cp, &m);
    CHECK(mesh_attrs_equal(cp.attrs, m.attrs), "a cópia da malha leva os atributos");
    // the deformed copy: the base mesh written after wins; the copy's own newer write stays
    float* wb = mesh_attr_ensure(&m, "wetness", MESH_ATTR_POINT, 1, false);
    wb[0] = 0.25f;
    mesh_attr_changed(&m, "wetness");
    mesh_attrs_sync(&cp, &m);
    CHECK(mesh_attr_find(&cp, "wetness")->data[0] == 0.25f, "sincronizar: a cópia recebe o que a base gravou depois");
    float* wc = mesh_attr_ensure(&cp, "wetness", MESH_ATTR_POINT, 1, false);
    wc[0] = 0.75f;
    mesh_attr_changed(&cp, "wetness");
    mesh_attrs_sync(&cp, &m);
    const Mesh* owner = NULL;
    CHECK(mesh_attr_find(&cp, "wetness")->data[0] == 0.75f && mesh_attr_pick(&cp, &m, "wetness", &owner) && owner == &cp,
          "o que a cópia gravou por último fica (e é o escolhido)");
    mesh_free(&cp);
    // undo: a snapshot brings them back; an unchanged step shares the copy
    MeshSnap* s0 = mesh_snap_capture(&m, NULL);
    MeshSnap* s1 = mesh_snap_capture(&m, s0);
    float* w2 = mesh_attr_ensure(&m, "wetness", MESH_ATTR_POINT, 1, false);
    w2[0] = 5.0f;
    mesh_attr_changed(&m, "wetness");
    mesh_attr_remove(&m, "age");
    int changed = mesh_snap_restore(&m, s1);
    CHECK((changed & MESH_SNAP_OTHER) && mesh_attr_find(&m, "wetness")->data[0] == 0.25f && mesh_attr_find(&m, "age"),
          "desfazer traz os valores e o atributo removido de volta");
    CHECK(!(mesh_snap_restore(&m, s1) & MESH_SNAP_OTHER), "restaurar o mesmo de novo não muda os atributos");
    mesh_snap_free(s1);
    mesh_snap_free(s0);
    // a stale attribute is ignored and made again
    MeshAttr* raw = &m.attrs->items[0];
    raw->count += 7;
    CHECK(!mesh_attr_find(&m, raw->name), "contagem diferente da malha: ignorado");
    raw->count -= 7;
    mesh_free(&m);
}

static void test_mesh_attr_file(void) {
    printf("atributos da malha: .tlend v48\n");
    static Scene a, b;
    scene_init_empty(&a);
    int pl = scene_add_primitive(&a, PRIM_PLANE, v3(0, 0, 0));
    Mesh* m = &a.meshes[a.objects[pl].mesh];
    float* w = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false);
    float* v = mesh_attr_ensure(m, "velocity", MESH_ATTR_POINT, 3, false);
    float* c = mesh_attr_ensure(m, "Col", MESH_ATTR_CORNER, 4, true);
    for (uint32_t i = 0; i < m->vert_count; i++) w[i] = 0.1f * (float)i + 1e-7f, v[i * 3] = (float)i, v[i * 3 + 1] = -1.5f, v[i * 3 + 2] = 2.0f;
    for (uint32_t l = 0; l < m->loop_count; l++) c[l * 4] = 0.3f, c[l * 4 + 1] = 0.6f, c[l * 4 + 2] = 0.9f, c[l * 4 + 3] = 0.5f;
    View3D vw;
    view3d_init(&vw);
    char err[256] = "";
    const char* path = "tlender_test_meshattr.tlend";
    CHECK(scene_save_file(&a, &vw, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    const Mesh* bm = b.object_count > pl ? &b.meshes[b.objects[pl].mesh] : NULL;
    const MeshAttr *bw = bm ? mesh_attr_find(bm, "wetness") : NULL, *bv = bm ? mesh_attr_find(bm, "velocity") : NULL,
                   *bc = bm ? mesh_attr_find(bm, "Col") : NULL;
    bool same = bw && bv && bc && bc->is_color && !bw->is_color && bv->comps == 3 && bc->domain == MESH_ATTR_CORNER;
    for (uint32_t i = 0; same && i < bm->vert_count; i++) same = bw->data[i] == w[i] && bv->data[i * 3] == v[i * 3] && bv->data[i * 3 + 1] == -1.5f;
    for (uint32_t l = 0; same && l < bm->loop_count; l++) same = bc->data[l * 4 + 3] == 0.5f && bc->data[l * 4 + 2] == 0.9f;
    CHECK(same, "v48: atributos de ponto e de canto, cor e vetor, voltam exatos");
    scene_clear(&a);
    scene_clear(&b);
    remove(path);
}

static void test_mesh_attr_all(void) {
    test_mesh_attr_topology();
    test_mesh_attr_file();
}
