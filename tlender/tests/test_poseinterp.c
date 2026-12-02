// Plan item I22 (`tlender_tests poseinterp`): correctives by pose (pose_interp.h). A corrective made in the pose gives
// the sculpted shape back in that pose (linear skinning and dual quaternions); the Pose Interpolator turns a key on
// only around its pose, smoothly on the way there, and several poses do not leak into each other; upkeep (bone and
// key renamed, objects removed, the undo's copy) and the .tlend. Included by test_core.c after test_skinlayers.c.
#include "pose_interp.h"

typedef struct PinScene {
    Scene* s;
    int obj, arm, upper, lower;
} PinScene;

// A ball of 1 m with two bones along Z meeting at its centre ("upper" below, "lower" above, its child), weighted by z.
static PinScene pin_scene(Scene* s) {
    PinScene p = { s, -1, -1, -1, -1 };
    scene_init_empty(s);
    p.obj = scene_add_uv_sphere(s, 24, 16, 1.0f, v3(0, 0, 0));
    p.arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[p.arm]);
    p.lower = 0; // Add > Armature's bone: head at the origin, tail 1 m up
    armature_rename_bone(a, p.lower, "lower");
    p.upper = armature_add_bone(a, "upper", v3(0, 0, -1), v3(0, 0, 0));
    armature_set_bone_parent(a, p.lower, p.upper, true);
    a->bones[p.upper].deform = a->bones[p.lower].deform = true;
    armature_update(a);
    Mesh* m = &s->meshes[s->objects[p.obj].mesh];
    int gu = mesh_vgroup_add(m, "upper"), gl = mesh_vgroup_add(m, "lower");
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float t = clampf((m->co[v].z + 0.3f) / 0.6f, 0.0f, 1.0f);
        t = t * t * (3.0f - 2.0f * t);
        mesh_set_weight(m, gl, v, t);
        mesh_set_weight(m, gu, v, 1.0f - t);
    }
    mesh_weights_changed(m);
    s->objects[p.obj].deform_modifier = true;
    s->objects[p.obj].deform_armature = p.arm;
    rig_touch(s);
    return p;
}

static void pin_pose(PinScene* p, vec3 axis, float angle) {
    Armature* a = object_armature(p->s, &p->s->objects[p->arm]);
    quat_from_axis_angle(axis, angle, a->bones[p->lower].quat);
    a->revision++;
    scene_evaluate(p->s, -1);
}

static const vec3* pin_deformed(PinScene* p) {
    const Mesh* d = object_eval_mesh(p->s, &p->s->objects[p->obj]);
    return d->co;
}

static float pin_key_value(PinScene* p, const char* name) {
    const Mesh* m = &p->s->meshes[p->s->objects[p->obj].mesh];
    int k = shapekey_find(m, name);
    return k > 0 ? m->sk->keys[k].value : -1.0f;
}

