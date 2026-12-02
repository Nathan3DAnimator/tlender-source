// Usability features (2026-10-21): picking that cycles through overlapping objects and bones, bones picked by their
// drawn shape (included by test_core.c).
#include "edit.h"

static View3D front_view(void) {
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1920, 1080, 1, 1);
    view3d_axis_view(&v, 1, false); // looking along +Y
    v.ortho = false;
    v.dist = 12.0f;
    view3d_update(&v);
    return v;
}

static void test_pick_cycle(void) {
    printf("seleção: objetos sobrepostos e ossos dentro da malha\n");
    static Scene s;
    scene_init_empty(&s);
    int near = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int far = scene_add_primitive(&s, PRIM_CUBE, v3(0, 6, 0)); // right behind it, seen from the front
    int arm = scene_add_armature(&s, v3(0, 0, -0.8f));         // a bone inside the near cube
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 1.6f);
    armature_update(a);
    scene_update_world(&s);
    View3D v = front_view();
    float sx, sy;
    view3d_project(&v, v3(0, 0, 0.3f), &sx, &sy);
    CHECK(view3d_pick(&v, &s, sx, sy) == near, "um clique pega o cubo da frente");
    int list[8];
    int n = view3d_pick_all(&v, &s, sx, sy, 12.0f, list, 8);
    CHECK(n == 3 && list[0] == near && list[1] == arm && list[2] == far,
          "da frente para trás: cubo, osso, cubo de trás (n=%d: %d %d %d)", n, n > 0 ? list[0] : -1, n > 1 ? list[1] : -1,
          n > 2 ? list[2] : -1);
    // In Front: the armature's bone wins over the mesh around it.
    a->in_front = true;
    CHECK(view3d_pick(&v, &s, sx, sy) == arm, "armature Na frente ganha da malha");
    a->in_front = false;

    // Bones: a click on the octahedron's body away from the head-tail line still hits it.
    int b1 = armature_add_bone(a, "B1", v3(0.6f, 0, 0), v3(0.6f, 0, 1.6f));
    armature_update(a);
    const Object* o = &s.objects[arm];
    float hx, hy, wx, wy;
    view3d_project(&v, mat4_mul_point(object_matrix(o), v3(0, 0, 0.16f)), &hx, &hy);  // a tenth of the way: widest
    view3d_project(&v, mat4_mul_point(object_matrix(o), v3(0.15f, 0, 0.16f)), &wx, &wy); // 0.15 m to the side
    float side_px = fabsf(wx - hx);
    int part = -1;
    CHECK(bone_pick(NULL, &v, o, a, false, hx + side_px, hy, 2.0f, &part) == 0 && part == 0,
          "clique no corpo do osso, a %.0f px da linha", side_px);
    CHECK(bone_pick(NULL, &v, o, a, false, hx - side_px * 3.0f, hy, 2.0f, NULL) < 0, "longe do corpo não pega");
    // Two bones under the mouse (their bodies overlap on screen): both listed, then cycling picks the other.
    int bones[4], parts[4];
    float mx = hx + side_px * 2.0f; // halfway between the two lines
    int nb = bone_pick_all(NULL, &v, o, a, false, mx, hy, 40.0f, bones, parts, 4);
    CHECK(nb == 2 && ((bones[0] == 0 && bones[1] == b1) || (bones[0] == b1 && bones[1] == 0)), "os dois ossos listados");
    // Edit Mode: the joint wins over the body.
    float jx, jy;
    view3d_project(&v, mat4_mul_point(object_matrix(o), a->bones[0].tail), &jx, &jy);
    CHECK(bone_pick(NULL, &v, o, a, true, jx, jy + 2.0f, 10.0f, &part) == 0 && part == 2, "junta (cauda) no Modo Edição");
    scene_clear(&s);
}

