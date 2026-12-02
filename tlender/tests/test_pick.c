// Mesh picking and bone overlays (2026-10-21): face -> bone regions, Detect Controls, rays against the deformed mesh,
// faces assigned by hand, the .tlend v13 lines, and the bone overlays' picking (included by test_core.c after
// test_usability.c, whose tube, chain and view helpers it uses).
#include "face_rig.h"
#include "meshpick.h"

// Weights by height: every vertex of the tube in the group of the bone at its height (each bone 1 m long), and half
// of it in the next bone's group within 0.15 m of a joint, so faces near the joints have two candidates.
static void pick_height_weights(Mesh* m, const Armature* a, int count) {
    for (int b = 0; b < count; b++) mesh_vgroup_add(m, a->bones[b].name);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float z = m->co[v].z;
        int b = (int)floorf(z);
        if (b < 0) b = 0;
        if (b >= count) b = count - 1;
        mesh_set_weight(m, b, v, 1.0f);
        float above = (float)(b + 1) - z;
        if (above < 0.15f && b + 1 < count) {
            mesh_set_weight(m, b, v, 0.6f);
            mesh_set_weight(m, b + 1, v, 0.4f);
        }
    }
    mesh_weights_changed(m);
}

// A tube 4 m tall deformed by a chain DEF.0..3 driven by controls: DEF.0 is the child of CTRL.root, DEF.1 copies
// MCH.1 that copies the rotation of CTRL.1, DEF.2 has only a deform parent, DEF.3 is the child of MCH.3 that copies
// CTRL.3. Returns the tube; *arm the armature object.
static int pick_rig(Scene* s, int* arm, int around, int rings) {
    int tube = add_tube(s, around, rings, 4.0f, v3(0, 0, 0));
    int ai = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[ai]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "DEF.0");
    a->bones[0].tail = v3(0, 0, 1);
    for (int b = 1; b < 4; b++) {
        char n[16];
        snprintf(n, sizeof n, "DEF.%d", b);
        int nb = armature_add_bone(a, n, v3(0, 0, (float)b), v3(0, 0, (float)(b + 1)));
        armature_set_bone_parent(a, nb, nb - 1, true);
    }
    int root = armature_add_bone(a, "CTRL.root", v3(0, 0, 0), v3(0, -1, 0));
    int c1 = armature_add_bone(a, "CTRL.1", v3(0, 0, 1), v3(0, 0, 2)); // controls on their deform bones: no offset at rest
    int m1 = armature_add_bone(a, "MCH.1", v3(0, 0, 1), v3(0, 0, 2));
    int c3 = armature_add_bone(a, "CTRL.3", v3(0, 0, 3), v3(0, 0, 4));
    int m3 = armature_add_bone(a, "MCH.3", v3(0, 0, 3), v3(0, 0, 4));
    int ctrl_bones[5] = { root, c1, m1, c3, m3 };
    for (int k = 0; k < 5; k++) a->bones[ctrl_bones[k]].deform = false;
    armature_set_bone_parent(a, 0, root, false);
    armature_set_bone_parent(a, 3, m3, false);
    int k = bone_constraint_add(&a->bones[1], CON_COPY_TRANSFORMS);
    snprintf(a->bones[1].cons[k].target, sizeof a->bones[1].cons[k].target, "MCH.1");
    k = bone_constraint_add(&a->bones[m1], CON_COPY_ROTATION);
    snprintf(a->bones[m1].cons[k].target, sizeof a->bones[m1].cons[k].target, "CTRL.1");
    k = bone_constraint_add(&a->bones[m3], CON_COPY_TRANSFORMS);
    snprintf(a->bones[m3].cons[k].target, sizeof a->bones[m3].cons[k].target, "CTRL.3");
    armature_update(a);
    Mesh* m = &s->meshes[s->objects[tube].mesh];
    pick_height_weights(m, a, 4);
    s->objects[tube].deform_modifier = true;
    s->objects[tube].deform_armature = ai;
    a->mesh_pick = true;
    scene_evaluate(s, -1);
    *arm = ai;
    return tube;
}