static void test_poseinterp_corrective(void) {
    printf("I22: corretiva feita na pose (a deformação da pose é desfeita em cada vértice)\n");
    static Scene s;
    PinScene p = pin_scene(&s);
    Mesh* m = &s.meshes[s.objects[p.obj].mesh];
    uint32_t nv = m->vert_count;
    vec3* target = malloc(sizeof *target * nv);
    vec3* rest = malloc(sizeof *rest * nv);
    memcpy(rest, m->co, sizeof *rest * nv);
    for (int dq = 0; dq < 2; dq++) {
        s.objects[p.obj].deform_preserve_volume = dq != 0;
        pin_pose(&p, v3(1, 0, 0), 1.2f);
        const vec3* d = pin_deformed(&p);
        // the sculpt: the inside of the bend pushed out by up to 15 cm, only near the joint
        uint32_t touched = 0;
        float moved = 0.0f;
        for (uint32_t v = 0; v < nv; v++) {
            float near = clampf(1.0f - v3_len(d[v]) * 0.0f - fabsf(rest[v].z) / 0.5f, 0.0f, 1.0f);
            vec3 push = v3_scale(v3_norm(d[v]), 0.15f * near);
            target[v] = v3_add(d[v], push);
            touched += near > 0.0f ? 1 : 0;
            moved = fmaxf(moved, v3_len(push));
        }
        float err = -1.0f;
        const char* name = dq ? "cotovelo_dq" : "cotovelo";
        double t0 = tl_time_seconds();
        int k = corrective_from_posed(&s, p.obj, target, name, &err);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        scene_evaluate(&s, -1);
        d = pin_deformed(&p);
        float worst = 0.0f;
        for (uint32_t v = 0; v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(d[v], target[v])));
        uint32_t stored = k > 0 ? m->sk->keys[k].n : 0;
        printf("  medida: %s: escultura de até %.3f m em %u de %u vértices; a chave guarda %u; com a chave em 1 na pose a malha fica a %.1e m da escultura (a função "
               "informa %.1e); %.2f ms\n",
               dq ? "dual quaternion" : "skinning linear", moved, touched, nv, stored, worst, err, ms);
        CHECK(k > 0 && fabsf(m->sk->keys[k].value - 1.0f) < 1e-6f && worst < (dq ? 2e-4f : 2e-5f) && err < (dq ? 2e-4f : 2e-5f),
              "%s: com a corretiva em 1 a malha posada é a esculpida (maior distância %.1e m)", dq ? "dual quaternion" : "skinning linear", worst);
        CHECK(stored > 0 && stored <= touched + 8 && stored < nv, "a chave só guarda onde a escultura mexeu (%u de %u vértices; a escultura mexeu em %u)", stored, nv, touched);
        // in the rest pose the key is a shape of its own: not the posed push (it was taken back through the pose)
        shapekey_set_value(m, k, 0.0f);
        scene_evaluate(&s, -1);
    }
    // a mesh without an armature: the key is the plain difference
    s.objects[p.obj].deform_modifier = false;
    s.objects[p.obj].deform_armature = -1;
    for (uint32_t v = 0; v < nv; v++) target[v] = v3_add(rest[v], v3(0, 0, v < 10 ? 0.1f : 0.0f));
    float err = -1.0f;
    int k = corrective_from_posed(&s, p.obj, target, "simples", &err);
    CHECK(k > 0 && m->sk->keys[k].n == 10 && err == 0.0f, "sem armature a chave é a diferença pura (%u vértices)", k > 0 ? m->sk->keys[k].n : 0);
    free(target), free(rest);
    scene_clear(&s);
}