// A closed tube along Z (radius 0.5, 0..height): around x rings vertices, capped.
static int add_tube(Scene* s, int around, int rings, float height, vec3 at) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i <= rings; i++)
        for (int k = 0; k < around; k++) {
            float a = 2.0f * TL_PI * (float)k / (float)around;
            mesh_add_vert(m, v3(0.5f * cosf(a), 0.5f * sinf(a), height * (float)i / (float)rings));
        }
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < around; k++) {
            uint32_t a = (uint32_t)(i * around + k), b = (uint32_t)(i * around + (k + 1) % around);
            uint32_t f[4] = { a, b, b + (uint32_t)around, a + (uint32_t)around };
            mesh_add_face(m, f, 4);
        }
    uint32_t* cap = malloc(sizeof *cap * (size_t)around);
    for (int k = 0; k < around; k++) cap[k] = (uint32_t)(around - 1 - k);
    mesh_add_face(m, cap, (uint32_t)around);
    for (int k = 0; k < around; k++) cap[k] = (uint32_t)(rings * around + k);
    mesh_add_face(m, cap, (uint32_t)around);
    free(cap);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Tube", at);
    o->mesh = mi;
    return s->object_count - 1;
}

// A chain of bones up the Z axis, head at 0, each height/count long.
static int add_chain(Scene* s, int count, float height, vec3 at) {
    int arm = scene_add_armature(s, at);
    Armature* a = object_armature(s, &s->objects[arm]);
    float l = height / (float)count;
    a->bones[0].tail = v3(0, 0, l);
    for (int b = 1; b < count; b++) {
        int nb = armature_add_bone(a, "Bone", v3(0, 0, l * (float)b), v3(0, 0, l * (float)(b + 1)));
        armature_set_bone_parent(a, nb, nb - 1, true);
    }
    armature_update(a);
    return arm;
}

// tlender_tests bench-weights: automatic weights of a 64 x 800 tube (51 k vertices) with 24 bones.
static int bench_weights(void) {
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 64, 800, 8.0f, v3(0, 0, 0));
    int arm = add_chain(&s, 24, 8.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    printf("pesos automáticos: %u vértices, %d ossos\n", m->vert_count, object_armature(&s, &s.objects[arm])->bone_count);
    for (int run = 0; run < 3; run++) {
        double t0 = tl_time_seconds();
        armature_create_weights(object_armature(&s, &s.objects[arm]), mat4_identity(), m, WEIGHTS_AUTO);
        printf("  %.3f s\n", tl_time_seconds() - t0);
    }
    scene_clear(&s);
    return 0;
}

