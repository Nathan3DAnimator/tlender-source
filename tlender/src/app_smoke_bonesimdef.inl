// TLENDER_SMOKE=bonesimdef: the bone physics reaching the mesh while playing (bug of 20/11/2026: it only did after the
// bake), in the running program with its GPU skinning. A rig made here: Body, Belly (jiggle) and DefBelly copying Belly
// (Copy Transforms, as a rig's DEF bones copy its controls); a triangle weighted to DefBelly; the armature moves along X
// in frames 1..10 and stops. Frame by frame 1..40, DefBelly = Belly's simulated pose and the mesh's vertex on its tip;
// then Pose Mode shows the Animated pose (the bone can be posed and keyed); Bake To Keys into the timeline's action (a key
// per frame) and Undo Bake. Ends "bonesimdef: OK" or "bonesimdef: FALHOU". It works on a new scene.
#include "rigphys.h"
#include "rigphys_settings.h"

static bool bonesimdef_step(App* app, int step) {
    (void)step;
    static int stage = 0, arm = -1, mesh_obj = -1, belly = -1, def = -1, frame = 1;
    static float worst_bone = 0, worst_mesh = 0, moved = 0;
    static vec3 tip;
    Scene* s = &app->scene;
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        app->modified = false;
        app_request(app, PENDING_NEW);
        // the rig
        arm = scene_add_armature(s, v3(0, 0, 0));
        Armature* a = object_armature(s, &s->objects[arm]);
        snprintf(a->bones[0].name, sizeof a->bones[0].name, "Body");
        a->bones[0].tail = v3(0, 0, 1.6f);
        belly = armature_add_bone(a, "Belly", v3(0, 0.15f, 1.1f), v3(0, 0.45f, 1.1f));
        armature_set_bone_parent(a, belly, 0, false);
        def = armature_add_bone(a, "DefBelly", v3(0, 0.15f, 1.1f), v3(0, 0.45f, 1.1f));
        armature_set_bone_parent(a, def, 0, false);
        int k = bone_constraint_add(&a->bones[def], CON_COPY_TRANSFORMS);
        if (k >= 0) snprintf(a->bones[def].cons[k].target, sizeof a->bones[def].cons[k].target, "Belly");
        a->revision++;
        armature_update(a);
        bonesim_set_kind(&a->bones[belly], BSK_JIGGLE);
        a->bones[belly].dyn.collide_mesh = false;
        s->frame_start = 1, s->frame_end = 60;
        Object* o = &s->objects[arm];
        o->loc = v3(0, 0, 0);
        anim_key_object(s, arm, 1.0f, KEY_LOC, 0, 0);
        o->loc = v3(1.5f, 0, 0);
        anim_key_object(s, arm, 10.0f, KEY_LOC, 0, 0);
        o->loc = v3(0, 0, 0);
        // the skin: a triangle on DefBelly's tip
        int mi = scene_alloc_mesh(s);
        Mesh* m = &s->meshes[mi];
        int g = mesh_vgroup_add(m, "DefBelly");
        a = object_armature(s, &s->objects[arm]);
        tip = a->bones[belly].tail;
        uint32_t v0 = mesh_add_vert(m, tip), v1 = mesh_add_vert(m, v3_add(tip, v3(0.02f, 0, 0))), v2 = mesh_add_vert(m, v3_add(tip, v3(0, 0, 0.02f)));
        uint32_t f[3] = { v0, v1, v2 };
        mesh_add_face(m, f, 3);
        for (uint32_t v = 0; v < 3; v++) mesh_set_weight(m, g, v, 1.0f);
        mesh_rebuild(m);
        mesh_weights_changed(m);
        m->refcount = 1;
        Object* mo = scene_new_object(s, OBJ_MESH, "Pele", v3(0, 0, 0));
        mo->mesh = mi;
        mo->parent = arm;
        mo->parent_type = PARENT_OBJECT;
        mo->parent_inv = mat4_identity();
        mo->deform_modifier = true;
        mo->deform_armature = arm;
        mesh_obj = s->object_count - 1;
        rig_touch(s);
        s->frame_current = 1;
        app_evaluate(app);
        sm_log("bonesimdef: rig com Belly (mola) e DefBelly (Copy Transforms), malha no DefBelly; skinning na GPU %s", s->gpu_skinning ? "sim" : "não");
        frame = 1;
        stage = 1;
        return true;
    }
    case 1: { // playing, a frame per UI frame
        s->frame_current = frame;
        app_evaluate(app);
        Armature* a = object_armature(s, &s->objects[arm]);
        float d = 0;
        for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(a->bones[def].pose.m[k] - a->bones[belly].pose.m[k]));
        worst_bone = fmaxf(worst_bone, d);
        const Mesh* em = object_eval_mesh(s, &s->objects[mesh_obj]);
        if (em) {
            vec3 want = mat4_mul_point(a->bones[belly].pose, v3(0, a->bones[belly].length, 0));
            worst_mesh = fmaxf(worst_mesh, v3_len(v3_sub(em->co[0], want)));
            moved = fmaxf(moved, v3_len(v3_sub(em->co[0], tip)));
        }
        if (++frame <= 40) return true;
        sm_log("bonesimdef: tocando 1..40: DefBelly contra o Belly simulado pior %.2e; a malha na ponta pior %.2e m (mexeu %.3f m)", worst_bone,
               worst_mesh, moved);
        stage = worst_bone < 1e-4f && worst_mesh < 1e-3f && moved > 0.01f ? 2 : 99;
        return true;
    }
    case 2: { // Pose Mode: the Animated (posing the physics' bones)
        s->frame_current = 12; // the armature has stopped: Belly still swings with the physics
        app_evaluate(app);
        Armature* a = object_armature(s, &s->objects[arm]);
        float sim_off = v3_len(v3_sub(mat4_mul_point(a->bones[belly].pose, v3(0, a->bones[belly].length, 0)), tip));
        scene_select_only(s, arm);
        s->active = arm;
        app_set_mode(app, MODE_POSE);
        app_sim_tick(app);
        app_evaluate(app);
        a = object_armature(s, &s->objects[arm]);
        float off = v3_len(v3_sub(mat4_mul_point(a->bones[belly].pose, v3(0, a->bones[belly].length, 0)), tip));
        sm_log("bonesimdef: Modo Pose no quadro 12: a ponta do Belly a %.4f m da animada (com a física estava a %.4f m)", off, sim_off);
        app_set_mode(app, MODE_OBJECT);
        app_sim_tick(app);
        stage = off < 1e-4f && sim_off > 1e-3f ? 3 : 99;
        return true;
    }
    case 3: { // Bake To Keys into the timeline's action, Undo Bake
        char err[256] = "";
        int n = bonesim_bake_keys_to(s, arm, BONESIM_BAKE_ACTION, 0, err, sizeof err);
        const Action* act = scene_action_c(s, s->objects[arm].layer_action[s->layer_active]);
        const FCurve* cu = act ? action_find_curve_c(act, "Belly", CH_ROT_W, NULL) : NULL;
        bool in_action = bonesim_baked_in_action(s, arm);
        int keys = cu ? cu->count : -1; // read before Undo Bake frees the bake's action
        bool undone = bonesim_unbake_keys(s, arm);
        const Action* back = scene_action_c(s, s->objects[arm].layer_action[s->layer_active]);
        bool clean = !back || !action_find_curve_c(back, "Belly", CH_ROT_W, NULL); // the action from before: no Belly keys
        sm_log("bonesimdef: bake na ação da timeline: %d quadros, %d keys no Belly, %s; desfazer %s (a ação de antes %s) %s", n, keys,
               in_action ? "na ação" : "FORA DA AÇÃO", undone ? "ok" : "FALHOU", clean ? "de volta" : "NÃO VOLTOU", err);
        stage = n == 60 && keys == 60 && in_action && undone && clean ? 4 : 99;
        return true;
    }
    case 4:
        app->modified = false;
        app_request(app, PENDING_NEW);
        sm_log("bonesimdef: OK");
        stage = 100;
        return false;
    case 99:
        sm_log("bonesimdef: FALHOU");
        stage = 100;
        return false;
    default: return false;
    }
}