static void test_poseinterp_rbf(void) {
    printf("I22: Pose Interpolator (RBF): a corretiva liga só na pose dela, com passagem suave\n");
    static Scene s;
    PinScene p = pin_scene(&s);
    Mesh* m = &s.meshes[s.objects[p.obj].mesh];
    uint32_t nv = m->vert_count;
    vec3* rest = malloc(sizeof *rest * nv);
    vec3* target = malloc(sizeof *target * nv);
    memcpy(rest, m->co, sizeof *rest * nv);
    // the corrective of the pose "bent 1.2 rad about X"
    pin_pose(&p, v3(1, 0, 0), 1.2f);
    const vec3* d = pin_deformed(&p);
    for (uint32_t v = 0; v < nv; v++) {
        float near = clampf(1.0f - fabsf(rest[v].z) / 0.5f, 0.0f, 1.0f);
        target[v] = v3_add(d[v], v3_scale(v3_norm(d[v]), 0.15f * near));
    }
    corrective_from_posed(&s, p.obj, target, "dobra_x", NULL);
    shapekey_set_value(m, shapekey_find(m, "dobra_x"), 0.0f);
    int pi = pose_interp_add(&s, p.obj, "Cotovelo");
    bool bone_ok = pose_interp_add_bone(&s, pi, "lower") && !pose_interp_add_bone(&s, pi, "lower");
    pin_pose(&p, v3(1, 0, 0), 0.0f);
    int p0 = pose_interp_add_pose(&s, pi, "", "");
    pin_pose(&p, v3(1, 0, 0), 1.2f);
    int p1 = pose_interp_add_pose(&s, pi, "", "dobra_x");
    CHECK(pi == 0 && bone_ok && p0 == 0 && p1 == 1 && strcmp(s.rig.interps[pi].poses[0].name, "Neutra") == 0 && strcmp(s.rig.interps[pi].poses[1].name, "dobra_x") == 0,
          "interpolador com um osso e duas poses (neutra e a da corretiva)");
    // at the pose: 1, and the mesh is the sculpted one; at rest: 0, and the mesh is the rest shape
    pin_pose(&p, v3(1, 0, 0), 1.2f);
    float at_pose = pin_key_value(&p, "dobra_x");
    d = pin_deformed(&p);
    float worst = 0.0f;
    for (uint32_t v = 0; v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(d[v], target[v])));
    pin_pose(&p, v3(1, 0, 0), 0.0f);
    float at_rest = pin_key_value(&p, "dobra_x");
    d = pin_deformed(&p);
    float worst_rest = 0.0f;
    for (uint32_t v = 0; v < nv; v++) worst_rest = fmaxf(worst_rest, v3_len(v3_sub(d[v], rest[v])));
    CHECK(fabsf(at_pose - 1.0f) < 1e-4f && worst < 1e-4f && at_rest < 1e-4f && worst_rest < 1e-5f,
          "na pose alvo a chave vale %.4f e a malha fica a %.1e m da escultura; em repouso vale %.4f e a malha fica a %.1e m do repouso", at_pose, worst, at_rest,
          worst_rest);
    // the way there: never down, no jumps (60 steps of 0.02 rad)
    float prev = 0.0f, max_step = 0.0f, max_bend = 0.0f, mid = 0.0f, prev_step = 0.0f;
    bool mono = true;
    for (int i = 0; i <= 60; i++) {
        pin_pose(&p, v3(1, 0, 0), 1.2f * (float)i / 60.0f);
        float v = pin_key_value(&p, "dobra_x");
        if (i == 30) mid = v;
        float step = v - prev;
        if (i > 0) {
            if (step < -1e-5f) mono = false;
            max_step = fmaxf(max_step, step);
            if (i > 1) max_bend = fmaxf(max_bend, fabsf(step - prev_step));
            prev_step = step;
        }
        prev = v;
    }
    printf("  medida: de 0 a 1,2 rad em 60 passos: no meio vale %.3f, o maior passo é %.4f e a maior mudança entre passos seguidos %.4f\n", mid, max_step, max_bend);
    CHECK(mono && mid > 0.1f && mid < 0.9f && max_step < 0.05f && max_bend < 0.004f,
          "entre as poses o valor sobe sem voltar e sem salto (meio %.3f, maior passo %.4f, maior mudança de passo %.4f)", mid, max_step, max_bend);
    // other poses: bent the other way, about another axis, past the pose
    pin_pose(&p, v3(1, 0, 0), -1.2f);
    float other_way = pin_key_value(&p, "dobra_x");
    pin_pose(&p, v3(0, 1, 0), 1.2f);
    float other_axis = pin_key_value(&p, "dobra_x");
    pin_pose(&p, v3(1, 0, 0), 2.6f);
    float past = pin_key_value(&p, "dobra_x");
    printf("  medida: dobrado para o outro lado vale %.4f; em outro eixo %.4f; 1,4 rad além da pose %.4f\n", other_way, other_axis, past);
    CHECK(other_way < 0.01f && other_axis < 0.25f && past < 0.1f, "fora da pose alvo a corretiva fica desligada (outro lado %.4f, outro eixo %.4f, além %.4f)", other_way,
          other_axis, past);
    // a second corrective for another pose: each key 1 at its pose and 0 at the other
    pin_pose(&p, v3(0, 1, 0), 1.2f);
    d = pin_deformed(&p);
    vec3* target2 = malloc(sizeof *target2 * nv);
    for (uint32_t v = 0; v < nv; v++) target2[v] = v3_add(d[v], v3(0, 0.05f * clampf(1.0f - fabsf(rest[v].z) / 0.5f, 0.0f, 1.0f), 0));
    // the first key is on a little here (0.25 above): it must stay out of the new one
    shapekey_set_value(m, shapekey_find(m, "dobra_x"), 0.0f);
    s.rig.interps[pi].enabled = false;
    scene_evaluate(&s, -1);
    corrective_from_posed(&s, p.obj, target2, "dobra_y", NULL);
    s.rig.interps[pi].enabled = true;
    int p2 = pose_interp_add_pose(&s, pi, "lado", "dobra_y");
    pin_pose(&p, v3(0, 1, 0), 1.2f);
    float y_at_y = pin_key_value(&p, "dobra_y"), x_at_y = pin_key_value(&p, "dobra_x");
    d = pin_deformed(&p);
    float worst2 = 0.0f;
    for (uint32_t v = 0; v < nv; v++) worst2 = fmaxf(worst2, v3_len(v3_sub(d[v], target2[v])));
    pin_pose(&p, v3(1, 0, 0), 1.2f);
    float y_at_x = pin_key_value(&p, "dobra_y"), x_at_x = pin_key_value(&p, "dobra_x");
    pin_pose(&p, v3(1, 0, 0), 0.0f);
    float x_rest = pin_key_value(&p, "dobra_x"), y_rest = pin_key_value(&p, "dobra_y");
    CHECK(p2 == 2 && fabsf(y_at_y - 1.0f) < 1e-4f && x_at_y < 1e-4f && fabsf(x_at_x - 1.0f) < 1e-4f && y_at_x < 1e-4f && x_rest < 1e-4f && y_rest < 1e-4f && worst2 < 1e-4f,
          "duas corretivas: na pose de cada uma ela vale 1 e a outra 0 (X: %.4f / %.4f; Y: %.4f / %.4f); em repouso as duas valem 0; a malha na segunda pose fica a "
          "%.1e m da escultura",
          x_at_x, y_at_x, y_at_y, x_at_y, worst2);
    // radius: a narrower one turns the key on later
    s.rig.interps[pi].radius = 0.4f;
    pin_pose(&p, v3(1, 0, 0), 0.6f);
    float narrow = pin_key_value(&p, "dobra_x");
    s.rig.interps[pi].radius = 0.8f;
    pin_pose(&p, v3(1, 0, 0), 0.6f);
    float wide = pin_key_value(&p, "dobra_x");
    pin_pose(&p, v3(1, 0, 0), 1.2f);
    CHECK(narrow < wide && fabsf(pin_key_value(&p, "dobra_x") - 1.0f) < 1e-4f, "raio menor: a meio caminho a chave vale menos (%.3f com 0,4 rad, %.3f com 0,8 rad)", narrow, wide);
    // disabled: the values are left alone
    s.rig.interps[pi].enabled = false;
    shapekey_set_value(m, shapekey_find(m, "dobra_x"), 0.37f);
    pin_pose(&p, v3(1, 0, 0), 0.3f);
    CHECK(fabsf(pin_key_value(&p, "dobra_x") - 0.37f) < 1e-6f, "interpolador desligado: o valor da chave fica com quem o pôs");
    s.rig.interps[pi].enabled = true;

    // upkeep: bone renamed, key renamed, the undo's copy, objects removed
    rig_bone_renamed(&s, p.arm, "lower", "antebraço");
    char old[TL_SHAPEKEY_NAME_LEN];
    int kx = shapekey_find(m, "dobra_x");
    shapekey_rename(m, kx, "cotovelo", old);
    rig_shapekey_renamed(&s, s.objects[p.obj].mesh, old, "cotovelo");
    CHECK(strcmp(s.rig.interps[pi].bones[0], "antebraço") == 0 && strcmp(s.rig.interps[pi].poses[1].key, "cotovelo") == 0,
          "osso e chave renomeados: o interpolador acompanha (%s, %s)", s.rig.interps[pi].bones[0], s.rig.interps[pi].poses[1].key);
    RigData copy;
    bool copied = rig_data_copy(&copy, &s.rig);
    s.rig.interps[pi].poses[1].q[0][0] = 0.5f;
    CHECK(copied && copy.interp_count == 1 && copy.interps[0].pose_count == 3 && copy.interps[0].poses != s.rig.interps[pi].poses && copy.interps[0].poses[1].q[0][0] != 0.5f,
          "a cópia dos dados do rig (desfazer) leva os interpoladores com as poses próprias");
    rig_data_free(&copy);
    // file
    View3D v3d;
    view3d_init(&v3d);
    char err[256] = "";
    static Scene back;
    const char* path = "test_poseinterp.tlend";
    Armature* a = object_armature(&s, &s.objects[p.arm]);
    armature_rename_bone(a, p.lower, "antebraço");
    bool saved = scene_save_file(&s, &v3d, path, err, sizeof err), loaded = saved && scene_load_file(&back, NULL, path, err, sizeof err);
    const PoseInterp* b = loaded && back.rig.interp_count == 1 ? &back.rig.interps[0] : NULL;
    const PoseInterp* o = &s.rig.interps[pi];
    bool same = b && b->object == o->object && b->bone_count == 1 && strcmp(b->bones[0], "antebraço") == 0 && b->pose_count == 3 && fabsf(b->radius - o->radius) < 1e-6f &&
                strcmp(b->name, "Cotovelo") == 0 && strcmp(b->poses[0].key, "") == 0 && strcmp(b->poses[1].key, "cotovelo") == 0 && strcmp(b->poses[2].name, "lado") == 0;
    for (int k = 0; same && k < 3; k++)
        for (int j = 0; j < 4; j++) same = same && b->poses[k].q[0][j] == o->poses[k].q[0][j];
    CHECK(loaded && same, "salvar e abrir: o interpolador volta igual (ossos, poses, chaves, raio)%s%s", err[0] ? ": " : "", err);
    if (loaded) scene_clear(&back);
    remove(path);
    // objects removed: the mesh's interpolator goes with it
    int* remap = malloc(sizeof *remap * (size_t)s.object_count);
    for (int i = 0; i < s.object_count; i++) remap[i] = i == p.obj ? -1 : i > p.obj ? i - 1 : i;
    rig_objects_removed(&s, remap, s.object_count);
    CHECK(s.rig.interp_count == 0, "malha removida: o interpolador dela sai junto");
    free(remap);
    free(rest), free(target), free(target2);
    scene_clear(&s);
}