static void add_box_faces(Mesh* m, vec3 c, float h) {
    uint32_t v0 = m->vert_count;
    for (int k = 0; k < 8; k++)
        mesh_add_vert(m, v3(c.x + ((k & 1) ? h : -h), c.y + ((k & 2) ? h : -h), c.z + ((k & 4) ? h : -h)));
    static const uint32_t F[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (int f = 0; f < 6; f++) {
        uint32_t q[4] = { v0 + F[f][0], v0 + F[f][1], v0 + F[f][2], v0 + F[f][3] };
        mesh_add_face(m, q, 4);
    }
}

static void test_weights_job(void) {
    printf("pesos automáticos: job, peças sem visão dos ossos\n");
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 16, 40, 4.0f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    // A second piece in the same mesh, outside the tube: the tube's wall hides every bone from it.
    uint32_t island = m->vert_count;
    add_box_faces(m, v3(1.5f, 0, 2.5f), 0.2f);
    mesh_rebuild(m);
    int arm = add_chain(&s, 4, 4.0f, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    CHECK(armature_create_weights(a, mat4_identity(), m, WEIGHTS_AUTO) == 4 && m->vgroup_count == 4, "4 grupos");
    bool unit = true, island_ok = true;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float sum = 0.0f;
        for (int g = 0; g < m->vgroup_count; g++) sum += mesh_weight(m, g, v);
        unit &= fabsf(sum - 1.0f) < 1e-4f;
        if (v >= island) island_ok &= sum > 0.99f;
    }
    CHECK(unit, "os pesos somam 1 em todo vértice");
    CHECK(island_ok, "a peça escondida dos ossos recebe pesos (dos ossos mais próximos)");
    int g2 = mesh_vgroup_find(m, a->bones[2].name);
    CHECK(g2 >= 0 && mesh_weight(m, g2, island) > 0.5f, "a peça na altura do 3º osso segue ele (%.2f)",
          g2 >= 0 ? mesh_weight(m, g2, island) : -1.0f);
    // The job: progress, cancel, and a result that refuses a mesh with other vertices.
    WeightJob* j = weight_job_start(a, mat4_identity(), m);
    CHECK(j != NULL, "job iniciado");
    while (j && !weight_job_done(j)) tl_sleep_seconds(0.001);
    CHECK(j && weight_job_progress(j) > 0.999f, "progresso chega a 100%%");
    Mesh other;
    mesh_reset(&other);
    mesh_add_vert(&other, v3(0, 0, 0));
    CHECK(weight_job_apply(j, &other) == 0 && other.vgroup_count == 0, "outra malha (outro número de vértices) recusada");
    mesh_free(&other);
    weight_job_free(j);
    static Scene big;
    scene_init_empty(&big);
    int bt = add_tube(&big, 64, 400, 8.0f, v3(0, 0, 0));
    int ba = add_chain(&big, 24, 8.0f, v3(0, 0, 0));
    Mesh* bm = &big.meshes[big.objects[bt].mesh];
    j = weight_job_start(object_armature(&big, &big.objects[ba]), mat4_identity(), bm);
    weight_job_cancel(j);
    double t0 = tl_time_seconds();
    while (j && !weight_job_done(j) && tl_time_seconds() - t0 < 5.0) tl_sleep_seconds(0.001);
    CHECK(j && weight_job_done(j) && weight_job_apply(j, bm) == 0, "cancelado termina logo (%.0f ms) e não aplica",
          (tl_time_seconds() - t0) * 1000.0);
    weight_job_free(j);
    scene_clear(&big);
    scene_clear(&s);
}

static void test_vgroup_tools(void) {
    printf("grupos de vértices: atribuir, remover, limpar, selecionar\n");
    Mesh m;
    mesh_reset(&m);
    for (int i = 0; i < 6; i++) mesh_add_vert(&m, v3((float)i, 0, 0));
    int a = mesh_vgroup_add(&m, "A"), b = mesh_vgroup_add(&m, "B");
    mesh_select_all(&m, false);
    m.vsel[1] = m.vsel[2] = true;
    CHECK(mesh_vgroup_assign(&m, a, 0.5f) == 2 && mesh_weight(&m, a, 1) == 0.5f && mesh_weight(&m, a, 0) == 0.0f,
          "atribuir os selecionados com o peso");
    m.vsel[3] = true;
    mesh_vgroup_assign(&m, b, 1.0f);
    CHECK(mesh_vgroup_vert_count(&m, a) == 2 && mesh_vgroup_vert_count(&m, b) == 3, "contagem por grupo");
    mesh_select_all(&m, false);
    m.vsel[2] = true;
    CHECK(mesh_vgroup_unassign(&m, a, false) == 1 && mesh_weight(&m, a, 2) == 0.0f && mesh_weight(&m, a, 1) == 0.5f,
          "remover só os selecionados do grupo ativo");
    m.vsel[3] = true;
    CHECK(mesh_vgroup_unassign(&m, -1, false) == 2 && mesh_weight(&m, b, 3) == 0.0f && mesh_weight(&m, b, 1) == 1.0f,
          "remover os selecionados de todos os grupos");
    mesh_select_all(&m, false);
    CHECK(mesh_vgroup_select(&m, b, true) == 1 && m.vsel[1] && !m.vsel[0], "selecionar os vértices do grupo");
    CHECK(mesh_vgroup_select(&m, b, false) == 1 && !m.vsel[1], "desmarcar");
    CHECK(mesh_vgroup_unassign(&m, b, true) == 1 && mesh_vgroup_vert_count(&m, b) == 0 && mesh_vgroup_vert_count(&m, a) == 1,
          "limpar o grupo (todos os vértices saem dele)");
    mesh_free(&m);
}

static void test_rename_and_v9(void) {
    printf("renomear e .tlend v9 (cursor 3D, nome do modificador, rótulo de node)\n");
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    CHECK(strcmp(s.objects[b].name, "Cube.001") == 0, "segundo cubo: Cube.001");
    scene_rename_object(&s, b, "Cube");
    CHECK(strcmp(s.objects[b].name, "Cube.001") == 0, "nome em uso vira o menor .NNN livre (%s)", s.objects[b].name);
    scene_rename_object(&s, b, "Cube.007");
    CHECK(strcmp(s.objects[b].name, "Cube.007") == 0, "nome livre fica como foi digitado");
    scene_rename_object(&s, a, "Cube");
    CHECK(strcmp(s.objects[a].name, "Cube") == 0, "o próprio nome não conta como em uso");
    scene_rename_object(&s, a, "Caixa de som");
    CHECK(strcmp(s.objects[a].name, "Caixa de som") == 0, "nome com espaços");
    CHECK(strcmp(s.objects[a].deform_name, "Armature") == 0, "modificador começa como 'Armature'");
    snprintf(s.objects[a].deform_name, sizeof s.objects[a].deform_name, "Rig do braço");
    s.cursor = v3(1.5f, -2.0f, 0.25f);
    int mat = scene_add_material(&s, "Material");
    object_set_material(&s.objects[a], mat);
    NodeTree* t = s.materials[mat].tree;
    snprintf(t->nodes[0].label, sizeof t->nodes[0].label, "Pele do rosto");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_v9.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    static Scene l;
    CHECK(scene_load_file(&l, NULL, path, err, sizeof err), "abrir: %s", err);
    CHECK(l.object_count == 2 && strcmp(l.objects[a].name, "Caixa de som") == 0 && strcmp(l.objects[b].name, "Cube.007") == 0,
          "nomes preservados");
    CHECK(strcmp(l.objects[a].deform_name, "Rig do braço") == 0, "nome do modificador preservado (%s)", l.objects[a].deform_name);
    CHECK(fabsf(l.cursor.x - 1.5f) < 1e-6f && fabsf(l.cursor.y + 2.0f) < 1e-6f && fabsf(l.cursor.z - 0.25f) < 1e-6f,
          "cursor 3D preservado");
    CHECK(l.material_count == 1 && strcmp(l.materials[0].tree->nodes[0].label, "Pele do rosto") == 0 &&
          l.materials[0].tree->nodes[1].label[0] == '\0', "rótulo de node preservado (o outro continua vazio)");
    scene_clear(&l);
    scene_clear(&s);
    remove(path);
}

static void test_plane_constraint(void) {
    printf("transformar em dois eixos (Shift+X/Y/Z)\n");
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1920, 1080, 1, 1);
    view3d_update(&v); // the default view, from above at an angle
    float cx, cy;
    view3d_project(&v, v3(0, 0, 0), &cx, &cy);
    view3d_modal_begin(&v, MODAL_GRAB, v3(0, 0, 0), cx, cy);
    view3d_modal_toggle_plane(&v, 2); // XY: without Z
    view3d_modal_compute(&v, cx + 120.0f, cy + 60.0f, false);
    CHECK(fabsf(v.xf_delta.z) < 1e-4f && fabsf(v.xf_delta.x) + fabsf(v.xf_delta.y) > 0.5f, "mover no plano XY: Z fica (%.3f %.3f %.3f)",
          v.xf_delta.x, v.xf_delta.y, v.xf_delta.z);
    // The point under the mouse stays under it: the move follows the floor exactly.
    vec3 moved = v.xf_delta;
    float mx2, my2;
    view3d_project(&v, moved, &mx2, &my2);
    CHECK(fabsf(mx2 - (cx + 120.0f)) < 0.5f && fabsf(my2 - (cy + 60.0f)) < 0.5f, "o ponto acompanha o mouse no plano");
    view3d_modal_toggle_axis(&v, 0);
    CHECK(v.plane < 0 && v.axis == 0, "X depois de Shift+Z vira o eixo X");
    view3d_modal_finish(&v);
    view3d_modal_begin(&v, MODAL_SCALE, v3(0, 0, 0), cx + 100.0f, cy);
    view3d_modal_toggle_plane(&v, 0); // YZ
    view3d_modal_compute(&v, cx + 200.0f, cy, false);
    vec3 f = view3d_modal_scale_factors(&v);
    CHECK(fabsf(f.x - 1.0f) < 1e-5f && fabsf(f.y - 2.0f) < 1e-3f && fabsf(f.z - 2.0f) < 1e-3f, "escalar Y e Z juntos (%.2f %.2f %.2f)",
          f.x, f.y, f.z);
    view3d_modal_finish(&v);
    view3d_modal_begin(&v, MODAL_ROTATE, v3(0, 0, 0), cx, cy);
    view3d_modal_toggle_plane(&v, 2); // about X (horizontal motion) and Y (vertical)
    view3d_modal_compute(&v, cx + 50.0f, cy, false);
    vec3 p = view3d_modal_apply_point(&v, v3(0, 1, 0));
    CHECK(fabsf(p.x) < 1e-4f && fabsf(p.y - cosf(0.5f)) < 1e-3f && fabsf(p.z - sinf(0.5f)) < 1e-3f,
          "rotacionar em X pelo movimento horizontal (%.3f %.3f %.3f)", p.x, p.y, p.z);
    view3d_modal_finish(&v);
    CHECK(v.plane < 0, "terminar limpa o plano");
}

