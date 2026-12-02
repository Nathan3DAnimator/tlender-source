// Custom bone shapes and bone colors (2026-10-22): Blender 4's effective colors, the shape matrix, clicks on shapes
// (lines and faces), loose edges, the .tlend v20 lines, renaming / removing shape objects, Symmetrize with mirrored
// shape objects (included by test_core.c after test_usability.c, whose front_view it uses).
#include "bone_shape.h"

// Widgets as Rigify makes them, hidden: "WGT-circle" (12 loose edges, radius 1 in the XZ plane), "WGT-box" (a cube
// with faces, x and z -0.5..0.5, y 0..1) and the empty "WGT-axes" (size 0.3). Returns the circle; the box and the
// empty follow it.
static int bs_add_widgets(Scene* s) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i < 12; i++) {
        float t = 2.0f * TL_PI * (float)i / 12.0f;
        mesh_add_vert(m, v3(cosf(t), 0.0f, sinf(t)));
    }
    mesh_rebuild(m);
    for (uint32_t i = 0; i < 12; i++) mesh_add_loose_edge(m, i, (i + 1) % 12);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "WGT-circle", v3(4, 0, 0));
    o->mesh = mi;
    o->visible = false;
    o->hide = true; // visible comes from hide and the collections (scene_colls_update)
    int circle = s->object_count - 1;
    mi = scene_alloc_mesh(s);
    m = &s->meshes[mi];
    for (int k = 0; k < 8; k++) mesh_add_vert(m, v3((k & 1) ? 0.5f : -0.5f, (k & 2) ? 1.0f : 0.0f, (k & 4) ? 0.5f : -0.5f));
    static const uint32_t quads[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int f = 0; f < 6; f++) mesh_add_face(m, quads[f], 4);
    mesh_rebuild(m);
    m->refcount = 1;
    o = scene_new_object(s, OBJ_MESH, "WGT-box", v3(5, 0, 0));
    o->mesh = mi;
    o->visible = false;
    o->hide = true; // visible comes from hide and the collections (scene_colls_update)
    o = scene_new_object(s, OBJ_EMPTY, "WGT-axes", v3(6, 0, 0));
    o->empty_size = 0.3f;
    o->visible = false;
    o->hide = true; // visible comes from hide and the collections (scene_colls_update)
    return circle;
}

static bool bs_close3(vec3 a, vec3 b) { return fabsf(a.x - b.x) < 1e-6f && fabsf(a.y - b.y) < 1e-6f && fabsf(a.z - b.z) < 1e-6f; }

static float bs_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static void test_bs_colors(void) {
    printf("ossos: cores do Blender 4 (osso, pose, personalizadas)\n");
    Armature a;
    armature_init(&a);
    int b = armature_add_bone(&a, "B", v3(0, 0, 0), v3(0, 0, 1));
    Bone* bone = &a.bones[b];
    float n[3], s[3], c[3];
    CHECK(!bone_display_colors(bone, true, n, s, c) && !bone_display_colors(bone, false, n, s, c), "padrão: sem cores");
    bone->color = 3;
    CHECK(bone_display_colors(bone, true, n, s, c) && fabsf(n[0] - 0x1e / 255.0f) < 1e-6f && fabsf(c[1] - 0xef / 255.0f) < 1e-6f,
          "THEME03 do osso");
    bone->pose_color = TL_BONE_COLOR_CUSTOM;
    bone->pose_color_custom[0][0] = 0.25f;
    bone->pose_color_custom[2][2] = 0.75f;
    CHECK(bone_display_colors(bone, true, n, s, c) && n[0] == 0.25f && c[2] == 0.75f, "a cor da pose ganha na pose");
    CHECK(bone_display_colors(bone, false, n, s, c) && fabsf(n[0] - 0x1e / 255.0f) < 1e-6f, "no Modo Edição, a do osso");
    bone->pose_color = 18;
    CHECK(bone_display_colors(bone, true, n, s, c) && n[0] == 0.0f && s[1] == 0.0f && c[2] == 0.0f,
          "THEME18 é preto no tema padrão");
    CHECK(strcmp(bone_color_name(TL_BONE_COLOR_CUSTOM), "Personalizada") == 0 && strcmp(bone_color_name(20), "Tema 20") == 0,
          "nomes dos conjuntos");
    armature_free(&a);
}

