// Duplicate and copy/paste tests (tlender_tests clipboard; included by test_core.c): Shift+D in Edit Mode (mesh and
// armature), Alt+D, markers, constraints, the object buffer file (two Tlenders), the node / AnimGraph / material / UV
// buffers and the text of the property fields. `clipboard-bench` measures Shift+D on a 2 M triangle object.
#include "clipboard.h"
#include "duplicate.h"
#include "io_common.h"

// A plane grid of n x n quads (2 n^2 triangles) with UVs, rebuilt.
static void cb_grid(Mesh* m, int n) {
    mesh_reset(m);
    uint32_t nv = (uint32_t)(n + 1) * (uint32_t)(n + 1);
    m->co = malloc(sizeof *m->co * nv);
    m->vsel = calloc(nv, sizeof *m->vsel);
    m->vert_count = m->vert_cap = nv;
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) m->co[y * (n + 1) + x] = v3((float)x / n, (float)y / n, 0.0f);
    uint32_t nf = (uint32_t)n * (uint32_t)n;
    m->loops = malloc(sizeof *m->loops * nf * 4);
    m->uv = malloc(sizeof *m->uv * nf * 4);
    m->lflag = calloc(nf * 4, 1);
    m->loop_count = m->loop_cap = nf * 4;
    m->face_start = malloc(sizeof *m->face_start * nf);
    m->face_size = malloc(sizeof *m->face_size * nf);
    m->face_mat = calloc(nf, sizeof *m->face_mat);
    m->fflag = calloc(nf, 1);
    m->face_count = m->face_cap = nf;
    for (int y = 0, f = 0; y < n; y++)
        for (int x = 0; x < n; x++, f++) {
            uint32_t a = (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            m->face_start[f] = (uint32_t)f * 4;
            m->face_size[f] = 4;
            for (int k = 0; k < 4; k++) {
                m->loops[f * 4 + k] = q[k];
                m->uv[f * 4 + k][0] = m->co[q[k]].x;
                m->uv[f * 4 + k][1] = m->co[q[k]].y;
            }
        }
    mesh_rebuild(m);
}

