// Bone Simulation tab (tlender_tests bonesim): per bone kinds (jiggle, chain, hanging, collider) simulating side by side
// in one rig, copying the physics (Copy to Selected, X mirror), the layers over the simulation (influence keyed per bone
// and per armature, Show Animated, on/off), the reset at the start, scrubbing, Bake to Keys / Undo Bake and the .tlend
// v86 lines. Uses the helpers of test_rigphys.c (included before).

// Body (0..1.6 m up Z); Belly (jiggle, child of Body, forward +Y at 1.1 m); Tail.0..2 (a chain going back -Y from 1.0 m);
// Ring (hanging, below 1.5 m at +X); Still (no simulation). The armature object moves 1.5 m along X in frames 1..10 and
// stops. Returns the armature object.
static int bsim_scene(Scene* s) {
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Body");
    a->bones[0].tail = v3(0, 0, 1.6f);
    int belly = armature_add_bone(a, "Belly", v3(0, 0.15f, 1.1f), v3(0, 0.45f, 1.1f));
    armature_set_bone_parent(a, belly, 0, false);
    int prev = 0;
    for (int k = 0; k < 3; k++) {
        char name[32];
        snprintf(name, sizeof name, "Tail.%d", k);
        float y0 = -0.15f - 0.25f * (float)k;
        int b = armature_add_bone(a, name, v3(0, y0, 1.0f), v3(0, y0 - 0.25f, 1.0f));
        armature_set_bone_parent(a, b, prev, prev != 0);
        prev = b;
    }
    int ring = armature_add_bone(a, "Ring", v3(0.2f, 0, 1.5f), v3(0.2f, 0, 1.35f));
    armature_set_bone_parent(a, ring, 0, false);
    int still = armature_add_bone(a, "Still", v3(-0.2f, 0, 1.5f), v3(-0.2f, 0, 1.3f));
    armature_set_bone_parent(a, still, 0, false);
    a->revision++;
    armature_update(a);
    bonesim_set_kind(&a->bones[belly], BSK_JIGGLE);
    bonesim_set_kind(&a->bones[armature_find_bone(a, "Tail.0")], BSK_CHAIN);
    bone_dynamics_preset(&a->bones[armature_find_bone(a, "Tail.0")].dyn, DYN_PRESET_TAIL, 0.25f);
    for (int k = 1; k < 3; k++) {
        char name[32];
        snprintf(name, sizeof name, "Tail.%d", k);
        Bone* b = &a->bones[armature_find_bone(a, name)];
        bone_dynamics_preset(&b->dyn, DYN_PRESET_TAIL, 0.25f);
        b->dyn.enabled = true;
    }
    bonesim_set_kind(&a->bones[ring], BSK_HANG);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].dyn.collide_mesh = false;
    s->frame_start = 1, s->frame_end = 60;
    Object* o = &s->objects[arm];
    o->loc = v3(0, 0, 0);
    anim_key_object(s, arm, 1.0f, KEY_LOC, 0, 0);
    o->loc = v3(1.5f, 0, 0);
    anim_key_object(s, arm, 10.0f, KEY_LOC, 0, 0);
    o->loc = v3(0, 0, 0);
    rig_touch(s);
    return arm;
}

static float bsim_mat_diff(mat4 a, mat4 b) {
    float d = 0;
    for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(a.m[k] - b.m[k]));
    return d;
}

// The armature-space poses of every bone at every frame 1..60, playing (out: 61 x bone_count).
static void bsim_play(Scene* s, int arm, mat4* out) {
    for (int f = 1; f <= 60; f++) {
        rp3_eval(s, f);
        const Armature* a = object_armature_c(s, &s->objects[arm]);
        for (int b = 0; b < a->bone_count; b++) out[f * a->bone_count + b] = a->bones[b].pose;
    }
}

static void test_bonesim_kinds(void) {
    printf("bonesim: tipos e predefinições por osso\n");
    Bone b;
    memset(&b, 0, sizeof b);
    bone_dynamics_defaults(&b.dyn);
    bone_tissue_defaults(&b.tissue);
    b.length = 0.4f;
    bool ok = true;
    for (int k = 0; k < BSK_COUNT; k++) {
        bonesim_set_kind(&b, k);
        ok = ok && bonesim_kind(&b) == k && bonesim_kind_name(k)[0] != '?';
    }
    RCHECK(ok, "cada tipo liga e é lido de volta (nenhum, mola, cadeia, pendurado, só colisor)");
    ok = true;
    int total = 0;
    for (int k = BSK_JIGGLE; k <= BSK_HANG; k++) {
        int p[16], n = bonesim_kind_presets(k, p, 16);
        total += n;
        for (int i = 0; i < n; i++) {
            b.dyn.influence = 0.37f;
            bone_dynamics_preset(&b.dyn, p[i], 0.4f);
            int want = k == BSK_JIGGLE ? BSIM_JIGGLE : (k == BSK_HANG ? BSIM_HANG : BSIM_CHAIN);
            ok = ok && b.dyn.mode == want && b.dyn.influence == 0.37f && b.dyn.radius > 0 && b.dyn.jiggle_freq > 0;
        }
    }
    RCHECK(ok && total == DYN_PRESET_COUNT, "%d predefinições, cada uma no seu tipo, a influência fica", total);
    RCHECK(bone_tissue_prop(&b, BONESIM_INFLUENCE_PROP) == &b.dyn.influence && bone_tissue_prop_name(BONESIM_INFLUENCE_PROP),
           "sim_influence é uma propriedade animável do osso");
}