static void test_bs_matrix(void) {
    printf("ossos: matriz da forma customizada\n");
    Armature a;
    armature_init(&a);
    int b = armature_add_bone(&a, "B", v3(0, 0, 0), v3(0, 0, 2));
    int x = armature_add_bone(&a, "X", v3(1, 0, 0), v3(1, 1, 0));
    a.bones[x].loc = v3(0.1f, 0.2f, 0.3f);
    armature_update(&a);
    Bone* bone = &a.bones[b];
    CHECK(bs_mat_diff(bone_shape_matrix(&a, b), mat4_mul(bone->pose, mat4_scale(v3(2, 2, 2)))) < 1e-6f,
          "sem deslocamento: a pose vezes o comprimento");
    bone->shape_offset = v3(0.1f, -0.2f, 0.3f);
    bone->shape_rotation = v3(0.4f, -0.5f, 0.6f);
    bone->shape_scale_xyz = v3(1.5f, 0.5f, 2.0f);
    mat4 want = mat4_mul(bone->pose, mat4_mul(mat4_translate(bone->shape_offset),
                                              mat4_mul(mat4_euler_xyz(bone->shape_rotation), mat4_scale(v3(3.0f, 1.0f, 4.0f)))));
    CHECK(bs_mat_diff(bone_shape_matrix(&a, b), want) < 1e-5f, "T · R(XYZ) · S(escala × comprimento)");
    bone->shape_bone_length = false;
    snprintf(bone->shape_xform, sizeof bone->shape_xform, "X");
    want = mat4_mul(a.bones[x].pose, mat4_mul(mat4_translate(bone->shape_offset),
                                              mat4_mul(mat4_euler_xyz(bone->shape_rotation), mat4_scale(bone->shape_scale_xyz))));
    CHECK(bs_mat_diff(bone_shape_matrix(&a, b), want) < 1e-5f, "na pose de outro osso, sem o comprimento");
    armature_rename_bone(&a, x, "Y");
    CHECK(strcmp(bone->shape_xform, "Y") == 0, "renomear o osso de transformação");
    armature_free(&a);
}