static void test_add_in_edit_mode(void) {
    printf("adicionar malha no Modo Edição (no cursor 3D)\n");
    Mesh m, cube;
    mesh_reset(&m);
    mesh_build_primitive(&m, PRIM_PLANE);
    mesh_select_all(&m, true);
    mesh_reset(&cube);
    mesh_build_primitive(&cube, PRIM_CUBE);
    // The object sits at (1, 0, 0) scaled 2x; the cursor at (5, 0, 0) is (2, 0, 0) in its space.
    mat4 model = mat4_trs(v3(1, 0, 0), v3(0, 0, 0), v3(2, 2, 2)), inv;
    mat4_inverse(model, &inv);
    uint32_t v0 = m.vert_count, f0 = m.face_count;
    CHECK(mesh_append(&m, &cube, mat4_mul(inv, mat4_translate(v3(5, 0, 0))), 1), "anexar");
    CHECK(m.vert_count == v0 + 8 && m.face_count == f0 + 6, "8 vértices e 6 faces a mais");
    bool sel = true;
    for (uint32_t i = 0; i < m.vert_count; i++) sel &= m.vsel[i] == (i >= v0);
    CHECK(sel, "só a malha nova fica selecionada");
    vec3 c = v3(0, 0, 0);
    for (uint32_t i = v0; i < m.vert_count; i++) c = v3_add(c, mat4_mul_point(model, m.co[i]));
    c = v3_scale(c, 1.0f / 8.0f);
    CHECK(fabsf(c.x - 5.0f) < 1e-4f && fabsf(c.y) < 1e-4f && fabsf(c.z) < 1e-4f, "centro no cursor (%.3f %.3f %.3f)", c.x, c.y, c.z);
    vec3 e = v3_sub(mat4_mul_point(model, m.co[v0 + 1]), mat4_mul_point(model, m.co[v0]));
    CHECK(fabsf(v3_len(e) - 2.0f) < 1e-4f, "tamanho do mundo como no Modo Objeto (aresta de %.3f m)", v3_len(e));
    CHECK(m.face_mat[f0] == 1 && m.face_mat[0] == 0, "faces novas no slot ativo");
    mesh_free(&cube);
    mesh_free(&m);
}

