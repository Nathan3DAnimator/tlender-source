// Parenting, armatures (rest/pose matrices against Blender's), the Armature modifier, automatic weights, bone keys,
// .tlend v8 and the Weight Paint brush (included by test_core.c).
#include "armature.h"
#include "wpaint.h"

static bool near3(vec3 a, vec3 b, float eps) { return fabsf(a.x - b.x) < eps && fabsf(a.y - b.y) < eps && fabsf(a.z - b.z) < eps; }

static bool near_mat(mat4 a, mat4 b, float eps) {
    for (int i = 0; i < 16; i++)
        if (fabsf(a.m[i] - b.m[i]) > eps) return false;
    return true;
}

static vec3 col3(mat4 m, int c) { return v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]); }

static void test_parenting(void) {
    printf("parentesco\n");
    Scene s;
    scene_init_empty(&s);
    int parent = scene_add_primitive(&s, PRIM_CUBE, v3(2, 0, 0));
    int child = scene_add_primitive(&s, PRIM_CUBE, v3(0, 3, 0));
    s.objects[parent].rot = v3(0, 0, TL_DEG2RAD(90.0f));
    s.objects[parent].scale = v3(2, 2, 2);
    s.objects[child].rot = v3(TL_DEG2RAD(30.0f), 0, 0);
    mat4 before = object_matrix(&s.objects[child]);
    CHECK(scene_set_parent(&s, child, parent, PARENT_OBJECT, NULL, PARENT_SET_OBJECT), "Ctrl+P > Objeto");
    CHECK(near_mat(object_matrix(&s.objects[child]), before, 1e-5f), "o filho fica no lugar (inverso guardado)");
    CHECK(near3(s.objects[child].loc, v3(0, 3, 0), 1e-6f), "a transformação local não muda");
    CHECK(!scene_set_parent(&s, parent, child, PARENT_OBJECT, NULL, PARENT_SET_OBJECT), "ciclo recusado");
    // Moving the parent moves the child with it.
    s.objects[parent].loc = v3(5, 0, 0);
    scene_update_world(&s);
    vec3 w = object_world_pos(&s.objects[child]);
    CHECK(near3(w, v3(3, 3, 0), 1e-5f), "o filho segue o pai: (%.3f, %.3f, %.3f)", w.x, w.y, w.z);
    // Alt+P > Clear and Keep Transformation: the world matrix stays, the parent goes.
    mat4 world = object_matrix(&s.objects[child]);
    scene_clear_parent(&s, child, true);
    CHECK(s.objects[child].parent < 0 && near_mat(object_matrix(&s.objects[child]), world, 1e-4f), "limpar mantendo a transformação");
    // Without Inverse: the local transform becomes relative to the parent (the child moves).
    s.objects[child].loc = v3(1, 0, 0);
    s.objects[child].rot = v3(0, 0, 0);
    s.objects[child].scale = v3(1, 1, 1);
    scene_set_parent(&s, child, parent, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
    w = object_world_pos(&s.objects[child]);
    CHECK(near3(w, v3(5, 2, 0), 1e-5f), "sem inverso: (1,0,0) local vira (5,2,0): (%.3f, %.3f, %.3f)", w.x, w.y, w.z);
    // Keep Transform: an object with a parent moved to another keeps its world matrix.
    int other = scene_add_empty(&s, v3(0, 0, 7));
    s.objects[other].rot = v3(0, TL_DEG2RAD(45.0f), 0);
    world = object_matrix(&s.objects[child]);
    scene_set_parent(&s, child, other, PARENT_OBJECT, NULL, PARENT_SET_KEEP);
    CHECK(s.objects[child].parent == other && near_mat(object_matrix(&s.objects[child]), world, 1e-4f), "manter transformação");
    int gc = scene_add_empty(&s, v3(0, 0, 1));
    scene_set_parent(&s, gc, child, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
    s.objects[other].loc = v3(0, 0, 10);
    scene_update_world(&s);
    mat4 expect = mat4_mul(object_matrix(&s.objects[child]), object_local_matrix(&s.objects[gc]));
    CHECK(near_mat(object_matrix(&s.objects[gc]), expect, 1e-4f), "neto segue o filho");
    // Parents are evaluated first whatever the object order: here every child comes before its parent.
    {
        Scene h;
        scene_init_empty(&h);
        for (int i = 0; i < 3; i++) scene_add_empty(&h, v3(1, 0, 0));
        scene_set_parent(&h, 1, 2, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
        scene_set_parent(&h, 0, 1, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE);
        h.objects[2].loc = v3(10, 0, 0);
        scene_update_world(&h);
        vec3 p = object_world_pos(&h.objects[0]);
        CHECK(near3(p, v3(12, 0, 0), 1e-5f), "filhos antes dos pais na lista: (%.2f, %.2f, %.2f)", p.x, p.y, p.z);
        scene_clear(&h);
    }
    // Delete the parent: children stay where they are, without one; the indices are remapped.
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == other;
    mat4 cw = object_matrix(&s.objects[child]);
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    int ci = child < other ? child : child - 1, gi = gc < other ? gc : gc - 1;
    CHECK(s.objects[ci].parent < 0 && near_mat(object_matrix(&s.objects[ci]), cw, 1e-4f), "pai excluído: filho fica no lugar");
    CHECK(s.objects[gi].parent == ci, "neto continua no filho (índice remapeado)");
    // Duplicate parent and child: the copy of the child follows the copy of the parent.
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == ci || i == gi;
    int count = s.object_count;
    scene_duplicate_selected(&s);
    CHECK(s.object_count == count + 2, "duplicados");
    int copy_c = -1, copy_g = -1;
    for (int i = count; i < s.object_count; i++) {
        if (s.objects[i].type == OBJ_MESH) copy_c = i;
        else copy_g = i;
    }
    CHECK(copy_c >= 0 && copy_g >= 0 && s.objects[copy_g].parent == copy_c, "a cópia do neto aponta para a cópia do filho");
    scene_clear(&s);
}

static void test_bone_matrices(void) {
    printf("ossos (matrizes do Blender)\n");
    // Blender's Add > Armature bone (head 0, tail +Z): matrix_local columns X (1,0,0), Y (0,0,1), Z (0,-1,0).
    mat4 r = bone_rest_matrix(v3(0, 0, 0), v3(0, 0, 1), 0.0f);
    CHECK(near3(col3(r, 0), v3(1, 0, 0), 1e-6f) && near3(col3(r, 1), v3(0, 0, 1), 1e-6f) && near3(col3(r, 2), v3(0, -1, 0), 1e-6f),
          "osso para +Z como no Blender");
    // Along +X: Blender gives X (0,-1,0), Y (1,0,0), Z (0,0,1).
    r = bone_rest_matrix(v3(0, 0, 0), v3(2, 0, 0), 0.0f);
    CHECK(near3(col3(r, 0), v3(0, -1, 0), 1e-6f) && near3(col3(r, 1), v3(1, 0, 0), 1e-6f) && near3(col3(r, 2), v3(0, 0, 1), 1e-6f),
          "osso para +X");
    // Pointing down -Y (the special case): X (-1,0,0), Y (0,-1,0), Z (0,0,1).
    r = bone_rest_matrix(v3(0, 0, 0), v3(0, -1, 0), 0.0f);
    CHECK(near3(col3(r, 0), v3(-1, 0, 0), 1e-6f) && near3(col3(r, 1), v3(0, -1, 0), 1e-6f), "osso para -Y");
    // Roll turns X and Z about the bone; bone_roll_from_z recovers it.
    r = bone_rest_matrix(v3(1, 2, 3), v3(1, 2, 4), TL_DEG2RAD(90.0f));
    CHECK(near3(col3(r, 0), v3(0, 1, 0), 1e-5f) && near3(col3(r, 2), v3(1, 0, 0), 1e-5f) && near3(col3(r, 3), v3(1, 2, 3), 1e-6f),
          "rolagem de 90°: X (%.2f,%.2f,%.2f)", r.m[0], r.m[1], r.m[2]);
    float roll = bone_roll_from_z(v3(1, 2, 3), v3(1, 2, 4), col3(r, 2));
    CHECK(fabsf(roll - TL_DEG2RAD(90.0f)) < 1e-4f, "rolagem recuperada: %.3f", TL_RAD2DEG(roll));

    // A chain: rotating the root 90° about its X bends the child with it.
    Armature a;
    armature_init(&a);
    int b0 = armature_add_bone(&a, "Bone", v3(0, 0, 0), v3(0, 0, 1));
    int b1 = armature_add_bone(&a, "Bone", v3(0, 0, 1), v3(0, 0, 2));
    CHECK(strcmp(a.bones[b1].name, "Bone.001") == 0, "nomes únicos: %s", a.bones[b1].name);
    armature_set_bone_parent(&a, b1, b0, true);
    armature_update(&a);
    CHECK(near3(bone_pose_tail(&a.bones[b1]), v3(0, 0, 2), 1e-6f), "pose de repouso = rest");
    float q[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 }; // 90° about the bone's local X (world X here)
    memcpy(a.bones[b0].quat, q, sizeof q);
    armature_update(&a);
    vec3 t0 = bone_pose_tail(&a.bones[b0]), t1 = bone_pose_tail(&a.bones[b1]);
    // Local X of the root is world X; turning +Y (the bone, world +Z) toward local +Z (world -Y).
    CHECK(near3(t0, v3(0, -1, 0), 1e-5f) && near3(t1, v3(0, -2, 0), 1e-5f), "cadeia girada: (%.2f,%.2f,%.2f) (%.2f,%.2f,%.2f)",
          t0.x, t0.y, t0.z, t1.x, t1.y, t1.z);
    // Pose matrix -> channel round trip, then the child's own rotation.
    mat4 target = a.bones[b1].pose;
    float q1[4] = { cosf(0.3f), 0, 0, sinf(0.3f) };
    memcpy(a.bones[b1].quat, q1, sizeof q1);
    armature_update(&a);
    mat4 posed = a.bones[b1].pose;
    quat_identity(a.bones[b1].quat);
    armature_update(&a);
    CHECK(near_mat(a.bones[b1].pose, target, 1e-5f), "sem rotação volta à pose anterior");
    armature_set_pose_matrix(&a, b1, posed);
    armature_update(&a);
    CHECK(near_mat(a.bones[b1].pose, posed, 1e-4f) && fabsf(fabsf(a.bones[b1].quat[3]) - sinf(0.3f)) < 1e-4f,
          "matriz de pose -> canal");
    // Rest Position ignores the pose.
    a.rest_position = true;
    armature_update(&a);
    CHECK(near3(bone_pose_tail(&a.bones[b1]), v3(0, 0, 2), 1e-6f), "posição de repouso");
    a.rest_position = false;
    // Extrude from the selected tail: a connected child, the new tail selected.
    armature_select_all(&a, 1, true);
    a.bones[b1].select_tail = true;
    CHECK(armature_extrude(&a) == 1 && a.bone_count == 3 && a.bones[2].parent == b1 && a.bones[2].connected &&
          a.bones[2].select_tail, "extrudar");
    // Delete the middle bone: its child moves up to the root, unconnected.
    armature_select_all(&a, 1, true);
    a.bones[b1].select = true;
    CHECK(armature_delete_selected(&a) == 1 && a.bone_count == 2 && a.bones[1].parent == 0 && !a.bones[1].connected,
          "excluir osso do meio");
    armature_free(&a);
}

// A column of quads along Z (0..4 m), 1 m wide: for deformation and heat weights.
static int add_column(Scene* s, int rings) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int i = 0; i <= rings; i++) {
        float z = 4.0f * (float)i / (float)rings;
        mesh_add_vert(m, v3(-0.5f, -0.5f, z));
        mesh_add_vert(m, v3(0.5f, -0.5f, z));
        mesh_add_vert(m, v3(0.5f, 0.5f, z));
        mesh_add_vert(m, v3(-0.5f, 0.5f, z));
    }
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < 4; k++) {
            uint32_t a = (uint32_t)(i * 4 + k), b = (uint32_t)(i * 4 + (k + 1) % 4);
            uint32_t f[4] = { a, b, b + 4, a + 4 };
            mesh_add_face(m, f, 4);
        }
    uint32_t bottom[4] = { 3, 2, 1, 0 }, top[4] = { (uint32_t)rings * 4, (uint32_t)rings * 4 + 1, (uint32_t)rings * 4 + 2,
                                                       (uint32_t)rings * 4 + 3 };
    mesh_add_face(m, bottom, 4);
    mesh_add_face(m, top, 4);
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Column", v3(0, 0, 0));
    o->mesh = mi;
    return s->object_count - 1;
}