static void test_bs_pick(void) {
    printf("ossos: clique na forma customizada (arestas soltas, faces, vazio)\n");
    static Scene s;
    scene_init_empty(&s);
    int circle = bs_add_widgets(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 1);
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "WGT-circle");
    // Seen from the front, the circle around the bone stands on the XZ plane of the bone: x right, z toward the viewer
    a->bones[0].shape_rotation = v3(TL_PI * 0.5f, 0, 0);
    armature_update(a);
    scene_update_world(&s);
    View3D v = front_view();
    const Object* o = &s.objects[arm];
    mat4 world = mat4_mul(object_matrix(o), bone_shape_matrix(a, 0));
    float px, py, cx, cy;
    view3d_project(&v, mat4_mul_point(world, s.meshes[s.objects[circle].mesh].co[0]), &px, &py);
    view3d_project(&v, mat4_mul_point(world, v3(0, 0, 0)), &cx, &cy);
    int part = -1;
    CHECK(bone_pick(&s, &v, o, a, false, px + 2.0f, py, 4.0f, &part) == 0, "clique na linha do círculo");
    CHECK(bone_pick(&s, &v, o, a, false, cx, cy, 4.0f, NULL) < 0, "o centro do círculo vazio não pega (o osso não aparece)");
    CHECK(bone_pick(NULL, &v, o, a, false, cx, cy, 4.0f, NULL) == 0, "sem a cena: o osso normal");
    CHECK(bone_pick(&s, &v, o, a, true, cx, cy, 4.0f, NULL) == 0, "no Modo Edição: o osso normal");
    a->show_shapes = false;
    CHECK(bone_pick(&s, &v, o, a, false, cx, cy, 4.0f, NULL) == 0, "sobreposição de formas desligada: o osso");
    a->show_shapes = true;
    // A box with faces: solid inside, unless Wireframe
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "WGT-box");
    a->bones[0].shape_rotation = v3(0, 0, 0);
    world = mat4_mul(object_matrix(o), bone_shape_matrix(a, 0));
    view3d_project(&v, mat4_mul_point(world, v3(0.1f, 0.5f, 0.1f)), &cx, &cy);
    CHECK(bone_pick(&s, &v, o, a, false, cx, cy, 1.0f, NULL) == 0, "dentro da face da caixa");
    a->bones[0].shape_wireframe = true;
    CHECK(bone_pick(&s, &v, o, a, false, cx, cy, 1.0f, NULL) < 0, "em arame, o meio da face não pega");
    // The empty: its axes
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "WGT-axes");
    world = mat4_mul(object_matrix(o), bone_shape_matrix(a, 0));
    view3d_project(&v, mat4_mul_point(world, v3(0.3f, 0, 0)), &px, &py);
    CHECK(bone_pick(&s, &v, o, a, false, px - 1.0f, py, 3.0f, NULL) == 0, "na ponta do eixo X do vazio");
    // Names: a missing object (or one of another type) draws the bone
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "Nada");
    view3d_project(&v, mat4_mul_point(object_matrix(o), v3(0, 0, 0.5f)), &cx, &cy); // the bone's middle
    CHECK(bone_shape_object(&s, a, 0) < 0 && bone_pick(&s, &v, o, a, false, cx, cy, 4.0f, NULL) == 0, "objeto que não existe");
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "%s", s.objects[arm].name);
    CHECK(bone_shape_object(&s, a, 0) < 0, "uma armature não é forma");
    // Resolution by hash: many objects and bones
    for (int i = 0; i < 200; i++) scene_new_object(&s, OBJ_EMPTY, "Extra", v3(0, 0, 0));
    for (int i = 0; i < 50; i++) {
        char n[16];
        snprintf(n, sizeof n, "b%d", i);
        int nb = armature_add_bone(a, n, v3(0, 0, 0), v3(0, 1, 0));
        snprintf(a->bones[nb].shape_object, sizeof a->bones[nb].shape_object, "%s", (i % 3) == 0 ? "WGT-box" : (i % 3) == 1 ? "Extra.050" : "x");
    }
    int* res = malloc(sizeof(int) * (size_t)a->bone_count);
    bool same = res && bone_shape_resolve(&s, a, res);
    for (int b = 0; same && b < a->bone_count; b++) same = res[b] == bone_shape_object(&s, a, b);
    CHECK(same, "resolução por hash igual à busca linear");
    free(res);
    scene_clear(&s);
}

static void test_bs_loose_edges(void) {
    printf("malhas: arestas soltas\n");
    Mesh m;
    mesh_reset(&m);
    for (int i = 0; i < 6; i++) mesh_add_vert(&m, v3((float)i, 0, 0));
    uint32_t tri[3] = { 0, 1, 2 };
    mesh_add_face(&m, tri, 3);
    mesh_rebuild(&m);
    uint32_t pairs[5][2] = { { 0, 1 }, { 2, 3 }, { 3, 4 }, { 4, 3 }, { 4, 5 } }; // a face edge and a repeat stay out
    mesh_add_loose_pairs(&m, (const uint32_t(*)[2])pairs, 5);
    CHECK(m.loose_count == 3 && m.edge_count == 3, "arestas soltas: %u (as da face e as repetidas ficam de fora)", m.loose_count);
    mesh_rebuild(&m);
    CHECK(m.loose_count == 3, "o rebuild mantém as soltas");
    Mesh c;
    mesh_reset(&c);
    mesh_copy(&c, &m);
    CHECK(c.loose_count == 3 && c.loose[2][0] == 4 && c.loose[2][1] == 5, "cópia");
    mesh_free(&c);
    for (uint32_t i = 0; i < m.vert_count; i++) m.vsel[i] = i == 5;
    mesh_delete(&m, SELECT_VERTEX);
    CHECK(m.vert_count == 5 && m.loose_count == 2, "apagar um vértice leva a aresta (%u vértices, %u soltas)", m.vert_count,
          m.loose_count);
    for (uint32_t i = 0; i < m.vert_count; i++) m.vsel[i] = i < 3;
    mesh_delete(&m, SELECT_FACE);
    CHECK(m.face_count == 0 && m.loose_count == 2 && m.vert_count == 3, "apagar a face mantém os vértices das soltas (%u)",
          m.vert_count);
    mesh_free(&m);
}