// Side face of the tube whose center (at rest) is at height z, facing +X roughly.
static uint32_t tube_face_at(const Mesh* m, float z) {
    uint32_t best = 0;
    float bd = 1e30f;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] != 4) continue;
        vec3 c = mesh_face_center(m, f);
        float d = fabsf(c.z - z) + fabsf(c.y) * 2.0f + (c.x < 0.0f ? 10.0f : 0.0f);
        if (d < bd) {
            bd = d;
            best = f;
        }
    }
    return best;
}

static void test_pick_regions_and_controls(void) {
    printf("seleção pela malha: regiões, detectar controles, atribuição manual\n");
    static Scene s;
    scene_init_empty(&s);
    int arm;
    int tube = pick_rig(&s, &arm, 16, 40);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    MeshPick mp = { 0 };
    // Regions: every side face inside a bone's span goes to that bone's control (none chosen yet: the rig's own, found
    // from its constraints and parents: meshpick_control).
    const int32_t* fc = meshpick_face_controls(&mp, &s, arm, tube);
    CHECK(fc != NULL, "tabela face -> osso");
    int wrong = 0, checked = 0;
    for (uint32_t f = 0; fc && f < m->face_count; f++) {
        if (m->face_size[f] != 4) continue;
        float z = mesh_face_center(m, f).z;
        float frac = z - floorf(z);
        if (frac < 0.25f || frac > 0.75f) continue;
        checked++;
        wrong += fc[f] != meshpick_control(a, (int)floorf(z));
    }
    CHECK(checked > 100 && wrong == 0, "faces no meio de cada osso vão para o controle dele (%d de %d erradas)", wrong, checked);
    CHECK(meshpick_control(a, 0) == armature_find_bone(a, "CTRL.root") && meshpick_control(a, 1) == armature_find_bone(a, "CTRL.1"),
          "sem detectar: o controle vem da própria rig (relatório #91)");
    // A face with one ring at the joint blend (0.6 / 0.4) and one fully in DEF.0: the largest sum wins.
    uint32_t fj = tube_face_at(m, 0.85f);
    CHECK(fc && fc[fj] == meshpick_control(a, 0), "perto da junta: o osso de maior peso somado (%d)", fc ? fc[fj] : -9);
    // Detect Controls
    int changed = meshpick_detect_controls(a);
    int root = armature_find_bone(a, "CTRL.root"), c1 = armature_find_bone(a, "CTRL.1"), c3 = armature_find_bone(a, "CTRL.3");
    CHECK(changed == 3, "detectar controles muda 3 ossos (%d)", changed);
    CHECK(strcmp(a->bones[0].pick_bone, "CTRL.root") == 0, "DEF.0 -> pai que não deforma (%s)", a->bones[0].pick_bone);
    CHECK(strcmp(a->bones[1].pick_bone, "CTRL.1") == 0, "DEF.1 -> Copy Transforms -> Copy Rotation (%s)", a->bones[1].pick_bone);
    CHECK(a->bones[2].pick_bone[0] == '\0', "DEF.2 sem controle: ele mesmo (%s)", a->bones[2].pick_bone);
    CHECK(strcmp(a->bones[3].pick_bone, "CTRL.3") == 0, "DEF.3 -> pai MCH -> Copy Transforms (%s)", a->bones[3].pick_bone);
    CHECK(meshpick_detect_controls(a) == 0, "detectar de novo não muda nada");
    CHECK(meshpick_control(a, 1) == c1 && meshpick_control(a, 2) == 2 && meshpick_control(a, -1) == -1, "controle de cada osso");
    fc = meshpick_face_controls(&mp, &s, arm, tube); // the controls changed: the table follows
    uint32_t f0 = tube_face_at(m, 0.5f), f1 = tube_face_at(m, 1.5f), f2 = tube_face_at(m, 2.5f), f3 = tube_face_at(m, 3.5f);
    CHECK(fc && fc[f0] == root && fc[f1] == c1 && fc[f2] == 2 && fc[f3] == c3, "a tabela leva ao controle de cada região");
    // Highlight ranges: the triangles of a control are a range of one index buffer covering the whole mesh.
    const uint32_t* idx = NULL;
    uint32_t n = 0, first = 0, count = 0, total = 0;
    uint64_t key = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (meshpick_highlight(&mp, tube, b, &idx, &n, &key, &first, &count)) total += count;
    CHECK(n == m->tri_count * 3 && total == n, "destaque: os triângulos de cada controle somam a malha (%u de %u)", total, n);
    CHECK(meshpick_highlight(&mp, tube, c1, &idx, &n, &key, &first, &count) && count > 0 && count % 3 == 0,
          "faixa do CTRL.1 no buffer de índices");
    // Faces assigned by hand win over the weights; "" gives them back.
    mesh_select_all(m, false);
    mesh_select_face(m, f0, true);
    mesh_select_face(m, f2, true);
    CHECK(mesh_pick_assign(m, "CTRL.3") == 2, "atribuir 2 faces selecionadas");
    fc = meshpick_face_controls(&mp, &s, arm, tube);
    CHECK(fc && fc[f0] == c3 && fc[f2] == c3 && fc[f1] == c1, "faces atribuídas vão para o osso escolhido");
    CHECK(strcmp(mesh_pick_face_bone(m, f0), "CTRL.3") == 0 && mesh_pick_face_bone(m, f1) == NULL, "nome atribuído por face");
    mesh_pick_rename(m, "CTRL.3", "CTRL.top");
    CHECK(strcmp(mesh_pick_face_bone(m, f2), "CTRL.top") == 0, "renomear leva a atribuição junto");
    mesh_pick_rename(m, "CTRL.top", "CTRL.3");
    mesh_select_all(m, false);
    mesh_select_face(m, f2, true);
    CHECK(mesh_pick_assign(m, "") == 1, "voltar ao automático");
    fc = meshpick_face_controls(&mp, &s, arm, tube);
    CHECK(fc && fc[f2] == 2 && fc[f0] == c3 && m->pick_name_count == 1, "a face volta ao osso de maior peso");
    mesh_select_all(m, false);
    CHECK(mesh_pick_select(m, "CTRL.3") == 1 && mesh_face_selected(m, f0), "selecionar as faces de um osso");
    // A copy (undo) keeps the assignments.
    Mesh copy;
    mesh_copy(&copy, m);
    CHECK(copy.pick_name_count == 1 && mesh_pick_face_bone(&copy, f0) && strcmp(mesh_pick_face_bone(&copy, f0), "CTRL.3") == 0,
          "cópia da malha mantém as faces atribuídas");
    mesh_free(&copy);
    // Deleting faces keeps the others' assignments in place.
    meshpick_free(&mp);
    scene_clear(&s);
}