// The bones of one rig simulate different things at the same time, each on its own.
static void test_bonesim_independent(void) {
    printf("bonesim: ossos independentes no mesmo rig\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int belly = armature_find_bone(a, "Belly"), t2 = armature_find_bone(a, "Tail.2"), ring = armature_find_bone(a, "Ring");
    int still = armature_find_bone(a, "Still"), t0 = armature_find_bone(a, "Tail.0");
    float belly_off = 0, belly_end = 0, chain_head_off = 0, tail_lag = 0, still_off = 0;
    int belly_flips = 0;
    float last_side = 0;
    float range = a->bones[belly].dyn.jiggle_range * 0.3f;
    float worst_range = 0;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        mat4 w = object_matrix(&s.objects[arm]);
        vec3 bh = rp3_head_world(&s, arm, belly), want = mat4_mul_point(w, a->bones[belly].head);
        float off = v3_len(v3_sub(bh, want));
        belly_off = fmaxf(belly_off, off);
        worst_range = fmaxf(worst_range, off - range);
        float side = bh.x - want.x;
        if (f > 3 && last_side != 0 && side * last_side < 0) belly_flips++;
        if (fabsf(side) > 1e-4f) last_side = side;
        if (f == 60) belly_end = fabsf(side);
        chain_head_off = fmaxf(chain_head_off, v3_len(v3_sub(rp3_head_world(&s, arm, t0), mat4_mul_point(w, a->bones[t0].head))));
        tail_lag = fmaxf(tail_lag, fabsf(rp3_tail_world(&s, arm, t2).x - mat4_mul_point(w, a->bones[t2].tail).x));
        still_off = fmaxf(still_off, bsim_mat_diff(a->bones[still].pose, bone_rest_matrix(a->bones[still].head, a->bones[still].tail,
                                                                                         a->bones[still].roll)));
        (void)ring;
    }
    RCHECK(belly_off > 0.01f, "a mola (Belly): a cabeça atrasa (%.3f m)", belly_off);
    RCHECK(worst_range < 1e-4f, "a cabeça da mola fica no alcance (passou %.2e m)", worst_range);
    RCHECK(belly_flips >= 1 && belly_end < 0.25f * belly_off, "a mola passa do ponto (%d trocas) e assenta (%.4f m)", belly_flips,
           belly_end);
    RCHECK(chain_head_off < 1e-5f, "a cadeia (Tail.0): a cabeça presa no pai (%.2e m)", chain_head_off);
    RCHECK(tail_lag > 0.05f, "a cadeia: a ponta atrasa (%.3f m)", tail_lag);
    RCHECK(still_off < 1e-5f, "o osso sem simulação fica na pose animada (%.2e)", still_off);
    vec3 ring_tail = rp3_tail_world(&s, arm, ring);
    RCHECK(isfinite(ring_tail.x) && rp3_finite_pose(a), "o pendurado (Ring) finito");
    scene_clear(&s);
}

// Influence, Show Animated, on/off, the reset at the start and scrubbing.
static void test_bonesim_layers(void) {
    printf("bonesim: camada Animated, influência, só a Animated, reset e arrastar a linha do tempo\n");
    static Scene s;
    static mat4 anim[61 * 16], sim[61 * 16];
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int nb = a->bone_count, t2 = armature_find_bone(a, "Tail.2"), belly = armature_find_bone(a, "Belly");
    const Action* base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    int keys0 = base ? action_key_count(base) : 0;
    a->dyn.enabled = false;
    bsim_play(&s, arm, anim);
    a->dyn.enabled = true;
    bsim_play(&s, arm, sim);
    float moved = 0;
    for (int f = 1; f <= 60; f++) moved = fmaxf(moved, bsim_mat_diff(anim[f * nb + t2], sim[f * nb + t2]));
    RCHECK(moved > 0.01f, "a simulação muda a pose (%.3f)", moved);
    // influence 0 on the armature: the animated poses
    a->dyn.influence = 0;
    float d0 = 0;
    for (int f = 5; f <= 30; f += 5) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) d0 = fmaxf(d0, bsim_mat_diff(a->bones[b].pose, anim[f * nb + b]));
    }
    RCHECK(d0 < 1e-4f, "influência 0 na armature = a Animated (%.2e)", d0);
    RigPhysInfo info;
    rigphys_info(&s, arm, &info);
    RCHECK(info.frames_cached >= 60, "mudar a influência não resimula: %d quadros no cache", info.frames_cached);
    // half on the armature: between the two
    a->dyn.influence = 0.5f;
    rp3_eval(&s, 20);
    vec3 tip = mat4_mul_point(a->bones[t2].pose, v3(0, 0.25f, 0));
    vec3 ta = mat4_mul_point(anim[20 * nb + t2], v3(0, 0.25f, 0)), ts = mat4_mul_point(sim[20 * nb + t2], v3(0, 0.25f, 0));
    float da = v3_len(v3_sub(tip, ta)), ds = v3_len(v3_sub(tip, ts));
    RCHECK(da > 0.2f * v3_len(v3_sub(ta, ts)) && ds > 0.2f * v3_len(v3_sub(ta, ts)), "influência 0,5: entre a animada e a simulada (%.3f, %.3f)", da, ds);
    // back to 1: the same as played, bit for bit (the cache never saw the influence)
    a->dyn.influence = 1;
    rp3_eval(&s, 20);
    RCHECK(memcmp(&a->bones[t2].pose, &sim[20 * nb + t2], sizeof(mat4)) == 0, "influência de volta a 1 = tocado (bit a bit)");
    // the influence keyed per bone: 0 at frame 1, 1 at frame 30
    anim_key_prop(&s, arm, "Belly", BONESIM_INFLUENCE_PROP, 0.0f, 1.0f, 0);
    anim_key_prop(&s, arm, "Belly", BONESIM_INFLUENCE_PROP, 1.0f, 30.0f, 0);
    rp3_eval(&s, 8);
    float kb = a->bones[belly].dyn.influence;
    float dk = bsim_mat_diff(a->bones[belly].pose, sim[8 * nb + belly]);
    RCHECK(kb > 0.01f && kb < 0.99f && dk > 1e-4f, "influência com keys no osso (%.3f no quadro 8)", kb);
    // and per armature (an object property)
    anim_key_prop(&s, arm, "", BONESIM_INFLUENCE_PROP, 0.25f, 1.0f, 0);
    rp3_eval(&s, 12);
    RCHECK(fabsf(a->dyn.influence - 0.25f) < 1e-6f, "influência da armature com key (%.3f)", a->dyn.influence);
    // clean the keys of the influence
    Action* act = scene_action(&s, s.objects[arm].layer_action[0]);
    for (int i = act ? act->curve_count - 1 : -1; i >= 0; i--)
        if (act->curves[i].channel == CH_PROP) action_remove_curve(act, i);
    a->dyn.influence = 1, a->bones[belly].dyn.influence = 1;
    // Show Animated: the keys alone, the cache kept, then back as it was
    a->dyn.show_animated = true;
    rp3_eval(&s, 25);
    float dsa = 0;
    for (int b = 0; b < nb; b++) dsa = fmaxf(dsa, bsim_mat_diff(a->bones[b].pose, anim[25 * nb + b]));
    rigphys_info(&s, arm, &info);
    RCHECK(dsa < 1e-5f && info.frames_cached >= 60, "só a Animated: as keys (%.2e), %d quadros guardados", dsa, info.frames_cached);
    a->dyn.show_animated = false;
    rp3_eval(&s, 25);
    RCHECK(memcmp(&a->bones[t2].pose, &sim[25 * nb + t2], sizeof(mat4)) == 0, "a simulação volta igual (bit a bit)");
    // off and on: the animation untouched
    a->dyn.enabled = false;
    rp3_eval(&s, 25);
    float doff = bsim_mat_diff(a->bones[t2].pose, anim[25 * nb + t2]);
    a->dyn.enabled = true;
    base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    RCHECK(doff < 1e-5f && (base ? action_key_count(base) : 0) == keys0, "desligar mostra a animação, as keys não mudam (%d)", keys0);
    // the start of the timeline: the animated pose, the simulation from zero
    rp3_eval(&s, 1);
    float dstart = 0;
    for (int b = 0; b < nb; b++) dstart = fmaxf(dstart, bsim_mat_diff(a->bones[b].pose, anim[1 * nb + b]));
    RCHECK(dstart < 1e-5f, "no primeiro quadro a simulação recomeça da pose animada (%.2e)", dstart);
    // scrubbing: jumps back and forth with the catch-up of the app give the frames as played
    bool same = true;
    int order[] = { 40, 12, 33, 2, 60, 21, 21, 5 };
    for (int i = 0; i < (int)(sizeof order / sizeof *order); i++) {
        int f = order[i];
        sim_catch_up(&s, f);
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) same = same && memcmp(&a->bones[b].pose, &sim[f * nb + b], sizeof(mat4)) == 0;
    }
    RCHECK(same, "arrastar a linha do tempo (40, 12, 33, 2, 60...) = tocado, bit a bit");
    scene_clear(&s);
}