static void test_bs_file(void) {
    printf("ossos: formas e cores no .tlend v20\n");
    static Scene s, t;
    scene_init_empty(&s);
    bs_add_widgets(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    int x = armature_add_bone(a, "X", v3(1, 0, 0), v3(1, 0, 1));
    Bone* b = &a->bones[0];
    snprintf(b->shape_object, sizeof b->shape_object, "WGT-circle");
    snprintf(b->shape_xform, sizeof b->shape_xform, "X");
    b->shape_offset = v3(0.1f, 0.2f, 0.3f);
    b->shape_rotation = v3(0.4f, 0.5f, 0.6f);
    b->shape_scale_xyz = v3(2, 3, 4);
    b->shape_bone_length = false;
    b->shape_wireframe = true;
    b->shape_wire_width = 2.5f;
    b->color = TL_BONE_COLOR_CUSTOM;
    b->color_custom[1][2] = 0.125f;
    b->pose_color = 17;
    a->bones[x].pose_color = TL_BONE_COLOR_CUSTOM;
    a->bones[x].pose_color_custom[2][0] = 0.5f;
    a->show_shapes = false;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_boneshapes.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    CHECK(ok, "salvar: %s", err);
    ok = ok && scene_load_file(&t, &v, path, err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    tl_remove_file(path);
    int ta = -1;
    for (int i = 0; i < t.object_count; i++)
        if (t.objects[i].type == OBJ_ARMATURE) ta = i;
    const Armature* r = ta >= 0 ? object_armature_c(&t, &t.objects[ta]) : NULL;
    CHECK(r && r->bone_count == 2, "armature lida");
    if (r) {
        const Bone* c = &r->bones[0];
        CHECK(strcmp(c->shape_object, "WGT-circle") == 0 && strcmp(c->shape_xform, "X") == 0, "objeto e osso da forma");
        CHECK(bs_close3(c->shape_offset, b->shape_offset) && bs_close3(c->shape_rotation, b->shape_rotation) &&
                  bs_close3(c->shape_scale_xyz, b->shape_scale_xyz) && !c->shape_bone_length && c->shape_wireframe &&
                  c->shape_wire_width == 2.5f,
              "deslocamentos e opções da forma");
        CHECK(c->color == TL_BONE_COLOR_CUSTOM && c->color_custom[1][2] == 0.125f && c->pose_color == 17 &&
                  r->bones[1].pose_color == TL_BONE_COLOR_CUSTOM && r->bones[1].pose_color_custom[2][0] == 0.5f &&
                  r->bones[1].color == 0,
              "cores do osso e da pose");
        CHECK(!r->show_shapes, "sobreposição de formas");
        const Bone* d = &r->bones[1];
        CHECK(!d->shape_object[0] && d->shape_bone_length && d->shape_wire_width == 1.0f, "osso sem forma: os padrões");
    }
    int wc = -1;
    for (int i = 0; i < t.object_count; i++)
        if (strcmp(t.objects[i].name, "WGT-circle") == 0) wc = i;
    CHECK(wc >= 0 && t.meshes[t.objects[wc].mesh].loose_count == 12 && !t.objects[wc].visible, "arestas soltas e o objeto oculto");
    scene_clear(&t);
    scene_clear(&s);
}

static void test_bs_upkeep(void) {
    printf("ossos: renomear e apagar objetos-forma, Simetrizar com formas espelhadas\n");
    static Scene s;
    scene_init_empty(&s);
    int circle = bs_add_widgets(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].shape_object, sizeof a->bones[0].shape_object, "WGT-circle");
    scene_rename_object(&s, circle, "WGT-ring");
    CHECK(strcmp(a->bones[0].shape_object, "WGT-ring") == 0, "renomear o objeto: o osso segue");
    scene_select_only(&s, circle);
    scene_delete_selected(&s, NULL, 0);
    arm = s.object_count - 1;
    a = object_armature(&s, &s.objects[arm]);
    CHECK(a && !a->bones[0].shape_object[0], "apagar o objeto: o osso perde a forma");
    // Symmetrize: the mirrored object when it exists, the same otherwise; the transform bone mirrored
    Object* l = scene_new_object(&s, OBJ_EMPTY, "WGT-hand.L", v3(0, 0, 0));
    l->visible = false;
    l->hide = true;
    Object* wr = scene_new_object(&s, OBJ_EMPTY, "WGT-hand.R", v3(0, 0, 0));
    wr->visible = false;
    wr->hide = true;
    a = object_armature(&s, &s.objects[arm]);
    int h = armature_add_bone(a, "hand.L", v3(0.5f, 0, 1), v3(0.8f, 0, 1));
    int tx = armature_add_bone(a, "hand_tx.L", v3(0.5f, 0, 1), v3(0.5f, 0.3f, 1));
    int f = armature_add_bone(a, "foot.L", v3(0.2f, 0, 0), v3(0.2f, -0.3f, 0));
    snprintf(a->bones[h].shape_object, sizeof a->bones[h].shape_object, "WGT-hand.L");
    snprintf(a->bones[h].shape_xform, sizeof a->bones[h].shape_xform, "hand_tx.L");
    snprintf(a->bones[f].shape_object, sizeof a->bones[f].shape_object, "WGT-box");
    a->bones[h].pose_color = 4;
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = b == h || b == tx || b == f;
    int made = armature_symmetrize_ex(&s, a, -1);
    int hr = armature_find_bone(a, "hand.R"), fr = armature_find_bone(a, "foot.R");
    CHECK(made == 3 && hr >= 0 && fr >= 0, "simetrizar: %d ossos", made);
    if (hr >= 0 && fr >= 0) {
        CHECK(strcmp(a->bones[hr].shape_object, "WGT-hand.R") == 0 && strcmp(a->bones[hr].shape_xform, "hand_tx.R") == 0 &&
                  a->bones[hr].pose_color == 4,
              "mão direita: objeto e osso espelhados, a mesma cor");
        CHECK(strcmp(a->bones[fr].shape_object, "WGT-box") == 0, "sem objeto espelhado: o mesmo objeto");
    }
    // Regenerating an auto-rig keeps the rigger's shape and pose color
    Bone dst, src;
    memset(&dst, 0, sizeof dst);
    memset(&src, 0, sizeof src);
    bone_shape_defaults(&dst);
    src = a->bones[h];
    bone_copy_display(&dst, &src);
    CHECK(strcmp(dst.shape_object, "WGT-hand.L") == 0 && dst.pose_color == 4 && strcmp(dst.shape_xform, "hand_tx.L") == 0,
          "cópia da exibição (regenerar mantém)");
    scene_clear(&s);
}

static void test_blend_rigify_all(void); // test_blend_import.c

static void test_bone_shapes_all(void) {
    test_bs_colors();
    test_bs_matrix();
    test_bs_pick();
    test_bs_loose_edges();
    test_bs_file();
    test_bs_upkeep();
}