static void test_pick_rays(void) {
    printf("seleção pela malha: raio na malha deformada, BVH e refit\n");
    static Scene s;
    scene_init_empty(&s);
    int arm;
    int tube = pick_rig(&s, &arm, 24, 64);
    Armature* a = object_armature(&s, &s.objects[arm]);
    meshpick_detect_controls(a);
    // Pose: the top half bends 90 degrees toward -Y about the joint at z = 2 (DEF.2's head).
    float q[4];
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(90.0f), q);
    mat4 bend = mat4_mul(mat4_translate(v3(0, 0, 2)), mat4_mul(mat4_from_quat(q), mat4_translate(v3(0, 0, -2))));
    armature_set_pose_matrix(a, 2, mat4_mul(bend, a->bones[2].pose));
    int c3b = armature_find_bone(a, "CTRL.3"); // DEF.3 follows CTRL.3 (through MCH.3): it bends the same way
    armature_set_pose_matrix(a, c3b, mat4_mul(bend, a->bones[c3b].pose));
    armature_update(a);
    scene_evaluate(&s, -1);
    const Object* o = &s.objects[tube];
    const Mesh* dm = object_eval_mesh(&s, o);
    CHECK(dm != &s.meshes[o->mesh], "a malha está deformada");
    MeshPick mp = { 0 };
    MeshPickHit hit;
    // The bent part now lies along -Y at z ~ 2: a ray from above at y = -1.5 hits it (DEF.3 region -> CTRL.3), and a
    // ray at the rest place of the top (x 0, z 3.5, from +X) misses.
    int c3 = armature_find_bone(a, "CTRL.3");
    bool h = meshpick_ray(&mp, &s, arm, v3(0, -1.6f, 10.0f), v3(0, 0, -1), &hit);
    CHECK(h && hit.object == tube && hit.count > 0 && hit.bones[0] == c3, "raio na parte dobrada pega o CTRL.3 (%d)",
          h && hit.count ? hit.bones[0] : -9);
    CHECK(fabsf(hit.t - (10.0f - 2.5f)) < 0.05f, "distância do acerto (%.3f)", hit.t);
    CHECK(!meshpick_ray(&mp, &s, arm, v3(5, 0, 3.5f), v3(-1, 0, 0), &hit), "onde o topo estava em repouso não há nada");
    // Near a joint: two candidates, the heavier first.
    h = meshpick_ray(&mp, &s, arm, v3(5, 0, 0.906f), v3(-1, 0, 0), &hit);
    int root = armature_find_bone(a, "CTRL.root"), c1 = armature_find_bone(a, "CTRL.1");
    CHECK(h && hit.count == 2 && hit.bones[0] == root && hit.bones[1] == c1, "perto da junta: dois candidatos em ordem");
    // A hidden control is not offered.
    a->bones[c1].hide = true;
    h = meshpick_ray(&mp, &s, arm, v3(5, 0, 0.906f), v3(-1, 0, 0), &hit);
    CHECK(h && hit.count == 1 && hit.bones[0] == root, "controle oculto fica de fora");
    a->bones[c1].hide = false;
    // The BVH against the brute force test on the deformed mesh, then again after a new pose (refit).
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            quat_from_axis_angle(v3(0, 1, 0), TL_DEG2RAD(40.0f), q);
            mat4 lean = mat4_mul(mat4_translate(v3(0, 0, 1)), mat4_mul(mat4_from_quat(q), mat4_translate(v3(0, 0, -1))));
            armature_set_pose_matrix(a, 1, mat4_mul(lean, a->bones[1].pose));
            armature_update(a);
            scene_evaluate(&s, -1);
        }
        int bad = 0;
        uint32_t seed = 12345u;
        for (int r = 0; r < 300; r++) {
            float u[4];
            for (int k = 0; k < 4; k++) {
                seed = seed * 1664525u + 1013904223u;
                u[k] = (float)(seed >> 8) / 16777216.0f;
            }
            float ang = u[0] * 2.0f * TL_PI;
            vec3 ro = v3(6.0f * cosf(ang), 6.0f * sinf(ang), 4.0f * u[1]);
            vec3 target = v3(u[2] - 0.5f, -1.5f * u[3], 4.0f * u[1] * 0.8f);
            vec3 rd = v3_norm(v3_sub(target, ro));
            uint32_t face = 0;
            float tb = object_ray_hit(&s, o, ro, rd, &face);
            bool hb = meshpick_ray(&mp, &s, arm, ro, rd, &hit);
            bool any = hb || hit.object >= 0;
            if ((tb >= 0.0f) != (hit.object >= 0)) bad++;
            else if (tb >= 0.0f && fabsf(tb - hit.t) > 1e-4f * (1.0f + tb)) bad++;
            (void)any;
        }
        CHECK(bad == 0, "BVH igual ao teste de força bruta, %s (%d de 300 diferentes)", pass ? "depois do refit" : "construída",
              bad);
    }
    MeshPickStats st = meshpick_stats();
    CHECK(st.bvh_nodes > 0 && st.refit_ms >= 0.0, "estatísticas (nós %u)", st.bvh_nodes);
    meshpick_free(&mp);
    scene_clear(&s);
}