static void test_walk(void) {
    printf("navegação em primeira pessoa (olhar e andar)\n");
    View3D v;
    view3d_init(&v);
    view3d_update(&v);
    vec3 eye = v.eye;
    view3d_look(&v, 120.0f, -40.0f);
    view3d_update(&v);
    CHECK(v3_len(v3_sub(v.eye, eye)) < 1e-3f, "olhar gira em volta do olho (ele fica parado)");
    vec3 fwd = v.forward;
    view3d_walk(&v, 2.0f, 0.0f, 0.0f);
    view3d_update(&v);
    vec3 moved = v3_sub(v.eye, eye);
    CHECK(fabsf(v3_len(moved) - 2.0f) < 1e-3f && v3_dot(v3_norm(moved), fwd) > 0.999f, "W anda 2 m para onde olha");
    eye = v.eye;
    view3d_walk(&v, 0.0f, 1.0f, 0.5f);
    view3d_update(&v);
    moved = v3_sub(v.eye, eye);
    CHECK(fabsf(moved.z - 0.5f) < 1e-3f && fabsf(v3_dot(moved, v.right) - 1.0f) < 1e-3f, "D anda para a direita, E sobe em Z");

    // Inside the camera: the view stays the camera's, and a camera placed at the view sees what the view sees.
    printf("navegação em primeira pessoa dentro da câmera\n");
    view3d_set_rect(&v, 0, 0, 1600, 900, 1, 1);
    vec3 cpos = v3(7, -6, 5), cfwd = v3_norm(v3(-7, 6, -4));
    view3d_enter_camera(&v, cpos, cfwd, 0.4f, 0.225f);
    view3d_look(&v, 30.0f, 10.0f);
    view3d_walk(&v, 1.0f, 0.5f, 0.25f);
    CHECK(v.camera_view, "olhar e andar não saem da vista da câmera");
    view3d_update(&v);
    mat4 cm = view3d_camera_matrix(&v);
    vec3 at = v3(cm.m[12], cm.m[13], cm.m[14]), look_dir = v3_scale(v3(cm.m[8], cm.m[9], cm.m[10]), -1.0f);
    CHECK(v3_len(v3_sub(at, v.eye)) < 1e-4f && v3_dot(look_dir, v.forward) > 0.99999f, "câmera no olho, olhando para frente");
    CHECK(fabsf(v3_dot(v3(cm.m[0], cm.m[1], cm.m[2]), v.right) - 1.0f) < 1e-4f && fabsf(cm.m[2]) < 1e-5f,
          "eixo X da câmera = direita da vista, nivelado");
    View3D back;
    view3d_init(&back);
    view3d_set_rect(&back, 0, 0, 1600, 900, 1, 1);
    view3d_enter_camera(&back, at, look_dir, 0.4f, 0.225f); // what app_view_camera does next frame
    view3d_update(&back);
    CHECK(v3_len(v3_sub(back.eye, v.eye)) < 1e-3f && v3_dot(back.forward, v.forward) > 0.99999f,
          "ler a câmera de volta dá a mesma vista");
}