static void test_deform(void) {
    printf("modificador Armature e pesos automáticos\n");
    Scene s;
    scene_init_empty(&s);
    int col = add_column(&s, 8);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 2);
    int b1 = armature_add_bone(a, "Upper", v3(0, 0, 2), v3(0, 0, 4));
    armature_set_bone_parent(a, b1, 0, true);
    armature_update(a);
    // Ctrl+P > With Automatic Weights: the column under the armature, the bone heat in its groups.
    s.active = arm;
    Mesh* m = &s.meshes[s.objects[col].mesh];
    scene_set_parent(&s, col, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[col].deform_modifier = true;
    s.objects[col].deform_armature = arm;
    mat4 rel = mat4_mul(mat4_identity(), object_matrix(&s.objects[arm]));
    double t0 = tl_time_seconds();
    int groups = armature_create_weights(a, rel, m, WEIGHTS_AUTO);
    printf("    pesos automáticos: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
    CHECK(groups == 2 && m->vgroup_count == 2 && strcmp(m->vgroups[1].name, "Upper") == 0, "um grupo por osso de deformação");
    int g0 = mesh_vgroup_find(m, "Bone"), g1 = mesh_vgroup_find(m, "Upper");
    float w_bottom = mesh_weight(m, g0, 0), w_top = mesh_weight(m, g1, 8 * 4), w_bottom1 = mesh_weight(m, g1, 0);
    CHECK(w_bottom > 0.9f && w_top > 0.9f && w_bottom1 < 0.1f, "base no osso de baixo (%.2f), topo no de cima (%.2f)", w_bottom,
          w_top);
    bool unit = true; // the heat solutions sum to 1 on every vertex (constant heat is the system's solution)
    for (uint32_t v = 0; v < m->vert_count; v++) unit &= fabsf(mesh_weight(m, g0, v) + mesh_weight(m, g1, v) - 1.0f) < 0.02f;
    CHECK(unit, "os pesos somam 1 em cada vértice");
    float mid0 = mesh_weight(m, g0, 4 * 4), mid1 = mesh_weight(m, g1, 4 * 4); // the joint ring, z = 2
    CHECK(fabsf(mid0 - mid1) < 0.2f && mid0 + mid1 > 0.8f, "na junta os dois se dividem (%.2f / %.2f)", mid0, mid1);
    bool monotonic = true;
    for (int i = 1; i <= 8; i++) monotonic &= mesh_weight(m, g1, (uint32_t)i * 4) >= mesh_weight(m, g1, (uint32_t)(i - 1) * 4) - 1e-4f;
    CHECK(monotonic, "o peso do osso de cima cresce para o topo");
    // Envelope weights: inside the radius 1, falling off over the distance.
    Mesh env;
    mesh_reset(&env);
    mesh_add_vert(&env, v3(0, 0, 1));    // on the bone
    mesh_add_vert(&env, v3(0.2f, 0, 1)); // inside rad 0.1 + dist 0.25
    mesh_add_vert(&env, v3(3, 0, 1));    // far
    armature_create_weights(a, rel, &env, WEIGHTS_ENVELOPE);
    int eg = mesh_vgroup_find(&env, "Bone");
    CHECK(fabsf(mesh_weight(&env, eg, 0) - 1.0f) < 1e-5f && mesh_weight(&env, eg, 1) > 0.0f && mesh_weight(&env, eg, 1) < 1.0f &&
          mesh_weight(&env, eg, 2) == 0.0f, "envelope: 1 dentro, cai na distância, 0 longe");
    mesh_free(&env);

    // Pose the upper bone 90° about its X: the top bends over toward -Y, the base stays.
    scene_evaluate(&s, -1);
    CHECK(!m->deform_on || near3(m->deformed->co[8 * 4], m->co[8 * 4], 1e-5f), "sem pose a malha não se move");
    float q[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(a->bones[b1].quat, q, sizeof q);
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[col]);
    CHECK(m->deform_on && d == m->deformed, "malha deformada usada pelo objeto");
    // Each vertex: the weighted mean of staying (lower bone) and turning 90° about X around the joint (0, 0, 2).
    bool all = true;
    float miny = 1e30f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = m->co[v], q = v3_sub(p, v3(0, 0, 2));
        vec3 r = v3(p.x, -q.z, 2.0f + q.y);
        float w0 = mesh_weight(m, g0, v), w1 = mesh_weight(m, g1, v);
        vec3 e = v3_scale(v3_add(v3_scale(p, w0), v3_scale(r, w1)), 1.0f / (w0 + w1));
        all &= near3(d->co[v], e, 1e-4f);
        miny = fminf(miny, d->co[v].y);
    }
    vec3 top = d->co[8 * 4 + 1]; // (0.5, -0.5, 4) at rest
    CHECK(all, "cada vértice = média ponderada dos ossos (topo em %.3f, %.3f, %.3f)", top.x, top.y, top.z);
    CHECK(top.y < -1.8f && top.z < 1.8f, "o topo dobra para -Y");
    vec3 expect = top;
    // Moving the rig with its child mesh doesn't deform again (the relative matrix is the same).
    uint32_t serial = m->deform_serial;
    s.objects[arm].loc = v3(3, 0, 0);
    scene_evaluate(&s, -1);
    CHECK(m->deform_serial == serial, "mover o rig com a malha filha não refaz a deformação");
    vec3 wtop = mat4_mul_point(object_matrix(&s.objects[col]), object_eval_mesh(&s, &s.objects[col])->co[8 * 4 + 1]);
    CHECK(near3(wtop, v3_add(expect, v3(3, 0, 0)), 1e-4f), "e ela vai junto");
    // The renderer takes the deformed shape in world space.
    RenderScene rs;
    char err[128] = "";
    int cam = scene_add_camera(&s, v3(0, -10, 2), v3(TL_DEG2RAD(90.0f), 0, 0));
    (void)cam;
    CHECK(render_scene_build(&s, &rs, err, sizeof err), "cena de render: %s", err);
    float rminy = 1e30f;
    for (uint32_t t = 0; t < rs.ntris * 3; t++) rminy = fminf(rminy, rs.verts[t * 3 + 1]);
    CHECK(fabsf(rminy - miny) < 1e-4f, "render com a malha deformada (y mínimo %.3f, malha %.3f)", rminy, miny);
    render_scene_free(&rs);
    // Edit Mode of the mesh shows it undeformed.
    scene_evaluate(&s, col);
    CHECK(object_eval_mesh(&s, &s.objects[col]) == m, "no Modo Edição a malha aparece sem deformação");
    scene_clear(&s);
}