static void test_pick_rigid_and_overlays(void) {
    printf("seleção pela malha: malha filha de osso; sobreposições de ossos\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, -0.8f));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 1.6f);
    int ctrl = armature_add_bone(a, "Ctrl", v3(1, 0, 0), v3(1, 0, 1));
    a->bones[ctrl].deform = false;
    snprintf(a->bones[0].pick_bone, sizeof a->bones[0].pick_bone, "Ctrl");
    a->mesh_pick = true;
    armature_update(a);
    scene_update_world(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    scene_update_world(&s);
    CHECK(scene_set_parent(&s, cube, arm, PARENT_BONE, "Bone", PARENT_SET_OBJECT), "cubo filho do osso");
    scene_evaluate(&s, -1);
    CHECK(meshpick_uses(&s, cube, arm), "malha filha de osso entra na seleção pela malha");
    MeshPick mp = { 0 };
    MeshPickHit hit;
    bool h = meshpick_ray(&mp, &s, arm, v3(0, -10, 0.2f), v3(0, 1, 0), &hit);
    CHECK(h && hit.object == cube && hit.count == 1 && hit.bones[0] == ctrl, "clique no cubo seleciona o controle do osso pai");
    meshpick_free(&mp);

    // Bone overlays and object picking: bones over the mesh win like In Front; with bones hidden they can't be clicked.
    View3D v = front_view();
    float sx, sy;
    view3d_project(&v, v3(0, 0, 0.3f), &sx, &sy);
    CHECK(view3d_pick(&v, &s, sx, sy) == cube, "sem sobreposição: o cubo ganha");
    v.bones_over = true;
    CHECK(view3d_pick(&v, &s, sx, sy) == arm, "ossos por cima da malha: a armature ganha");
    int list[8];
    int n = view3d_pick_all(&v, &s, sx, sy, 12.0f, list, 8);
    CHECK(n >= 2 && list[0] == arm, "ossos por cima: a armature vem primeiro na lista");
    v.show_bones = false;
    CHECK(view3d_pick(&v, &s, sx, sy) == cube, "ossos ocultos não pegam o clique");
    n = view3d_pick_all(&v, &s, sx, sy, 12.0f, list, 8);
    bool has_arm = false;
    for (int k = 0; k < n; k++) has_arm |= list[k] == arm;
    CHECK(!has_arm, "ossos ocultos fora da lista");

    // Object Mode picks the armature on its bones' shapes, not only near the head-tail lines (suggestion 8): the
    // leftmost point of a big circle control around the body, outside the cube.
    v.show_bones = true;
    v.bones_over = false;
    a->show_shapes = true;
    a->bones[0].shape = BSHAPE_CIRCLE;
    a->bones[0].shape_scale = 4.0f;
    armature_update(a);
    scene_evaluate(&s, -1);
    vec3 pts[TL_BONE_SHAPE_MAX_POINTS], far = v3(0, 0, 0);
    int segs = bone_shape_lines(BSHAPE_CIRCLE, pts, TL_BONE_SHAPE_MAX_POINTS);
    mat4 sm = mat4_mul(object_matrix(&s.objects[arm]), bone_shape_matrix(a, 0));
    for (int k = 0; k < segs * 2; k++) {
        vec3 p = mat4_mul_point(sm, pts[k]);
        if (p.x < far.x) far = p;
    }
    CHECK(far.x < -1.5f, "o círculo passa da malha (x %.2f)", far.x);
    view3d_project(&v, far, &sx, &sy);
    CHECK(view3d_pick(&v, &s, sx, sy) == arm, "a forma do osso (círculo) fora da malha seleciona a armature");
    n = view3d_pick_all(&v, &s, sx, sy, 12.0f, list, 8);
    CHECK(n >= 1 && list[0] == arm, "a forma do osso também na lista do clique repetido");
    view3d_project(&v, v3(0, 0, 0.3f), &sx, &sy);
    CHECK(view3d_pick(&v, &s, sx, sy) == cube, "o osso dentro da malha continua atrás dela: o cubo ganha");
    scene_clear(&s);
}

static void test_pick_file_v13(void) {
    printf("seleção pela malha: arquivo .tlend v13\n");
    static Scene s, l;
    scene_init_empty(&s);
    int arm;
    int tube = pick_rig(&s, &arm, 8, 16);
    Armature* a = object_armature(&s, &s.objects[arm]);
    meshpick_detect_controls(a);
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    mesh_select_all(m, false);
    uint32_t f = tube_face_at(m, 0.5f);
    mesh_select_face(m, f, true);
    mesh_pick_assign(m, "CTRL 3 com espaço");
    const char* path = "tlender_test_pick_v13.tlend";
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, NULL, path, err, sizeof err), "abrir: %s", err);
    int la = -1;
    for (int i = 0; i < l.object_count; i++)
        if (l.objects[i].type == OBJ_ARMATURE) la = i;
    const Armature* b = la >= 0 ? object_armature_c(&l, &l.objects[la]) : NULL;
    CHECK(b && b->mesh_pick, "rig com a seleção pela malha ligada");
    CHECK(b && strcmp(b->bones[0].pick_bone, "CTRL.root") == 0 && b->bones[2].pick_bone[0] == '\0' &&
              strcmp(b->bones[3].pick_bone, "CTRL.3") == 0,
          "osso de controle de cada osso");
    const Mesh* lm = &l.meshes[l.objects[tube].mesh];
    CHECK(lm->pick_name_count == 1 && mesh_pick_face_bone(lm, f) && strcmp(mesh_pick_face_bone(lm, f), "CTRL 3 com espaço") == 0 &&
              mesh_pick_face_count(lm, NULL) == 1,
          "faces atribuídas à mão (nome com espaço)");
    remove(path);
    scene_clear(&l);
    scene_clear(&s);
}