// tlender_tests weights-scene <file>: a 128 x 1600 tube (205 k vertices) and a chain of 24 bones, to try the
// automatic weights in the background in the app (Ctrl+P > With Automatic Weights takes over a second there).
static int make_weights_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    add_tube(&s, 128, 1600, 8.0f, v3(0, 0, 0));
    add_chain(&s, 24, 8.0f, v3(0, 0, 0));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// #166: the scene's camera (Blender's scene.camera). Adding or selecting other objects kept swapping the view (and the
// render) to the first camera of the list when the active object stopped being a camera.
static void test_scene_camera(void) {
    printf("câmera da cena: adicionar e selecionar não trocam a câmera (#166)\n");
    static Scene s;
    scene_init_default(&s);
    int cam1 = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam1 = i;
    CHECK(cam1 >= 0 && scene_camera_object(&s) < 0 && render_find_camera(&s) == cam1, "sem câmera escolhida: a de antes (a primeira)");
    int cam2 = scene_add_camera(&s, v3(0, -5, 1), v3(TL_DEG2RAD(90.0f), 0, 0));
    CHECK(cam2 >= 0 && render_find_camera(&s) == cam2, "sem câmera escolhida: a câmera ativa, como antes");
    scene_set_camera(&s, cam1);
    CHECK(render_find_camera(&s) == cam1, "escolhida, a câmera da cena vale mesmo com outra câmera ativa (Blender)");
    scene_set_camera(&s, cam2); // Numpad 0 com ela selecionada / Ctrl+Numpad 0
    CHECK(render_find_camera(&s) == cam2, "a câmera escolhida é a da cena");
    int plane = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)); // o relatório: Shift+A > Plano
    CHECK(s.active == plane && render_find_camera(&s) == cam2, "adicionar um plano não troca a câmera (era a 1a da lista)");
    scene_select_only(&s, 0);
    s.active = 0;
    CHECK(render_find_camera(&s) == cam2, "selecionar outro objeto não troca a câmera");
    scene_rename_object(&s, cam2, "Close");
    CHECK(strcmp(s.camera, "Close") == 0 && render_find_camera(&s) == cam2, "renomear a câmera mantém ela na cena");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool saved = scene_save_file(&s, &v, "tlender_test_scene_camera.tlend", err, sizeof err);
    static Scene t;
    scene_init_empty(&t);
    bool loaded = saved && scene_load_file(&t, &v, "tlender_test_scene_camera.tlend", err, sizeof err);
    CHECK(loaded && strcmp(t.camera, "Close") == 0 && render_find_camera(&t) == cam2, "o .tlend v100 guarda a câmera da cena (%s)", err);
    s.objects[cam2].hide_render = true;
    CHECK(render_find_camera(&s) != cam2, "câmera escondida do render não filma");
    scene_clear(&t);
    scene_clear(&s);
    remove("tlender_test_scene_camera.tlend");
}

static void test_usability_all(void) {
    test_walk();
    test_scene_camera();
    test_add_in_edit_mode();
    test_plane_constraint();
    test_rename_and_v9();
    test_vgroup_tools();
    test_pick_cycle();
    test_weights_job();
}