static void test_bonesim_bake(void) {
    printf("bonesim: bake para keys e desfazer o bake\n");
    static Scene s;
    static mat4 sim[61 * 16];
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int nb = a->bone_count, t2 = armature_find_bone(a, "Tail.2"), belly = armature_find_bone(a, "Belly");
    bsim_play(&s, arm, sim);
    int layers0 = s.layer_count;
    const Action* base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    int keys0 = base ? action_key_count(base) : 0;
    a->dyn.show_animated = true; // baking shows nothing different: it simulates anyway
    char err[256];
    int n = bonesim_bake_keys(&s, arm, 0, err, sizeof err);
    a = object_armature(&s, &s.objects[arm]);
    RCHECK(n == 60, "bake de %d quadros (%s)", n, err);
    a->dyn.show_animated = false;
    int bl = bonesim_bake_layer(&s, arm);
    RCHECK(a->dyn.baked_keys && bl > 0 && s.layer_count == layers0 + 1 && !rigphys_armature_active(&s, arm),
           "uma camada nova ('%s'), o solucionador desligado", bl > 0 ? s.layers[bl].name : "?");
    float worst = 0;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) worst = fmaxf(worst, bsim_mat_diff(a->bones[b].pose, sim[f * nb + b]));
    }
    RCHECK(worst < 2e-4f, "as keys do bake mostram a simulação (pior %.2e), a mola com a translação", worst);
    base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    RCHECK((base ? action_key_count(base) : 0) == keys0, "a Animated (camada de base) não mudou");
    // muting the layer: the animated poses
    s.layers[bl].mute = true;
    rp3_eval(&s, 15);
    vec3 tip = mat4_mul_point(a->bones[t2].pose, v3(0, 0.25f, 0));
    s.layers[bl].mute = false;
    RCHECK(v3_len(v3_sub(tip, mat4_mul_point(sim[15 * nb + t2], v3(0, 0.25f, 0)))) > 0.01f, "camada do bake escondida: a Animated");
    // undo the bake: the layer goes, the simulation comes back as it was
    RCHECK(bonesim_unbake_keys(&s, arm), "desfazer o bake");
    a = object_armature(&s, &s.objects[arm]);
    RCHECK(!a->dyn.baked_keys && s.layer_count == layers0 && rigphys_armature_active(&s, arm), "a camada saiu, simula de novo");
    rp3_eval(&s, 1); // the runtime comes back with the first evaluation
    sim_catch_up(&s, 30);
    rp3_eval(&s, 30);
    RCHECK(memcmp(&a->bones[belly].pose, &sim[30 * nb + belly], sizeof(mat4)) == 0, "a simulação volta bit a bit (quadro 30)");
    scene_clear(&s);
}