// The undo's snapshot of a mesh carries its shape keys (it did not before I22: undoing a new key or a key's value left
// the keys as they were).
static void test_poseinterp_undo_keys(void) {
    printf("I22: o passo de desfazer da malha leva as shape keys\n");
    static Scene s;
    scene_init_empty(&s);
    int sph = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[sph].mesh];
    MeshSnap* none = mesh_snap_capture(m, NULL);
    shapekey_add(m, "Basis", false);
    int k = shapekey_add(m, "A", false);
    vec3* off = calloc(m->vert_count, sizeof *off);
    off[3] = v3(0, 0, 0.25f);
    shapekey_set_offsets(m, k, off);
    shapekey_set_value(m, k, 0.3f);
    MeshSnap* one = mesh_snap_capture(m, none);
    shapekey_set_value(m, k, 0.9f);
    off[3] = v3(0, 0, 0.5f);
    shapekey_set_offsets(m, k, off);
    int k2 = shapekey_add(m, "B", false);
    MeshSnap* two = mesh_snap_capture(m, one);
    int ch = mesh_snap_restore(m, one);
    vec3* d = calloc(m->vert_count, sizeof *d);
    shapekey_offsets(m, k, d);
    bool back = m->sk && m->sk->count == 2 && fabsf(m->sk->keys[k].value - 0.3f) < 1e-7f && fabsf(d[3].z - 0.25f) < 1e-7f;
    int same = mesh_snap_restore(m, one);
    mesh_snap_restore(m, two);
    shapekey_offsets(m, k, d);
    bool fwd = m->sk && m->sk->count == 3 && k2 == 2 && fabsf(m->sk->keys[k].value - 0.9f) < 1e-7f && fabsf(d[3].z - 0.5f) < 1e-7f;
    mesh_snap_restore(m, none);
    CHECK(ch != 0 && back && same == 0 && fwd && m->sk == NULL,
          "desfazer volta o valor, a forma e a lista das chaves; refazer traz de novo; voltar ao começo deixa a malha sem chaves");
    free(off), free(d);
    mesh_snap_free(two), mesh_snap_free(one), mesh_snap_free(none);
    scene_clear(&s);
}

static void test_poseinterp_all(void) {
    test_poseinterp_undo_keys();
    test_poseinterp_corrective();
    test_poseinterp_rbf();
}