static void test_clip_mesh_duplicate(void) {
    Mesh m;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    mesh_select_all(&m, false);
    // One face: 4 new vertices and 1 new face, selected; the originals deselected
    mesh_select_face(&m, 0, true);
    uint32_t f0 = m.face_start[0];
    float uv0[4][2];
    memcpy(uv0, m.uv[f0], sizeof uv0);
    m.face_mat[0] = 3;
    int g = mesh_vgroup_add(&m, "Group");
    mesh_set_weight(&m, g, m.loops[f0], 0.75f);
    uint32_t added = mesh_duplicate_selected(&m);
    CHECK(added == 4 && m.vert_count == 12 && m.face_count == 7, "face duplicada: %u vértices novos, %u/%u", added, m.vert_count,
          m.face_count);
    CHECK(mesh_selected_vert_count(&m) == 4 && mesh_selected_face_count(&m) == 1, "só a cópia selecionada (%u vértices)",
          mesh_selected_vert_count(&m));
    uint32_t nf = m.face_count - 1, s = m.face_start[nf];
    bool same = m.face_size[nf] == 4 && m.face_mat[nf] == 3;
    for (int k = 0; k < 4; k++) {
        same = same && v3_len(v3_sub(m.co[m.loops[s + k]], m.co[m.loops[f0 + k]])) < 1e-7f && m.loops[s + k] >= 8;
        same = same && m.uv[s + k][0] == uv0[k][0] && m.uv[s + k][1] == uv0[k][1];
    }
    CHECK(same, "a cópia tem as posições, UVs e o slot da face original, em vértices novos");
    CHECK(fabsf(mesh_weight(&m, g, m.loops[s]) - 0.75f) < 1e-6f, "pesos copiados (%g)", mesh_weight(&m, g, m.loops[s]));
    CHECK(m.edge_count == 12 + 4, "arestas da face nova (%u)", m.edge_count);
    // An edge without its faces: a loose edge
    mesh_free(&m);
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_CUBE);
    mesh_select_all(&m, false);
    m.vsel[m.edges[0][0]] = m.vsel[m.edges[0][1]] = true;
    added = mesh_duplicate_selected(&m);
    CHECK(added == 2 && m.face_count == 6 && m.loose_count == 1, "aresta solta duplicada (%u vértices, %u soltas)", added,
          m.loose_count);
    // A strip of faces that wraps: the faces only, no wire edge between their ends
    mesh_free(&m);
    cb_grid(&m, 4);
    mesh_select_all(&m, false);
    for (uint32_t f = 0; f < 4; f++) mesh_select_face(&m, f, true); // the first row
    mesh_mark_seams(&m, true);                                      // seams on the selected edges
    uint32_t seams = mesh_seam_count(&m);
    added = mesh_duplicate_selected(&m);
    CHECK(added == 10 && m.face_count == 20 && m.loose_count == 0, "fileira de faces: %u vértices, %u faces, %u soltas", added,
          m.face_count, m.loose_count);
    CHECK(mesh_seam_count(&m) == seams * 2, "seams das arestas copiadas (%u -> %u)", seams, mesh_seam_count(&m));
    // Vertex selection whose edge isn't on any selected face (two corners of an L): a wire edge
    mesh_free(&m);
    cb_grid(&m, 2);
    mesh_select_all(&m, false);
    m.vsel[0] = m.vsel[1] = m.vsel[2] = true; // the bottom row: two edges, no face
    added = mesh_duplicate_selected(&m);
    CHECK(added == 3 && m.loose_count == 2 && m.face_count == 4, "arestas sem face viram soltas (%u)", m.loose_count);
    // All of it twice the size
    mesh_free(&m);
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_UV_SPHERE);
    uint32_t v0 = m.vert_count, fc = m.face_count, l0 = m.loop_count;
    mesh_select_all(&m, true);
    mesh_duplicate_selected(&m);
    CHECK(m.vert_count == 2 * v0 && m.face_count == 2 * fc && m.loop_count == 2 * l0 && m.loose_count == 0,
          "esfera inteira duplicada %u/%u", m.vert_count, m.face_count);
    mesh_select_all(&m, false);
    CHECK(mesh_duplicate_selected(&m) == 0, "nada selecionado: nada muda");
    mesh_free(&m);
}