// A constraint on the first bone of a chain: the bake's keys hold the pose after it, so it must not apply again over
// them (0.10 applied it twice); muted, the Animated with the constraint.
static void test_bonesim_bake_constraints(void) {
    printf("bonesim: restrição no primeiro osso da cadeia sob o bake\n");
    static Scene s;
    static mat4 anim[61 * 16], sim[61 * 16];
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int nb = a->bone_count, t0 = armature_find_bone(a, "Tail.0");
    int k = bone_constraint_add(&a->bones[t0], CON_LIMIT_ROTATION);
    RCHECK(k >= 0, "Limit Rotation em Tail.0");
    if (k < 0) {
        scene_clear(&s);
        return;
    }
    BoneConstraint* c = &a->bones[t0].cons[k];
    for (int i = 0; i < 3; i++) c->axis[i] = true, c->min[i] = c->max[i] = 0;
    c->influence = 0.5f;
    rig_touch(&s);
    a->dyn.enabled = false;
    bsim_play(&s, arm, anim);
    a->dyn.enabled = true;
    bsim_play(&s, arm, sim);
    char err[256];
    int n = bonesim_bake_keys(&s, arm, 0, err, sizeof err);
    a = object_armature(&s, &s.objects[arm]);
    RCHECK(n == 60, "bake de %d quadros (%s)", n, err);
    float worst = 0, worst_t0 = 0;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) worst = fmaxf(worst, bsim_mat_diff(a->bones[b].pose, sim[f * nb + b]));
        worst_t0 = fmaxf(worst_t0, bsim_mat_diff(a->bones[t0].pose, sim[f * nb + t0]));
    }
    RCHECK(worst < 2e-4f, "as keys do bake = a simulação com a restrição uma vez (pior %.2e, Tail.0 %.2e)", worst, worst_t0);
    int bl = bonesim_bake_layer(&s, arm);
    s.layers[bl].mute = true;
    float dmute = 0;
    for (int f = 5; f <= 30; f += 5) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) dmute = fmaxf(dmute, bsim_mat_diff(a->bones[b].pose, anim[f * nb + b]));
    }
    s.layers[bl].mute = false;
    RCHECK(dmute < 1e-5f, "camada do bake desligada: a Animated com a restrição inteira (%.2e)", dmute);
    s.layers[bl].weight = 0.5f;
    rp3_eval(&s, 20);
    float half = bonesim_baked_constraints(&s, arm, t0, 20.0f), other = bonesim_baked_constraints(&s, arm, 0, 20.0f);
    s.layers[bl].weight = 1.0f;
    RCHECK(fabsf(half - 0.5f) < 1e-6f && other == 1.0f, "peso 0,5: metade da restrição nos ossos do bake (%.2f), inteira no resto (%.2f)",
           half, other);
    RCHECK(bonesim_unbake_keys(&s, arm) && bonesim_baked_constraints(&s, arm, t0, 20.0f) == 1.0f, "desfeito o bake: a restrição inteira");
    scene_clear(&s);
}