// An IK/FK switch (relatório #91: "the controller, not the bone directly attached"): DEF.arm copies MCH.fk (influence
// 1) then MCH.ik (the switch); MCH.ik is in the chain of an IK to CTRL.hand_ik; MCH.fk follows CTRL.arm_fk. Clicking
// the arm selects the FK control in FK and the IK hand in IK; Detect Controls leaves it to the rig.
static void test_pick_ikfk_switch(void) {
    printf("seleção pela malha: o controle ativo de um switch IK/FK e o controle do IK\n");
    static Armature a;
    memset(&a, 0, sizeof a);
    armature_init(&a);
    int def = armature_add_bone(&a, "DEF.arm", v3(0, 0, 0), v3(0, 0, 1));
    int fk = armature_add_bone(&a, "MCH.fk", v3(0, 0, 0), v3(0, 0, 1)), ik = armature_add_bone(&a, "MCH.ik", v3(0, 0, 0), v3(0, 0, 1));
    int ikf = armature_add_bone(&a, "MCH.ik_fore", v3(0, 0, 1), v3(0, 0, 2));
    int cfk = armature_add_bone(&a, "CTRL.arm_fk", v3(0, 0, 0), v3(0, 0, 1)), hand = armature_add_bone(&a, "CTRL.hand_ik", v3(0, 0, 2), v3(0, 0, 2.3f));
    armature_set_bone_parent(&a, ikf, ik, true);
    int nd[5] = { fk, ik, ikf, cfk, hand };
    for (int k = 0; k < 5; k++) a.bones[nd[k]].deform = false;
    a.bones[def].deform = true;
    int k = bone_constraint_add(&a.bones[def], CON_COPY_TRANSFORMS);
    snprintf(a.bones[def].cons[k].target, sizeof a.bones[def].cons[k].target, "MCH.fk");
    int sw = bone_constraint_add(&a.bones[def], CON_COPY_TRANSFORMS);
    snprintf(a.bones[def].cons[sw].target, sizeof a.bones[def].cons[sw].target, "MCH.ik");
    k = bone_constraint_add(&a.bones[fk], CON_COPY_ROTATION);
    snprintf(a.bones[fk].cons[k].target, sizeof a.bones[fk].cons[k].target, "CTRL.arm_fk");
    k = bone_constraint_add(&a.bones[ikf], CON_IK);
    snprintf(a.bones[ikf].cons[k].target, sizeof a.bones[ikf].cons[k].target, "CTRL.hand_ik");
    a.bones[ikf].cons[k].chain = 2;
    a.bones[def].cons[sw].influence = 0.0f; // FK
    CHECK(meshpick_control(&a, def) == cfk, "FK: o braço seleciona o controle FK (%d)", meshpick_control(&a, def));
    a.bones[def].cons[sw].influence = 1.0f; // IK: the last copy wins
    CHECK(meshpick_control(&a, def) == hand, "IK: o braço seleciona a mão do IK, alvo da cadeia (%d)", meshpick_control(&a, def));
    CHECK(meshpick_control(&a, ikf) == hand && meshpick_control(&a, cfk) == cfk, "a cadeia do IK leva ao alvo; um controle a ele mesmo");
    meshpick_detect_controls(&a);
    CHECK(a.bones[def].pick_bone[0] == '\0', "detectar controles não grava um controle que muda com o switch (%s)", a.bones[def].pick_bone);
    a.bones[def].cons[sw].influence = 0.0f;
    CHECK(meshpick_control(&a, def) == cfk, "depois de detectar, o switch de volta em FK ainda vale");
    armature_free(&a);
}