static void test_clip_armature_duplicate(void) {
    Armature a;
    armature_init(&a);
    int root = armature_add_bone(&a, "Root", v3(0, 0, 0), v3(0, 0, 1));
    int arm = armature_add_bone(&a, "Arm", v3(0, 0, 1), v3(0, 0, 2));
    armature_set_bone_parent(&a, arm, root, true);
    int l = armature_add_bone(&a, "Hand.L", v3(1, 0, 2), v3(2, 0, 2));
    int r = armature_add_bone(&a, "Hand.R", v3(-1, 0, 2), v3(-2, 0, 2));
    armature_set_bone_parent(&a, l, arm, false);
    armature_set_bone_parent(&a, r, arm, false);
    int k = bone_constraint_add(&a.bones[l], CON_DAMPED_TRACK);
    snprintf(a.bones[l].cons[k].target, sizeof a.bones[l].cons[k].target, "Hand.R");
    // A connected child alone: same parent, not connected
    armature_select_all(&a, 1, true);
    a.bones[arm].select = a.bones[arm].select_head = a.bones[arm].select_tail = true;
    a.active = arm;
    CHECK(armature_duplicate_selected(&a) == 1, "um osso duplicado");
    int c = armature_find_bone(&a, "Arm.001");
    CHECK(c >= 0 && a.bones[c].parent == root && !a.bones[c].connected && a.active == c && a.bones[c].select &&
              !a.bones[arm].select,
          "Arm.001: pai Root, sem conexão, ativo e selecionado");
    // A chain: the copy of the child hangs from the copy of the parent
    armature_select_all(&a, 1, true);
    a.bones[root].select = a.bones[arm].select = true;
    armature_duplicate_selected(&a);
    int rc = armature_find_bone(&a, "Root.001"), ac = armature_find_bone(&a, "Arm.002");
    CHECK(rc >= 0 && ac >= 0 && a.bones[ac].parent == rc && a.bones[ac].connected && a.bones[rc].parent == -1,
          "cadeia duplicada mantém a hierarquia e a conexão");
    // A mirror pair gets matching numbers; the constraint aims at the copy of its target
    armature_select_all(&a, 1, true);
    a.bones[l].select = a.bones[r].select = true;
    armature_duplicate_selected(&a);
    int lc = armature_find_bone(&a, "Hand.L.001"), rcp = armature_find_bone(&a, "Hand.R.001");
    CHECK(lc >= 0 && rcp >= 0, "par espelhado: Hand.L.001 e Hand.R.001");
    CHECK(lc >= 0 && strcmp(a.bones[lc].cons[0].target, "Hand.R.001") == 0, "alvo da restrição vai para a cópia (%s)",
          lc >= 0 ? a.bones[lc].cons[0].target : "");
    CHECK(strcmp(a.bones[l].cons[0].target, "Hand.R") == 0, "a original fica com o alvo dela");
    // Only Hand.L.001 exists on one side: a lone .L gets the lowest number free on both sides
    armature_select_all(&a, 1, true);
    a.bones[l].select = true;
    armature_duplicate_selected(&a);
    CHECK(armature_find_bone(&a, "Hand.L.002") >= 0, "sozinho: Hand.L.002");
    // Constraint stack: Shift+D over a panel puts the copy right after it
    Bone* b = &a.bones[root];
    bone_constraint_add(b, CON_IK);
    bone_constraint_add(b, CON_COPY_ROTATION);
    b->cons[0].influence = 0.25f;
    int d = bone_constraint_duplicate(b, 0);
    CHECK(d == 1 && b->con_count == 3 && strcmp(b->cons[1].name, "IK.001") == 0 && b->cons[1].influence == 0.25f &&
              b->cons[2].type == CON_COPY_ROTATION,
          "restrição duplicada logo depois: %s", b->cons[1].name);
    CHECK(bone_constraint_copy_to(&a.bones[arm], &b->cons[0]) == 0 && strcmp(a.bones[arm].cons[0].name, "IK") == 0,
          "copiar para selecionados");
    armature_free(&a);
}