// The jiggle's head collides too (0.10: only the tail side did): a collider capsule next to Belly's head on +X, where
// the head swings when the armature stops.
static void test_bonesim_head_collision(void) {
    printf("bonesim: a cabeça da mola colide (a cápsula inteira)\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int belly = armature_find_bone(a, "Belly");
    int wall = armature_add_bone(a, "Wall", v3(0.09f, 0.15f, 1.0f), v3(0.09f, 0.15f, 1.2f));
    armature_set_bone_parent(a, wall, 0, false);
    a->revision++;
    armature_update(a);
    belly = armature_find_bone(a, "Belly");
    bonesim_set_kind(&a->bones[wall], BSK_COLLIDER);
    a->bones[wall].dyn.radius = 0.02f;
    float rr = a->bones[belly].dyn.radius + a->bones[wall].dyn.radius;
    rig_touch(&s);
    float pen[2] = { -1, -1 };
    for (int pass = 0; pass < 2; pass++) { // without the wall: how far the head goes into its place; with it
        a->bones[wall].dyn.collider = pass == 1;
        rigphys_reset(&s, arm);
        for (int f = 1; f <= 60; f++) {
            rp3_eval(&s, f);
            mat4 w = object_matrix(&s.objects[arm]);
            vec3 h = rp3_head_world(&s, arm, belly);
            vec3 p = mat4_mul_point(w, a->bones[wall].head), q = mat4_mul_point(w, a->bones[wall].tail);
            float t = clampf(v3_dot(v3_sub(h, p), v3_sub(q, p)) / v3_dot(v3_sub(q, p), v3_sub(q, p)), 0, 1);
            float dist = v3_len(v3_sub(h, v3_add(p, v3_scale(v3_sub(q, p), t))));
            pen[pass] = fmaxf(pen[pass], rr - dist);
        }
    }
    RCHECK(pen[0] > 0.005f, "sem o colisor a cabeça entra no lugar dele (%.4f m)", pen[0]);
    RCHECK(pen[1] < 1e-3f, "com o colisor a cabeça fica fora (%.4f m)", pen[1]);
    RCHECK(rp3_finite_pose(a), "pose finita");
    scene_clear(&s);
}

// Selecting another bone changes the key the viewport compares to push its Select undo step (0.10: Ctrl+Z of the bake
// went back to the bone active at the step before).
static void test_bonesim_select_key(void) {
    printf("bonesim: seleção de ossos como passo de desfazer\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int belly = armature_find_bone(a, "Belly"), t2 = armature_find_bone(a, "Tail.2");
    bone_select_hit(a, t2, 0, false, false);
    uint64_t k0 = bone_selection_key(a);
    bone_select_hit(a, t2, 0, false, false);
    uint64_t k1 = bone_selection_key(a);
    bone_select_hit(a, belly, 0, false, false);
    uint64_t k2 = bone_selection_key(a);
    a->active = t2;
    uint64_t k3 = bone_selection_key(a);
    RCHECK(k0 == k1 && k1 != k2 && k2 != k3, "clicar no mesmo osso não muda nada; outro osso ou outro ativo muda");
    scene_clear(&s);
}

static void test_bonesim_copy(void) {
    printf("bonesim: copiar, colar, copiar para os selecionados e espelho X\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Head");
    int el = armature_add_bone(a, "Ear.L", v3(0.1f, 0, 1.7f), v3(0.15f, 0, 1.9f));
    int er = armature_add_bone(a, "Ear.R", v3(-0.1f, 0, 1.7f), v3(-0.15f, 0, 1.9f));
    int tail = armature_add_bone(a, "Tail", v3(0, -0.1f, 1.0f), v3(0, -0.4f, 1.0f));
    int src = armature_add_bone(a, "Src.L", v3(0.3f, 0, 1.0f), v3(0.3f, 0, 0.8f));
    int srcr = armature_add_bone(a, "Src.R", v3(-0.3f, 0, 1.0f), v3(-0.3f, 0, 0.8f));
    bonesim_set_kind(&a->bones[src], BSK_JIGGLE);
    a->bones[src].dyn.jiggle_freq = 4.25f;
    a->bones[src].tissue.fat = 0.6f, a->bones[src].tissue.side = 0.7f;
    a->bones[el].dyn.influence = 0.3f;
    BoneSimClip c;
    bonesim_copy(&a->bones[src], BONESIM_COPY_ALL, &c);
    bonesim_paste(&a->bones[tail], &c, false);
    RCHECK(bonesim_kind(&a->bones[tail]) == BSK_JIGGLE && a->bones[tail].dyn.jiggle_freq == 4.25f && a->bones[tail].tissue.side == 0.7f,
           "colar: tipo, ajustes e músculo");
    bonesim_paste(&a->bones[tail], &c, true);
    RCHECK(a->bones[tail].tissue.side == -0.7f, "colar espelhado: o lado do músculo trocado");
    // only the dynamics
    bone_tissue_defaults(&a->bones[tail].tissue);
    bonesim_copy(&a->bones[src], BONESIM_COPY_DYN, &c);
    bonesim_paste(&a->bones[tail], &c, false);
    RCHECK(a->bones[tail].tissue.fat == 0, "só a simulação: o músculo e a gordura ficam");
    // Copy to Selected with the mirrors: Ear.L selected, Ear.R gets the mirror, the influence of each stays
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = false;
    a->bones[el].select = true;
    int n = bonesim_copy_to_selected(a, src, BONESIM_COPY_ALL, true);
    RCHECK(n == 3, "copiar para os selecionados com espelhos: %d ossos (Ear.L, Ear.R e Src.R)", n);
    RCHECK(bonesim_kind(&a->bones[el]) == BSK_JIGGLE && bonesim_kind(&a->bones[er]) == BSK_JIGGLE && a->bones[el].dyn.influence == 0.3f,
           "os dois lados simulam, a influência do alvo fica");
    RCHECK(a->bones[el].tissue.side == 0.7f && a->bones[er].tissue.side == -0.7f && a->bones[srcr].tissue.side == -0.7f,
           "o lado espelhado recebe o músculo espelhado");
    bonesim_set_kind(&a->bones[srcr], BSK_NONE);
    RCHECK(bonesim_copy_to_mirror(a, src, BONESIM_COPY_ALL) && bonesim_kind(&a->bones[srcr]) == BSK_JIGGLE, "para o lado espelhado");
    RCHECK(!bonesim_copy_to_mirror(a, tail, BONESIM_COPY_ALL), "osso central: sem espelho");
    scene_clear(&s);
}

static void test_bonesim_file(void) {
    printf("bonesim: .tlend v86 ida e volta\n");
    static Scene s, r;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    Bone* belly = &a->bones[armature_find_bone(a, "Belly")];
    belly->dyn.jiggle_freq = 3.75f, belly->dyn.jiggle_range = 0.33f, belly->dyn.influence = 0.6f;
    a->dyn.influence = 0.8f, a->dyn.show_animated = true;
    char err[256];
    int n = bonesim_bake_keys(&s, arm, 0, err, sizeof err);
    a = object_armature(&s, &s.objects[arm]);
    const char* path = "tlender_test_bonesim.tlend";
    View3D v;
    view3d_init(&v);
    bool ok = n > 0 && scene_save_file(&s, &v, path, err, sizeof err);
    RCHECK(ok, "salvar (%s)", err);
    ok = ok && scene_load_file(&r, NULL, path, err, sizeof err);
    RCHECK(ok, "abrir (%s)", err);
    if (ok) {
        int ra = -1;
        for (int i = 0; i < r.object_count; i++)
            if (r.objects[i].type == OBJ_ARMATURE) ra = i;
        const Armature* b = ra >= 0 ? object_armature_c(&r, &r.objects[ra]) : NULL;
        RCHECK(b && memcmp(&b->dyn, &a->dyn, sizeof a->dyn) == 0, "camadas da armature (influência, só a Animated, bake '%s')",
               b ? b->dyn.bake_layer : "?");
        bool bones = b && b->bone_count == a->bone_count;
        for (int k = 0; bones && k < a->bone_count; k++) bones = memcmp(&a->bones[k].dyn, &b->bones[k].dyn, sizeof a->bones[k].dyn) == 0;
        RCHECK(bones, "tipo, mola e influência de cada osso iguais");
        RCHECK(bonesim_bake_layer(&r, ra) > 0, "a camada do bake volta com o arquivo");
        scene_clear(&r);
    }
    tl_remove_file(path);
    scene_clear(&s);
}

// tlender_tests bonesim-scene <file>: the rig of the tests (a jiggle belly, a tail chain, a hanging ring) moving, with a
// body mesh, for the app.
static int make_bonesim_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->dyn.show_capsules = true;
    a->active = armature_find_bone(a, "Belly");
    s.active = arm;
    s.objects[arm].selected = true;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "ok" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// The simulation reaches what depends on a simulated bone while playing, not only after the bake (bug of 20/11/2026):
// a deform bone copying Belly (Copy Transforms, as a rig's DEF bones copy its controls), a mesh weighted to it and to
// Belly itself. Playing, DefBelly = Belly's simulated pose and the mesh follows both, frame by frame.
static void test_bonesim_followers(void) {
    printf("bonesim: o que depende do osso simulado segue a simulação ao tocar\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int belly = armature_find_bone(a, "Belly");
    int def = armature_add_bone(a, "DefBelly", a->bones[belly].head, a->bones[belly].tail);
    armature_set_bone_parent(a, def, 0, false);
    int k = bone_constraint_add(&a->bones[def], CON_COPY_TRANSFORMS);
    if (k >= 0) snprintf(a->bones[def].cons[k].target, sizeof a->bones[def].cons[k].target, "Belly");
    a->revision++;
    armature_update(a);
    // the mesh: one vertex on DefBelly's tail, one on Belly's tail
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    int gd = mesh_vgroup_add(m, "DefBelly"), gb = mesh_vgroup_add(m, "Belly");
    vec3 tip = a->bones[belly].tail;
    uint32_t v0 = mesh_add_vert(m, tip), v1 = mesh_add_vert(m, v3_add(tip, v3(0.01f, 0, 0))), v2 = mesh_add_vert(m, v3_add(tip, v3(0, 0, 0.01f)));
    uint32_t f[3] = { v0, v1, v2 };
    mesh_add_face(m, f, 3);
    mesh_set_weight(m, gd, v0, 1.0f);
    mesh_set_weight(m, gb, v1, 1.0f);
    mesh_set_weight(m, gb, v2, 1.0f);
    mesh_rebuild(m);
    mesh_weights_changed(m);
    m->refcount = 1;
    Object* o = scene_new_object(&s, OBJ_MESH, "Pele", v3(0, 0, 0));
    o->mesh = mi;
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    o->deform_modifier = true;
    o->deform_armature = arm;
    int mesh_obj = s.object_count - 1;
    rig_touch(&s);
    RCHECK(k >= 0, "Copy Transforms em DefBelly");
    float worst_bone = 0, worst_def = 0, worst_direct = 0, moved = 0;
    for (int fr = 1; fr <= 40; fr++) {
        rp3_eval(&s, fr);
        a = object_armature(&s, &s.objects[arm]);
        worst_bone = fmaxf(worst_bone, bsim_mat_diff(a->bones[def].pose, a->bones[belly].pose));
        const Mesh* em = object_eval_mesh(&s, &s.objects[mesh_obj]);
        if (!em) continue;
        vec3 want = mat4_mul_point(a->bones[belly].pose, v3(0, a->bones[belly].length, 0));
        worst_def = fmaxf(worst_def, v3_len(v3_sub(em->co[v0], want)));
        mat4 rinv;
        if (!mat4_inverse(a->bones[belly].rest, &rinv)) rinv = mat4_identity();
        mat4 skin = mat4_mul(a->bones[belly].pose, rinv);
        const Mesh* om = &s.meshes[mi];
        worst_direct = fmaxf(worst_direct, v3_len(v3_sub(em->co[v1], mat4_mul_point(skin, om->co[v1]))));
        moved = fmaxf(moved, v3_len(v3_sub(em->co[v0], tip)));
    }
    RCHECK(worst_bone < 1e-4f, "DefBelly copia o Belly simulado em todos os quadros (pior %.2e)", worst_bone);
    RCHECK(worst_def < 1e-3f && moved > 0.01f, "a malha do osso que copia segue a simulação (pior %.2e m, mexeu %.3f m)", worst_def, moved);
    RCHECK(worst_direct < 1e-3f, "a malha do osso simulado segue a simulação (pior %.2e m)", worst_direct);
    scene_clear(&s);
}

// Bake into the Timeline's action (20/11/2026): Tail.0 keyed (its own animation, the physics' goal); the bake writes the
// animation with the physics into the base action, a key per frame on the simulated bones (the Timeline shows them),
// the solver off; Undo Bake brings the action from before back. Posing in Pose Mode shows the Animated (sim_posing).
static void test_bonesim_bake_action(void) {
    printf("bonesim: bake para a ação da timeline, desfazer e posar com a física\n");
    static Scene s;
    static mat4 sim[61 * 16], anim[61 * 16];
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int nb = a->bone_count, t0 = armature_find_bone(a, "Tail.0");
    // Tail.0 wags: its own keys
    for (int f = 1; f <= 60; f += 10) {
        float an = (f / 10 % 2 ? 0.6f : -0.6f);
        float q[4] = { cosf(an * 0.5f), 0, 0, sinf(an * 0.5f) };
        memcpy(a->bones[t0].quat, q, sizeof q);
        anim_key_bone(&s, arm, t0, (float)f, KEY_ROT, 0, 0);
    }
    rig_touch(&s);
    a->dyn.enabled = false;
    bsim_play(&s, arm, anim);
    a->dyn.enabled = true;
    bsim_play(&s, arm, sim);
    a = object_armature(&s, &s.objects[arm]);
    float follow = 0, apart = 0;
    for (int f = 2; f <= 60; f++) {
        vec3 ta = mat4_mul_point(anim[f * nb + t0], v3(0, 0.25f, 0)), ts = mat4_mul_point(sim[f * nb + t0], v3(0, 0.25f, 0));
        apart = fmaxf(apart, v3_len(v3_sub(ta, ts)));
        follow += ta.x * ts.x > 0 ? 1.0f : 0.0f;
    }
    RCHECK(apart > 0.005f && follow > 30, "a física segue a animação do próprio osso (ponta no mesmo lado em %.0f de 59 quadros, até %.3f m de diferença)", follow, apart);
    // Pose Mode: the Animated
    sim_set_posing(arm);
    rp3_eval(&s, 25);
    a = object_armature(&s, &s.objects[arm]);
    float posed = bsim_mat_diff(a->bones[t0].pose, anim[25 * nb + t0]);
    sim_set_posing(-1);
    RCHECK(posed < 1e-5f, "posando em Modo Pose: a pose animada, não a física (%.2e)", posed);
    // the bake into the action
    const Action* base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    int keys0 = base ? action_key_count(base) : 0, layers0 = s.layer_count;
    char err[256];
    int n = bonesim_bake_keys_to(&s, arm, BONESIM_BAKE_ACTION, 0, err, sizeof err);
    a = object_armature(&s, &s.objects[arm]);
    base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    const FCurve* cu = base ? action_find_curve_c(base, "Tail.0", CH_ROT_W, NULL) : NULL;
    RCHECK(n == 60 && bonesim_baked_in_action(&s, arm) && s.layer_count == layers0 && !rigphys_armature_active(&s, arm),
           "bake de %d quadros na ação (%s), sem camada nova, o solucionador desligado", n, err);
    RCHECK(cu && cu->count == 60, "a ação da timeline com uma key por quadro em Tail.0 (%d)", cu ? cu->count : -1);
    float worst = 0;
    for (int f = 1; f <= 60; f++) {
        rp3_eval(&s, f);
        for (int b = 0; b < nb; b++) worst = fmaxf(worst, bsim_mat_diff(a->bones[b].pose, sim[f * nb + b]));
    }
    RCHECK(worst < 2e-4f, "as keys da ação mostram a animação com a física (pior %.2e)", worst);
    RCHECK(bonesim_unbake_keys(&s, arm), "desfazer o bake da ação");
    a = object_armature(&s, &s.objects[arm]);
    base = scene_action_c(&s, s.objects[arm].layer_action[0]);
    RCHECK(!a->dyn.baked_keys && base && action_key_count(base) == keys0 && rigphys_armature_active(&s, arm),
           "a ação de antes voltou (%d keys, antes %d) e simula de novo", base ? action_key_count(base) : -1, keys0);
    scene_clear(&s);
}

// #179: a heavy chain of short bones pointing up (the Mangle's wires on its head) falls over and hangs nearly opposite
// to its animated direction; there the bone's turn from the animated pose is a half turn whose axis was any. Each bone
// must turn smoothly from frame to frame (the wires spun wildly).
static float bsim_turn_deg(mat4 a, mat4 b) {
    mat4 r = mat4_identity();
    vec3 ax[3] = { v3_norm(v3(a.m[0], a.m[1], a.m[2])), v3_norm(v3(a.m[4], a.m[5], a.m[6])), v3_norm(v3(a.m[8], a.m[9], a.m[10])) };
    vec3 bx[3] = { v3_norm(v3(b.m[0], b.m[1], b.m[2])), v3_norm(v3(b.m[4], b.m[5], b.m[6])), v3_norm(v3(b.m[8], b.m[9], b.m[10])) };
    float tr = v3_dot(ax[0], bx[0]) + v3_dot(ax[1], bx[1]) + v3_dot(ax[2], bx[2]); // trace of A^T B
    (void)r;
    return TL_RAD2DEG(acosf(fmaxf(-1.0f, fminf(1.0f, (tr - 1.0f) * 0.5f))));
}

// One run of the chain: the head moving (side to side and nodding) or still and tilted. out: the largest turn of a link
// from frame to frame, the largest twist on top of the change of its direction (the spin about itself), the angle the
// first link hangs at from straight up at the end.
static void bsim_chain_run(bool still, float* turn, float* twist, float* hang, int* at_f, int* at_b) {
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Head");
    a->bones[0].tail = v3(0, 0, 0.4f);
    int prev = 0, first = -1, n = 7;
    for (int k = 0; k < n; k++) { // seven links of 6 cm pointing up from the head, as the Mangle's wires
        char name[32];
        snprintf(name, sizeof name, "Wire.%d", k);
        float z0 = 0.4f + 0.06f * (float)k;
        int b = armature_add_bone(a, name, v3(0.01f, 0, z0), v3(0.01f, 0, z0 + 0.06f));
        armature_set_bone_parent(a, b, prev, prev != 0);
        if (first < 0) first = b;
        prev = b;
    }
    a->revision++;
    armature_update(a);
    for (int b = first; b < first + n; b++) { // Dynamic Chain, Heavy Chain
        bonesim_set_kind(&a->bones[b], BSK_CHAIN);
        bone_dynamics_preset(&a->bones[b].dyn, DYN_PRESET_CHAIN, 0.06f);
        a->bones[b].dyn.enabled = true;
        a->bones[b].dyn.collide_mesh = false;
    }
    s.frame_start = 1, s.frame_end = 150;
    Object* o = &s.objects[arm];
    if (still) o->rot = v3(0, 0.25f, 0); // tilted: the chain falls over
    for (int f = 1; f <= 150 && !still; f += 15) {
        o->loc = v3(0.25f * sinf((float)f * 0.21f), 0.1f * cosf((float)f * 0.13f), 0);
        o->rot = v3(0.35f * sinf((float)f * 0.17f), 0.2f * cosf((float)f * 0.11f), 0);
        anim_key_object(&s, arm, (float)f, KEY_LOC | KEY_ROT, 0, 0);
    }
    rig_touch(&s);
    mat4 prev_w[16];
    *turn = *twist = *hang = 0;
    *at_f = *at_b = 0;
    for (int f = 1; f <= 150; f++) {
        rp3_eval(&s, f);
        const Armature* aa = object_armature_c(&s, &s.objects[arm]);
        mat4 ow = object_matrix(&s.objects[arm]);
        for (int k = 0; k < n; k++) {
            mat4 w = mat4_mul(ow, aa->bones[first + k].pose);
            if (f > (still ? 80 : 20)) { // still: after it settled
                vec3 y0 = v3_norm(v3(prev_w[k].m[4], prev_w[k].m[5], prev_w[k].m[6])), y1 = v3_norm(v3(w.m[4], w.m[5], w.m[6]));
                float t = bsim_turn_deg(prev_w[k], w), sw = TL_RAD2DEG(acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(y0, y1)))));
                if (t > *turn) *turn = t, *at_f = f, *at_b = k;
                if (t - sw > *twist) *twist = t - sw;
            }
            prev_w[k] = w;
            if (f == 150 && k == 0) *hang = TL_RAD2DEG(acosf(fmaxf(-1.0f, fminf(1.0f, v3_norm(v3(w.m[4], w.m[5], w.m[6])).z))));
        }
    }
    scene_clear(&s);
}