// tlender_tests pick-scene <arquivo>: the control each deforming bone of every armature leads to (the automatic one, or
// the rigger's), and how many end on a bone that deforms (the click would select the bone itself).
static int pick_scene(const char* path) {
    static Scene s;
    char err[256] = "";
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    scene_evaluate(&s, -1);
    for (int o = 0; o < s.object_count; o++) {
        if (s.objects[o].type != OBJ_ARMATURE) continue;
        const Armature* a = object_armature(&s, &s.objects[o]);
        int def = 0, self = 0, shown = 0;
        printf("%s: %d ossos\n", s.objects[o].name, a->bone_count);
        for (int b = 0; b < a->bone_count; b++) {
            if (!a->bones[b].deform) continue;
            def++;
            int c = meshpick_control(a, b);
            self += c == b || (c >= 0 && a->bones[c].deform);
            const char* only = getenv("TLENDER_PICK_ONLY"); // only the bones whose name has this
            if (only && !strstr(a->bones[b].name, only)) continue;
            if (shown++ < 40) printf("  %-28s -> %s%s\n", a->bones[b].name, c >= 0 ? a->bones[c].name : "?", a->bones[b].pick_bone[0] ? " (do rigger)" : "");
        }
        printf("  %d ossos de deformação, %d ficam num osso que deforma\n", def, self);
        if (getenv("TLENDER_PICK_FACE")) { // what Detect from Rig puts on the face board (relatório #87)
            Armature* wa = object_armature(&s, &s.objects[o]);
            int fn = face_board_detect(wa);
            printf("  quadro do rosto detectado: %d controles:", fn);
            for (int i = 0; i < wa->face_board_count; i++)
                printf(" %s(%.2f,%.2f)", wa->face_board[i].label, wa->face_board[i].x, wa->face_board[i].y);
            printf("\n");
        }
        const char* look = getenv("TLENDER_PICK_BONE"); // a bone's constraints and parent, to follow its way by hand
        for (int b = 0; look && b < a->bone_count; b++) {
            if (strcmp(a->bones[b].name, look) != 0) continue;
            for (int step = 0, cur = b; step < 6 && cur >= 0; step++) {
                const Bone* bn = &a->bones[cur];
                printf("  %s (deforma %d, visível %d, pai %s):", bn->name, bn->deform, armature_bone_visible(a, cur),
                       bn->parent >= 0 ? a->bones[bn->parent].name : "-");
                int next = -1;
                for (int c = 0; c < bn->con_count; c++) {
                    printf(" [tipo %d %s infl %.2f -> %s cadeia %d]", bn->cons[c].type, bn->cons[c].enabled ? "on" : "off",
                           bn->cons[c].influence, bn->cons[c].target, bn->cons[c].chain);
                    int t = armature_find_bone(a, bn->cons[c].target);
                    if (t >= 0 && bn->cons[c].enabled && bn->cons[c].influence >= 0.5f) next = t;
                }
                printf("\n");
                cur = next;
            }
        }
    }
    scene_clear(&s);
    return 0;
}