static void test_clip_linked_and_markers(void) {
    Scene s;
    scene_init_empty(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int mesh = s.objects[o].mesh;
    CHECK(scene_duplicate_selected_ex(&s, true) == 1 && s.objects[1].mesh == mesh && s.meshes[mesh].refcount == 2,
          "Alt+D compartilha a malha (usuários %d)", s.meshes[mesh].refcount);
    CHECK(strcmp(s.objects[1].name, "Cube.001") == 0 && s.objects[1].selected && !s.objects[0].selected, "Cube.001 selecionado");
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    CHECK(s.object_count == 1 && s.meshes[mesh].used && s.meshes[mesh].refcount == 1, "excluir a cópia mantém a malha");
    scene_select_only(&s, 0);
    scene_duplicate_selected(&s);
    CHECK(s.objects[1].mesh != mesh && s.meshes[s.objects[1].mesh].refcount == 1, "Shift+D copia a malha");
    // Keys: Shift+D keeps the originals while the copies move (the copies sit on them until the move)
    anim_key_object(&s, 0, 1, KEY_LOC, 0, 0);
    s.objects[0].loc.x = 2.0f;
    anim_key_object(&s, 0, 10, KEY_LOC, 0, 0);
    AnimFilter kf = { false, 0, true, 0 };
    anim_keys_select_all(&s, &kf, 0);
    int before = anim_keys_selected_count(&s, &kf);
    CHECK(anim_keys_duplicate_selected(&s, &kf, 0.0f) == before, "%d keys duplicadas", before);
    anim_keys_move_selected(&s, &kf, 5.0f);
    anim_keys_merge_doubles(&s, &kf);
    Action* act = anim_object_action(&s, 0, 0, false);
    const FCurve* lx = act ? action_find_curve(act, "", CH_LOC_X, NULL) : NULL;
    CHECK(lx && lx->count == 4 && lx->keys[0].frame == 1.0f && lx->keys[1].frame == 6.0f && lx->keys[2].frame == 10.0f &&
              lx->keys[3].frame == 15.0f,
          "originais em 1 e 10, cópias em 6 e 15 (%d keys)", lx ? lx->count : -1);
    // A cancelled move: the copies join their originals again
    anim_keys_duplicate_selected(&s, &kf, 0.0f);
    anim_keys_merge_doubles(&s, &kf);
    CHECK(lx && lx->count == 4, "movimento cancelado: as cópias se juntam às originais (%d)", lx ? lx->count : -1);
    // Markers
    s.markers = calloc(4, sizeof *s.markers);
    s.marker_cap = 4;
    s.marker_count = 2;
    snprintf(s.markers[0].name, sizeof s.markers[0].name, "F_01");
    s.markers[0].frame = 10;
    s.markers[0].select = true;
    s.markers[1].frame = 20;
    CHECK(scene_markers_duplicate_selected(&s) == 1 && s.marker_count == 3 && s.markers[2].frame == 10 && s.markers[2].select &&
              !s.markers[0].select && strcmp(s.markers[2].name, "F_01") == 0,
          "marcador duplicado no mesmo quadro, selecionado");
    scene_clear(&s);
}

static void test_clip_objects(void) {
    // Copy: the selected objects with their data, a parent left out keeps the world transform
    Scene a;
    scene_init_empty(&a);
    int parent = scene_add_primitive(&a, PRIM_CUBE, v3(1, 2, 3));
    int child = scene_add_primitive(&a, PRIM_UV_SPHERE, v3(0, 0, 1));
    scene_set_parent(&a, child, parent, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    a.objects[parent].rot.z = 0.5f;
    scene_update_world(&a);
    mat4 child_world = object_matrix(&a.objects[child]);
    int mat = scene_add_material(&a, "Red");
    object_set_material(&a.objects[child], mat);
    rig_prop_add(&a, child, "", "Power", PROP_FLOAT);
    scene_select_only(&a, child);
    char dir[256];
    snprintf(dir, sizeof dir, "clipboard_test");
    io_make_dir(dir);
    char path[512], stamp[512];
    snprintf(path, sizeof path, "%s/copybuffer.tlend", dir);
    snprintf(stamp, sizeof stamp, "%s/copybuffer.id", dir);
    tl_remove_file(path);
    tl_remove_file(stamp);
    char err[256] = "";
    CHECK(clipboard_objects_copy(&a, dir, err, sizeof err) == 1, "um objeto copiado (%s)", err);
    // Paste in the same process (from memory): the copy sits where the child was, as a root
    int n0 = a.object_count;
    CHECK(clipboard_objects_paste(&a, dir, err, sizeof err) == 1 && a.object_count == n0 + 1, "colado na mesma cena");
    const Object* p = &a.objects[n0];
    mat4 w = object_matrix(p);
    float dw = 0;
    for (int i = 0; i < 16; i++) dw = fmaxf(dw, fabsf(w.m[i] - child_world.m[i]));
    CHECK(p->parent < 0 && dw < 1e-5f, "sem o pai, no mesmo lugar do mundo (%g)", dw);
    CHECK(strcmp(p->name, "Sphere.001") == 0 && p->selected && !a.objects[child].selected, "nome único e só ele selecionado (%s)",
          p->name);
    CHECK(p->mesh >= 0 && p->mesh != a.objects[child].mesh && a.meshes[p->mesh].face_count == a.meshes[a.objects[child].mesh].face_count,
          "malha própria");
    int pm = object_material(p, 0);
    CHECK(pm >= 0 && pm != mat && strcmp(a.materials[pm].name, "Red.001") == 0, "material copiado (Red.001)");
    CHECK(rig_prop_find(&a, n0, "", "Power") >= 0, "a propriedade customizada vem junto");
    // Another Tlender: the file (written by the thread) read into another scene
    clipboard_objects_wait();
    clipboard_free(); // this process forgets its copy: the paste has to read the file
    Scene b;
    scene_init_empty(&b);
    CHECK(clipboard_objects_available(dir), "o buffer existe no disco");
    CHECK(clipboard_objects_paste(&b, dir, err, sizeof err) == 1 && b.object_count == 1 && strcmp(b.objects[0].name, "Sphere") == 0,
          "colado de outro processo pelo arquivo (%s)", err);
    CHECK(b.material_count == 1 && strcmp(b.materials[0].name, "Red") == 0 && b.meshes[b.objects[0].mesh].used, "com malha e material");
    // A newer copy from the other side wins over this process's buffer
    scene_select_only(&a, parent);
    clipboard_objects_copy(&a, dir, err, sizeof err); // this process: the cube
    clipboard_objects_wait();
    scene_select_all(&b);
    Scene c;
    scene_init_empty(&c);
    {
        Scene other; // what another Tlender would write: the sphere, with its own stamp
        bool mask = true;
        scene_extract_objects(&b, &mask, &other);
        View3D v;
        view3d_init(&v);
        scene_save_file(&other, &v, path, err, sizeof err);
        scene_clear(&other);
        FILE* f = tl_fopen(stamp, "wb");
        fputs("other-process", f);
        fclose(f);
    }
    CHECK(clipboard_objects_paste(&c, dir, err, sizeof err) == 1 && strncmp(c.objects[0].name, "Sphere", 6) == 0,
          "a cópia mais nova do outro Tlender é a colada (%s)", c.object_count ? c.objects[0].name : "-");
    scene_clear(&c);
    // Nothing selected
    scene_deselect_all(&a);
    CHECK(clipboard_objects_copy(&a, dir, err, sizeof err) == 0, "nada selecionado: nada copiado");
    // A shared mesh stays shared in the buffer
    scene_select_only(&a, parent);
    scene_duplicate_selected_ex(&a, true);
    scene_select_all(&a);
    Scene e;
    scene_extract_objects(&a, NULL, &e);
    int shared = 0;
    for (int i = 0; i < e.mesh_cap; i++) shared += e.meshes[i].used && e.meshes[i].refcount == 2;
    CHECK(shared == 1, "malha compartilhada continua compartilhada (%d)", shared);
    scene_clear(&e);
    clipboard_free();
    tl_remove_file(path);
    tl_remove_file(stamp);
    scene_clear(&a);
    scene_clear(&b);
}

static void test_clip_buffers(void) {
    // Shader Editor nodes between materials
    NodeTree* t = calloc(1, sizeof *t);
    NodeTree* u = calloc(1, sizeof *u);
    nodetree_default_material(t);
    nodetree_init(u);
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = true;
    CHECK(clipboard_nodes_copy(t) == 2, "2 nodes copiados");
    CHECK(clipboard_nodes_paste(u, 500.0f, 100.0f) == 2 && u->node_count == 2 && u->link_count == 1, "colados com a ligação");
    float cx = (u->nodes[0].x + u->nodes[1].x) * 0.5f, cy = (u->nodes[0].y + u->nodes[1].y) * 0.5f;
    CHECK(fabsf(cx - 500.0f) < 1e-3f && fabsf(cy - 100.0f) < 1e-3f && u->nodes[0].selected && u->nodes[1].selected,
          "centrados no mouse e selecionados");
    t->nodes[0].selected = true;
    t->nodes[1].selected = false;
    clipboard_nodes_copy(t);
    clipboard_nodes_paste(u, 0, 0);
    CHECK(u->node_count == 3 && u->link_count == 1, "sem a ligação para um node que ficou de fora");
    // Material
    Material m1, m2;
    material_init(&m1, "A");
    material_init(&m2, "B");
    m1.tree->node_count = 1;
    Scene ms;
    scene_init_empty(&ms);
    CHECK(clipboard_material_copy(&m1) && clipboard_material_paste(&ms, &m2) && m2.tree->node_count == 1 && strcmp(m2.name, "B") == 0,
          "colar material troca os nodes e mantém o nome");
    scene_clear(&ms);
    material_free(&m1);
    material_free(&m2);
    // AnimGraph: the parameters go by name
    AnimGraph* g = calloc(1, sizeof *g);
    AnimGraph* h = calloc(1, sizeof *h);
    animgraph_init(g, "G");
    animgraph_init(h, "H");
    animgraph_add_param(g, "Other", AGP_FLOAT);
    int pi = animgraph_add_param(g, "Speed", AGP_FLOAT);
    int pn = animgraph_add_node(g, AGN_PARAM, 0, 0);
    g->nodes[pn].ival[0] = pi;
    int sm = animgraph_add_node(g, AGN_STATE_MACHINE, 100, 0);
    for (int i = 0; i < g->node_count; i++) g->nodes[i].selected = true;
    CHECK(clipboard_graph_copy(g) == 2, "AnimGraph: 2 nodes copiados (a saída fica)");
    int before = h->node_count;
    CHECK(clipboard_graph_paste(h, 0, 0) == 2 && h->node_count == before + 2, "colados no outro grafo");
    int hp = -1, hsm = -1;
    for (int i = before; i < h->node_count; i++) {
        if (h->nodes[i].type == AGN_PARAM) hp = i;
        if (h->nodes[i].type == AGN_STATE_MACHINE) hsm = i;
    }
    CHECK(hp >= 0 && h->nodes[hp].ival[0] >= 0 && strcmp(h->params[h->nodes[hp].ival[0]].name, "Speed") == 0,
          "o parâmetro vem pelo nome");
    CHECK(hsm >= 0 && h->nodes[hsm].ival[0] >= 0 && h->sms[h->nodes[hsm].ival[0]].used, "máquina de estados com slot próprio");
    (void)sm;
    free(g);
    free(h);
    free(t);
    free(u);
    // UVs: one island onto another with the same faces
    Mesh m;
    cb_grid(&m, 1);
    m.uv[0][0] = 0.25f; // something to see
    mesh_select_all(&m, true);
    mesh_duplicate_selected(&m); // the copy: same faces
    for (uint32_t v = 0; v < 4; v++) m.co[4 + v].x += 3.0f;
    mesh_update_positions(&m);
    bool* vis = malloc(m.face_count);
    for (uint32_t f = 0; f < m.face_count; f++) vis[f] = true;
    for (uint32_t l = 0; l < m.loop_count; l++) m.lflag[l] = l < 4 ? MESH_LOOP_UV_SELECT : 0;
    CHECK(clipboard_uv_copy(&m, vis) == 1, "UVs de 1 face copiadas");
    for (uint32_t l = 4; l < 8; l++) m.uv[l][0] = m.uv[l][1] = 0.9f;
    for (uint32_t l = 0; l < m.loop_count; l++) m.lflag[l] = l >= 4 ? MESH_LOOP_UV_SELECT : 0;
    CHECK(clipboard_uv_paste(&m, vis) == 1 && m.uv[4][0] == 0.25f && m.uv[5][1] == m.uv[1][1], "UVs coladas na outra ilha");
    free(vis);
    mesh_free(&m);
    // Text of the property fields
    double v[4];
    CHECK(clipboard_parse_numbers("1.5", v, 4) == 1 && v[0] == 1.5, "número");
    CHECK(clipboard_parse_numbers("-45°", v, 4) == 1 && v[0] == -45.0, "graus");
    CHECK(clipboard_parse_numbers("[1, -2.5, 3e2]", v, 4) == 3 && v[1] == -2.5 && v[2] == 300.0, "vetor");
    CHECK(clipboard_parse_numbers("(0.8, 0.8, 0.8, 1.0)", v, 4) == 4 && v[3] == 1.0, "cor");
    CHECK(clipboard_parse_numbers("abc", v, 4) == 0 && clipboard_parse_numbers("2 m", v, 4) == 1 && v[0] == 2.0, "texto e unidade");
    clipboard_free();
}

static void test_clipboard_all(void) {
    printf("Duplicar e copiar/colar\n");
    test_clip_mesh_duplicate();
    test_clip_armature_duplicate();
    test_clip_linked_and_markers();
    test_clip_objects();
    test_clip_buffers();
}

// Shift+D on a 2 M triangle object (Object Mode) and of half of a 2 M triangle mesh (Edit Mode), copy and paste.
static int bench_clipboard(void) {
    Scene s;
    scene_init_empty(&s);
    int mi = scene_alloc_mesh(&s);
    double t0 = tl_time_seconds();
    cb_grid(&s.meshes[mi], 1000);
    s.meshes[mi].refcount = 1;
    printf("grade 1000x1000: %u vértices, %u triângulos (%.0f ms para montar)\n", s.meshes[mi].vert_count, s.meshes[mi].tri_count,
           (tl_time_seconds() - t0) * 1e3);
    Object* o = scene_new_object(&s, OBJ_MESH, "Grid", v3(0, 0, 0));
    o->mesh = mi;
    scene_select_only(&s, 0);
    for (int r = 0; r < 3; r++) {
        t0 = tl_time_seconds();
        scene_duplicate_selected(&s);
        double dup = tl_time_seconds() - t0;
        t0 = tl_time_seconds();
        scene_duplicate_selected_ex(&s, true);
        double linked = tl_time_seconds() - t0;
        printf("Shift+D do objeto: %.1f ms; Alt+D: %.3f ms\n", dup * 1e3, linked * 1e3);
        int freed[8];
        scene_select_all(&s);
        s.objects[0].selected = false;
        int n = scene_delete_selected(&s, freed, 8);
        for (int i = 0; i < n; i++) mesh_free(&s.meshes[freed[i]]);
        scene_select_only(&s, 0);
    }
    Mesh* m = &s.meshes[s.objects[0].mesh];
    for (int r = 0; r < 3; r++) {
        Mesh e;
        mesh_copy(&e, m);
        mesh_select_all(&e, false);
        for (uint32_t v = 0; v < e.vert_count / 2; v++) e.vsel[v] = true; // the bottom half
        t0 = tl_time_seconds();
        uint32_t added = mesh_duplicate_selected(&e);
        double dup = tl_time_seconds() - t0;
        t0 = tl_time_seconds();
        mesh_rebuild(&e);
        printf("Shift+D no Modo Edição (metade, %u vértices, %u faces novas): %.1f ms (o mesh_rebuild sozinho: %.1f ms)\n",
               added, e.face_count - m->face_count, dup * 1e3, (tl_time_seconds() - t0) * 1e3);
        mesh_free(&e);
    }
    char dir[] = "clipboard_bench", err[256] = "";
    io_make_dir(dir);
    t0 = tl_time_seconds();
    clipboard_objects_copy(&s, dir, err, sizeof err);
    double copy = tl_time_seconds() - t0;
    t0 = tl_time_seconds();
    clipboard_objects_wait();
    double write = tl_time_seconds() - t0 + copy;
    t0 = tl_time_seconds();
    clipboard_objects_paste(&s, dir, err, sizeof err);
    double paste = tl_time_seconds() - t0;
    clipboard_free();
    Scene b;
    scene_init_empty(&b);
    t0 = tl_time_seconds();
    clipboard_objects_paste(&b, dir, err, sizeof err);
    double paste_file = tl_time_seconds() - t0;
    printf("Ctrl+C: %.1f ms (arquivo pronto em %.0f ms); Ctrl+V no mesmo processo: %.1f ms; de outro processo: %.0f ms\n",
           copy * 1e3, write * 1e3, paste * 1e3, paste_file * 1e3);
    scene_clear(&b);
    scene_clear(&s);
    return 0;
}