static void test_bonesim_heavy_chain_up(void) {
    printf("simulação de ossos: corrente pesada de ossos curtos para cima não gira à toa (#179)\n");
    float turn, twist, hang;
    int f, b;
    bsim_chain_run(true, &turn, &twist, &hang, &f, &b);
    printf("  parada: pendurada a %.0f° de cima; depois de assentar, o maior giro de um elo num quadro %.1f° (torção %.1f°)\n", hang, turn,
           twist);
    CHECK(hang > 150.0f, "a corrente cai e fica pendurada (%.0f° da direção para cima)", hang);
    CHECK(turn < 10.0f, "parada, ela assenta: nenhum elo gira mais de 10° num quadro depois do quadro 80 (%.1f°, Wire.%d, quadro %d)",
          turn, b, f);
    bsim_chain_run(false, &turn, &twist, &hang, &f, &b);
    printf("  com a cabeça balançando: o maior giro de um elo num quadro %.1f° (Wire.%d, quadro %d), a maior torção a mais %.1f°\n", turn,
           b, f, twist);
    CHECK(twist < 10.0f, "nenhum elo gira em volta de si além da direção (%.1f° num quadro)", twist);
    CHECK(turn < 90.0f, "nenhum elo vira de lado de um quadro para o outro (%.1f°, Wire.%d, quadro %d)", turn, b, f);
}