static void test_bone_parent_and_keys(void) {
    printf("pai osso e keyframes de ossos\n");
    Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(1, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->active = 0;
    int e = scene_add_empty(&s, v3(1, 0, 1)); // at the bone's tail
    CHECK(scene_set_parent(&s, e, arm, PARENT_BONE, "Bone", PARENT_SET_OBJECT), "Ctrl+P > Osso");
    CHECK(near3(object_world_pos(&s.objects[e]), v3(1, 0, 1), 1e-5f), "o empty fica no lugar");
    float q[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(a->bones[0].quat, q, sizeof q);
    scene_update_world(&s);
    vec3 w = object_world_pos(&s.objects[e]);
    CHECK(near3(w, v3(1, -1, 0), 1e-5f), "segue a cauda do osso girado: (%.3f, %.3f, %.3f)", w.x, w.y, w.z);
    // Bone keys: quaternion keys at 1 and 11 interpolate (Bezier) and stay a rotation.
    Bone* b = &a->bones[0];
    quat_identity(b->quat);
    CHECK(anim_key_bone(&s, arm, 0, 1.0f, KEY_ALL, 0, 0) == 10, "keyframe no quadro 1 (10 curvas)");
    memcpy(b->quat, q, sizeof q);
    b->loc = v3(0, 0.5f, 0);
    anim_key_bone(&s, arm, 0, 11.0f, KEY_ALL, 0, 0);
    const FCurve* cw = action_find_curve(anim_object_action(&s, arm, 0, false), "Bone", CH_ROT_W, NULL);
    CHECK(cw && cw->count == 2, "dois keyframes");
    anim_evaluate_scene(&s, 6.0f);
    float len = sqrtf(b->quat[0] * b->quat[0] + b->quat[1] * b->quat[1] + b->quat[2] * b->quat[2] + b->quat[3] * b->quat[3]);
    CHECK(b->quat[1] > 0.1f && b->quat[1] < q[1] - 0.05f && fabsf(b->loc.y - 0.25f) < 0.01f, "meio do caminho (x %.3f, loc %.3f)",
          b->quat[1], b->loc.y);
    // Each component has its own curve, as Blender's F-curves: the mean is shorter than 1 (normalized in the matrix).
    CHECK(len > 0.9f && len < 1.0f, "interpolação por componente (|q| = %.3f)", len);
    anim_evaluate_scene(&s, 11.0f);
    CHECK(fabsf(b->quat[1] - q[1]) < 1e-5f, "no último keyframe");
    // anim_evaluate_scene drives the bones too, and the timeline lists their keys.
    anim_evaluate_scene(&s, 1.0f);
    CHECK(fabsf(b->quat[0] - 1.0f) < 1e-5f, "a cena avalia os ossos");
    s.objects[arm].selected = true;
    AnimFilter tl = anim_filter_timeline(&s);
    CHECK(anim_keys_selected_count(&s, &tl) == 0, "nenhum keyframe selecionado");
    anim_keys_select_all(&s, &tl, 0);
    CHECK(anim_keys_selected_count(&s, &tl) == 20, "a linha do tempo vê os keyframes do osso");
    anim_keys_move_selected(&s, &tl, 2.0f);
    CHECK(cw->keys[0].frame == 3.0f && cw->keys[1].frame == 13.0f, "mover keyframes de osso");
    CHECK(anim_unkey_bone(&s, arm, 0, 3.0f, 0) == 10 && cw->count == 1, "remover keyframe de osso");
    scene_clear(&s);
}

static void test_tlend_v8(void) {
    printf("arquivo .tlend v8 (armatures, pais, grupos)\n");
    Scene s;
    scene_init_empty(&s);
    int col = add_column(&s, 4);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 2);
    int b1 = armature_add_bone(a, "Upper arm", v3(0, 0, 2), v3(0.5f, 0, 4)); // a name with a space
    armature_set_bone_parent(a, b1, 0, true);
    a->bones[b1].roll = 0.25f;
    a->bones[b1].deform = false;
    a->display = ARM_STICK;
    a->in_front = true;
    a->active = b1;
    a->bones[0].quat[0] = 0.8f;
    a->bones[0].quat[1] = 0.6f;
    anim_key_bone(&s, arm, 0, 5.0f, KEY_ROT, 0, 0);
    armature_update(a);
    scene_set_parent(&s, col, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[col].deform_modifier = true;
    s.objects[col].deform_armature = arm;
    Mesh* m = &s.meshes[s.objects[col].mesh];
    int g = mesh_vgroup_add(m, "Bone");
    mesh_set_weight(m, g, 3, 0.75f);
    mesh_set_weight(m, g, 7, 1.0f);
    mesh_vgroup_add(m, "Empty group");
    m->vgroup_active = 0;
    int e = scene_add_empty(&s, v3(0, 0, 0));
    s.objects[e].empty_size = 0.5f;
    scene_set_parent(&s, e, arm, PARENT_BONE, "Upper arm", PARENT_SET_OBJECT);
    scene_update_world(&s);
    mat4 ew = object_matrix(&s.objects[e]);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_v8.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    Scene b;
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    CHECK(b.object_count == 3 && b.objects[arm].type == OBJ_ARMATURE && b.objects[e].type == OBJ_EMPTY, "tipos preservados");
    Armature* ba = object_armature(&b, &b.objects[arm]);
    CHECK(ba && ba->bone_count == 2 && strcmp(ba->bones[1].name, "Upper arm") == 0 && ba->bones[1].parent == 0 &&
          ba->bones[1].connected && !ba->bones[1].deform && fabsf(ba->bones[1].roll - 0.25f) < 1e-6f, "ossos preservados");
    CHECK(ba && ba->display == ARM_STICK && ba->in_front && ba->active == 1 && ba->refcount == 1, "exibição da armature");
    const Action* bact = anim_object_action(&b, arm, 0, false);
    const FCurve* bw = bact ? action_find_curve_c(bact, "Bone", CH_ROT_W, NULL) : NULL;
    CHECK(bw && bw->count == 1 && bw->keys[0].frame == 5.0f && fabsf(bw->keys[0].value - 0.8f) < 1e-6f, "keyframe de osso com w");
    Mesh* bm = &b.meshes[b.objects[col].mesh];
    CHECK(bm->vgroup_count == 2 && strcmp(bm->vgroups[1].name, "Empty group") == 0 && fabsf(mesh_weight(bm, 0, 3) - 0.75f) < 1e-6f &&
          mesh_weight(bm, 0, 7) == 1.0f && mesh_weight(bm, 0, 0) == 0.0f, "grupos de vértices e pesos");
    CHECK(b.objects[col].parent == arm && b.objects[col].deform_modifier && b.objects[col].deform_armature == arm,
          "pai e modificador");
    CHECK(b.objects[e].parent_type == PARENT_BONE && strcmp(b.objects[e].parent_bone, "Upper arm") == 0 &&
          fabsf(b.objects[e].empty_size - 0.5f) < 1e-6f, "pai osso com espaço no nome");
    CHECK(near_mat(object_matrix(&b.objects[e]), ew, 1e-4f), "o empty abre no mesmo lugar");
    scene_clear(&b);
    // An older file (v7) still opens.
    FILE* f = fopen("tlender_test_v7.tlend", "wb");
    if (f) {
        fputs("TLENDER 7\nview 0 0 0 10 0 0 0.7 0 1\nrender 64 64 100 4 4 0 1 0.05 0.05 0.05 1 0 0\nanim 1 250 1 24\n"
              "lightpaths 4 4 12 0 8 -1 0.1 1024\nrenderx 0 16 0.01 1 8 32\nmeshes 0\nmaterials 0\nobjects 1 active 0\n"
              "o 4 -1 0 0 0 0 0 0 1 1 1 0.8 0.8 0.8 1 1 50 1000 1 1 1 0.1 Empty\nslots 0 0 0\nkeys 0\nend\n", f);
        fclose(f);
    }
    CHECK(!scene_load_file(&b, NULL, "tlender_test_v7.tlend", err, sizeof err), "v7 não aceita tipos novos");
    scene_clear(&s);
}

static void test_weight_paint(void) {
    printf("pintura de pesos\n");
    Mesh m;
    mesh_reset(&m);
    for (int i = 0; i < 5; i++) mesh_add_vert(&m, v3((float)i, 0, 0)); // a row 1 m apart
    for (int i = 0; i < 5; i++) mesh_add_vert(&m, v3((float)i, 1, 0));
    for (int i = 0; i < 4; i++) {
        uint32_t f[4] = { (uint32_t)i, (uint32_t)i + 1, (uint32_t)i + 6, (uint32_t)i + 5 };
        mesh_add_face(&m, f, 4);
    }
    mesh_rebuild(&m);
    WPaintStroke st = { 0 };
    CHECK(!wpaint_stroke_begin(&st, &m), "sem grupo não há traço");
    int g = mesh_vgroup_add(&m, "Group");
    WPaintBrush br;
    wpaint_brush_default(&br);
    CHECK(wpaint_stroke_begin(&st, &m), "traço no grupo ativo");
    int n = wpaint_dab(&st, &m, &m, mat4_identity(), v3(0, 0, 0), 1.2f, v3(0, 0, -1), &br, NULL);
    CHECK(n == 3 && mesh_weight(&m, g, 0) == 1.0f, "pincel: %d vértices, centro %.3f", n, mesh_weight(&m, g, 0));
    float w1 = mesh_weight(&m, g, 1), expect = wpaint_falloff(1.0f, 1.2f);
    CHECK(fabsf(w1 - expect) < 1e-6f && w1 > 0.0f && w1 < 1.0f, "queda suave: %.3f (esperado %.3f)", w1, expect);
    CHECK(mesh_weight(&m, g, 2) == 0.0f && mesh_weight(&m, g, 6) == 0.0f, "fora do raio não muda");
    // Without Accumulate, passing again over the same spot adds nothing.
    wpaint_dab(&st, &m, &m, mat4_identity(), v3(0, 0, 0), 1.2f, v3(0, 0, -1), &br, NULL);
    CHECK(fabsf(mesh_weight(&m, g, 1) - w1) < 1e-6f, "sem acumular no mesmo traço");
    wpaint_stroke_end(&st);
    // Subtract half from the start: the center goes to 0.5.
    br.blend = WP_SUBTRACT;
    br.weight = 0.5f;
    wpaint_stroke_begin(&st, &m);
    wpaint_dab(&st, &m, &m, mat4_identity(), v3(0, 0, 0), 0.5f, v3(0, 0, -1), &br, NULL);
    CHECK(fabsf(mesh_weight(&m, g, 0) - 0.5f) < 1e-6f, "subtrair: %.3f", mesh_weight(&m, g, 0));
    wpaint_stroke_end(&st);
    // Blur pulls a vertex toward its neighbors.
    br.blend = WP_BLUR;
    float before = mesh_weight(&m, g, 1);
    float mean = (mesh_weight(&m, g, 0) + mesh_weight(&m, g, 2) + mesh_weight(&m, g, 6)) / 3.0f; // its neighbors
    wpaint_stroke_begin(&st, &m);
    wpaint_dab(&st, &m, &m, mat4_identity(), v3(1, 0, 0), 0.4f, v3(0, 0, -1), &br, NULL);
    CHECK(fabsf(mesh_weight(&m, g, 1) - mean) < fabsf(before - mean) * 0.5f, "desfocar puxa para os vizinhos (%.3f -> %.3f, média %.3f)",
          before, mesh_weight(&m, g, 1), mean);
    wpaint_stroke_end(&st);
    // Front faces only: a dab seen from below (the faces look +Z) paints nothing.
    br.blend = WP_MIX;
    br.weight = 1.0f;
    br.front_faces = true;
    wpaint_stroke_begin(&st, &m);
    CHECK(wpaint_dab(&st, &m, &m, mat4_identity(), v3(4, 0, 0), 0.5f, v3(0, 0, 1), &br, NULL) == 0, "só a frente");
    wpaint_stroke_end(&st);
    // Auto Normalize: painting 0.75 in one group leaves 0.25 to the other.
    int g2 = mesh_vgroup_add(&m, "Other");
    mesh_set_weight(&m, g2, 4, 1.0f);
    m.vgroup_active = g;
    br.front_faces = false;
    br.auto_normalize = true;
    br.weight = 0.75f;
    wpaint_stroke_begin(&st, &m);
    wpaint_dab(&st, &m, &m, mat4_identity(), v3(4, 0, 0), 0.5f, v3(0, 0, -1), &br, NULL);
    CHECK(fabsf(mesh_weight(&m, g, 4) - 0.75f) < 1e-6f && fabsf(mesh_weight(&m, g2, 4) - 0.25f) < 1e-6f,
          "normalizar: %.3f + %.3f", mesh_weight(&m, g, 4), mesh_weight(&m, g2, 4));
    wpaint_stroke_end(&st);
    // Blender's weight colors: blue at 0, green at 0.5, red at 1.
    float c[3];
    wpaint_weight_color(0.0f, c);
    CHECK(c[0] == 0.0f && c[1] == 0.0f && c[2] == 0.5f, "0 = azul");
    wpaint_weight_color(0.5f, c);
    CHECK(c[0] == 0.0f && c[1] == 0.75f && c[2] == 0.0f, "0,5 = verde");
    wpaint_weight_color(1.0f, c);
    CHECK(c[0] == 1.0f && c[1] == 0.0f && c[2] == 0.0f, "1 = vermelho");
    mesh_free(&m);
}

static void test_armature_all(void) {
    test_parenting();
    test_bone_matrices();
    test_deform();
    test_bone_parent_and_keys();
    test_tlend_v8();
    test_weight_paint();
}