static void test_pick_all(void) {
    test_pick_ikfk_switch();
    test_pick_regions_and_controls();
    test_pick_rays();
    test_pick_rigid_and_overlays();
    test_pick_file_v13();
}

// tlender_tests bench-pick: the weights-scene tube (128 x 1600, 205 k vertices) deformed by a chain of 24 bones: the
// face table, the BVH, its refit after a new pose, and the hover (one ray per mouse move).
static int bench_pick(void) {
    static Scene s;
    scene_init_empty(&s);
    int tube = add_tube(&s, 128, 1600, 8.0f, v3(0, 0, 0));
    int arm = add_chain(&s, 24, 8.0f, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    // Two bones per vertex, blended over each bone's length (24 bones over 8 m).
    for (int b = 0; b < a->bone_count; b++) mesh_vgroup_add(m, a->bones[b].name);
    float l = 8.0f / 24.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float x = m->co[v].z / l - 0.5f;
        int b0 = (int)floorf(x);
        float t = x - (float)b0;
        if (b0 < 0) mesh_set_weight(m, 0, v, 1.0f);
        else if (b0 >= 23) mesh_set_weight(m, 23, v, 1.0f);
        else {
            mesh_set_weight(m, b0, v, 1.0f - t);
            mesh_set_weight(m, b0 + 1, v, t);
        }
    }
    mesh_weights_changed(m);
    s.objects[tube].deform_modifier = true;
    s.objects[tube].deform_armature = arm;
    a->mesh_pick = true;
    scene_evaluate(&s, -1);
    printf("seleção pela malha: %u vértices, %u faces, %u triângulos, %d ossos, %d threads\n", m->vert_count, m->face_count,
           m->tri_count, a->bone_count, tl_cpu_count());
    MeshPick mp = { 0 };
    double t0 = tl_time_seconds();
    meshpick_face_controls(&mp, &s, arm, tube);
    double t_table = tl_time_seconds() - t0;
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 0, 1920, 1080, 1, 1);
    view3d_axis_view(&v, 1, false);
    v.ortho = false;
    v.target = v3(0, 0, 4);
    v.dist = 14.0f;
    view3d_update(&v);
    MeshPickHit hit;
    vec3 ro, rd;
    view3d_ray(&v, 960, 540, &ro, &rd);
    t0 = tl_time_seconds();
    meshpick_ray(&mp, &s, arm, ro, rd, &hit); // first hover: builds the BVH
    double t_first = tl_time_seconds() - t0;
    MeshPickStats st = meshpick_stats();
    printf("  tabela face -> controle: %.2f ms (medida interna %.2f ms)\n", t_table * 1000.0, st.table_ms);
    printf("  1o hover (constrói a BVH): %.2f ms (BVH %.2f ms, %u nós)\n", t_first * 1000.0, st.bvh_ms, st.bvh_nodes);
    // Hover: rays over the tube's screen area, as the mouse moves.
    int hits = 0, rays = 20000;
    t0 = tl_time_seconds();
    for (int r = 0; r < rays; r++) {
        float mx = 960.0f + 50.0f * sinf((float)r * 0.37f), my = 60.0f + 960.0f * (float)(r % 997) / 997.0f;
        view3d_ray(&v, mx, my, &ro, &rd);
        hits += meshpick_ray(&mp, &s, arm, ro, rd, &hit) ? 1 : 0;
    }
    double t_hover = (tl_time_seconds() - t0) / rays;
    printf("  hover: %.4f ms por raio (%d de %d acertos)\n", t_hover * 1000.0, hits, rays);
    // A new pose: the deformation changes, the next hover refits the BVH.
    float q[4];
    quat_from_axis_angle(v3(1, 0, 0), TL_DEG2RAD(30.0f), q);
    armature_set_pose_matrix(a, 12, mat4_mul(mat4_mul(mat4_translate(bone_pose_head(&a->bones[12])),
                                                      mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(bone_pose_head(&a->bones[12]), -1.0f)))),
                                             a->bones[12].pose));
    armature_update(a);
    t0 = tl_time_seconds();
    scene_evaluate(&s, -1);
    double t_deform = tl_time_seconds() - t0;
    view3d_ray(&v, 960, 540, &ro, &rd);
    t0 = tl_time_seconds();
    meshpick_ray(&mp, &s, arm, ro, rd, &hit);
    double t_refit_hover = tl_time_seconds() - t0;
    st = meshpick_stats();
    printf("  nova pose: deformação %.2f ms; 1o hover depois dela %.2f ms (refit %.2f ms)\n", t_deform * 1000.0,
           t_refit_hover * 1000.0, st.refit_ms);
    t0 = tl_time_seconds();
    for (int r = 0; r < 2000; r++) {
        float mx = 960.0f + 50.0f * sinf((float)r * 0.37f), my = 60.0f + 960.0f * (float)(r % 997) / 997.0f;
        view3d_ray(&v, mx, my, &ro, &rd);
        meshpick_ray(&mp, &s, arm, ro, rd, &hit);
    }
    printf("  hover depois do refit: %.4f ms por raio\n", (tl_time_seconds() - t0) / 2000.0 * 1000.0);
    meshpick_free(&mp);
    scene_clear(&s);
    return 0;
}