// 22/11/2026 (the user's BonesCollision.tlend): a heavy chain hanging over a still sphere the user marked as Collision,
// its root a little inside it as wires lying on a body are: it was thrown around and whirled about the sphere for ever
// (the push out of it kept as speed, the speed into it kept, the push given to the link above as a kick, the middle
// asked as far out as the tail with the head inside). It settles on the sphere, outside it.
static void test_bonesim_chain_on_sphere(void) {
    printf("simulação de ossos: corrente pesada sobre uma esfera parada assenta (BonesCollision)\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Root");
    a->bones[0].head = v3(0, 0, 1.2f);
    a->bones[0].tail = v3(0, 0, 1.0f);
    int prev = 0, first = -1, n = 5;
    for (int k = 0; k < n; k++) { // five 10 cm links hanging down from the root, along the sphere
        char name[32];
        snprintf(name, sizeof name, "Wire.%d", k);
        int b = armature_add_bone(a, name, v3(0, 0, 1.0f - 0.1f * (float)k), v3(0, 0, 0.9f - 0.1f * (float)k));
        armature_set_bone_parent(a, b, prev, true);
        if (first < 0) first = b;
        prev = b;
    }
    a->revision++;
    armature_update(a);
    for (int b = first; b < first + n; b++) {
        bonesim_set_kind(&a->bones[b], BSK_CHAIN);
        bone_dynamics_preset(&a->bones[b].dyn, DYN_PRESET_CHAIN, 0.1f);
        a->bones[b].dyn.enabled = true;
        a->bones[b].dyn.collide_mesh = true;
        a->bones[b].dyn.radius = 0.012f;
    }
    a->dyn.collide_others = true;
    // a 5 cm sphere beside the third link, the wire's capsule 1 cm into it at rest (the leg's wire of BonesCollision)
    float sr = 0.05f;
    vec3 sc = v3(sr + 0.012f - 0.01f, 0, 0.75f);
    int so = scene_add_uv_sphere(&s, 24, 12, sr, sc);
    s.objects[so].collision.use = true;
    s.frame_start = 1, s.frame_end = 160;
    rig_touch(&s);
    mat4 prev_w[8];
    float turn = 0, inside = 0;
    int at_f = 0;
    for (int f = 1; f <= 160; f++) {
        rp3_eval(&s, f);
        const Armature* aa = object_armature_c(&s, &s.objects[arm]);
        mat4 ow = object_matrix(&s.objects[arm]);
        for (int k = 0; k < n; k++) {
            mat4 w = mat4_mul(ow, aa->bones[first + k].pose);
            if (f > 100) {
                float t = bsim_turn_deg(prev_w[k], w);
                if (t > turn) turn = t, at_f = f;
                vec3 tail = rp3_tail_world(&s, arm, first + k);
                float in = sr + 0.012f - v3_len(v3_sub(tail, sc)); // the tail sphere inside the collider
                if (in > inside) inside = in;
            }
            prev_w[k] = w;
        }
    }
    printf("  depois de assentar: o maior giro de um elo num quadro %.1f° (quadro %d), a ponta mais funda %.1f mm\n", turn, at_f,
           inside * 1000.0f);
    CHECK(turn < 10.0f, "a corrente assenta sobre a esfera: nenhum elo gira mais de 10° num quadro depois do 100 (%.1f°)", turn);
    CHECK(inside < 0.006f, "as pontas ficam fora da esfera (no máximo %.1f mm dentro)", inside * 1000.0f);
    scene_clear(&s);
}

static void test_bonesim_all(void) {
    test_bonesim_chain_on_sphere();
    test_bonesim_kinds();
    test_bonesim_independent();
    test_bonesim_layers();
    test_bonesim_bake();
    test_bonesim_bake_constraints();
    test_bonesim_head_collision();
    test_bonesim_select_key();
    test_bonesim_copy();
    test_bonesim_file();
    test_bonesim_followers();
    test_bonesim_bake_action();
    test_bonesim_heavy_chain_up();
}
