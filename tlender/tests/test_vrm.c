// VRM spring bones in glTF (tlender_tests vrm, also in bonesim and the whole suite): synthetic VRM 1.0 (.gltf with
// VRMC_springBone) and VRM 0.x (.vrm, a GLB with secondaryAnimation) files read into the Bone Simulation, the colliders
// as collider bones, and the export (VRMC_springBone, the springs' tails, the colliders) read back. Uses the glTF
// test helpers (test_io_gltf.c, included before).

// The rig of the files: Hips (1 m up), the chain Hair.0 > Hair.1 > Hair.2 hanging behind from 1.5 m (0.2 m each, the
// last joint only a tail) and Head (1.6 m), skinned to a triangle on Hips; ext: the "extensions" member.
static void vrm_body(GtBuild* b, char* body, size_t cap, const char* ext) {
    // world translations (glTF, +Y up) of the joints Hips, Hair.0, Hair.1, Hair.2, Head: the inverse bind matrices
    static const float W[5][3] = { { 0, 1, 0 }, { 0, 1.5f, -0.1f }, { 0, 1.3f, -0.1f }, { 0, 1.1f, -0.1f }, { 0, 1.6f, 0 } };
    float ibm[5][16];
    for (int j = 0; j < 5; j++) {
        memset(ibm[j], 0, sizeof ibm[j]);
        ibm[j][0] = ibm[j][5] = ibm[j][10] = ibm[j][15] = 1;
        ibm[j][12] = -W[j][0], ibm[j][13] = -W[j][1], ibm[j][14] = -W[j][2];
    }
    float tri[3][3] = { { -0.2f, 1, 0 }, { 0.2f, 1, 0 }, { 0, 1.2f, 0 } };
    float jw[3][4] = { { 1, 0, 0, 0 }, { 1, 0, 0, 0 }, { 1, 0, 0, 0 } };
    uint8_t jj[3][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    int ai = gb_acc(b, gb_view(b, ibm, sizeof ibm, 0), GLTF_FLOAT, 5, "MAT4", false, NULL);
    int ap = gb_acc(b, gb_view(b, tri, sizeof tri, 0), GLTF_FLOAT, 3, "VEC3", false, ",\"min\":[-0.2,1,0],\"max\":[0.2,1.2,0]");
    int aw = gb_acc(b, gb_view(b, jw, sizeof jw, 0), GLTF_FLOAT, 3, "VEC4", false, NULL);
    int aj = gb_acc(b, gb_view(b, jj, sizeof jj, 0), GLTF_UNSIGNED_BYTE, 3, "VEC4", false, NULL);
    snprintf(body, cap,
             "\"scene\":0,\"scenes\":[{\"nodes\":[0,6]}],"
             "\"nodes\":[{\"name\":\"Armature\",\"children\":[1]},"
             "{\"name\":\"Hips\",\"translation\":[0,1,0],\"children\":[2,5]},"
             "{\"name\":\"Hair.0\",\"translation\":[0,0.5,-0.1],\"children\":[3]},"
             "{\"name\":\"Hair.1\",\"translation\":[0,-0.2,0],\"children\":[4]},"
             "{\"name\":\"Hair.2\",\"translation\":[0,-0.2,0]},"
             "{\"name\":\"Head\",\"translation\":[0,0.6,0]},"
             "{\"name\":\"Body\",\"mesh\":0,\"skin\":0}],"
             "\"skins\":[{\"joints\":[1,2,3,4,5],\"inverseBindMatrices\":%d}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":%d,\"JOINTS_0\":%d,\"WEIGHTS_0\":%d}}]}],"
             "\"extensionsUsed\":[\"%s\"],\"extensions\":{%s}",
             ai, ap, aj, aw, strstr(ext, "VRMC") ? "VRMC_springBone" : "VRM", ext);
}

// The same document as a GLB (a .vrm): the JSON chunk and the buffer as the BIN chunk.
static bool vrm_write_glb(const GtBuild* b, const char* path, const char* body) {
    size_t n = strlen(body) + strlen(b->views) + strlen(b->accs) + 256;
    char* json = malloc(n);
    snprintf(json, n, "{\"asset\":{\"version\":\"2.0\"},%s,\"bufferViews\":[%s],\"accessors\":[%s],\"buffers\":[{\"byteLength\":%d}]}",
             body, b->views, b->accs, (int)b->len);
    size_t jl = (strlen(json) + 3) & ~(size_t)3, bl = (b->len + 3) & ~(size_t)3, total = 12 + 8 + jl + 8 + bl;
    uint8_t* glb = calloc(total, 1);
    uint32_t hdr[5] = { GLB_MAGIC, 2, (uint32_t)total, (uint32_t)jl, GLB_CHUNK_JSON };
    memcpy(glb, hdr, 20);
    memset(glb + 20, ' ', jl);
    memcpy(glb + 20, json, strlen(json));
    uint32_t bh[2] = { (uint32_t)bl, GLB_CHUNK_BIN };
    memcpy(glb + 20 + jl, bh, 8);
    memcpy(glb + 28 + jl, b->bin, b->len);
    bool ok = gltf_write_file(path, glb, total, NULL, 0);
    free(glb);
    free(json);
    return ok;
}

static const Armature* vrm_armature(Scene* s, int* obj) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE) {
            *obj = i;
            return object_armature_c(s, &s->objects[i]);
        }
    *obj = -1;
    return NULL;
}

static float vrm_bone_len(const Scene* s, int obj, const Armature* a, int b) {
    mat4 w = object_matrix(&s->objects[obj]);
    return v3_len(v3_sub(mat4_mul_point(w, a->bones[b].tail), mat4_mul_point(w, a->bones[b].head)));
}

static vec3 vrm_world(const Scene* s, int obj, vec3 p) { return mat4_mul_point(object_matrix(&s->objects[obj]), p); }

static void test_vrm_conversion(void) {
    printf("vrm: conversão dos ajustes (ida e volta)\n");
    VrmJoint j, k;
    gltf_vrm_joint_default(&j);
    j.stiffness = 0.8f, j.gravity_power = 0.3f, j.drag = 0.35f, j.hit_radius = 0.04f;
    BoneDynamics d;
    memset(&d, 0, sizeof d);
    d.influence = 0.7f;
    gltf_vrm_joint_to_dynamics(&j, 0.25f, &d);
    gltf_vrm_dynamics_to_joint(&d, 0.25f, &k);
    CHECK(d.enabled && d.mode == BSIM_CHAIN && d.influence == 0.7f && !d.collide_mesh && d.angle_limit >= TL_PI - 1e-6f,
          "uma junta vira uma cadeia livre que não colide com malhas, a influência fica");
    CHECK(fabsf(k.stiffness - j.stiffness) < 1e-5f && fabsf(k.gravity_power - j.gravity_power) < 1e-5f && fabsf(k.drag - j.drag) < 1e-5f &&
              fabsf(k.hit_radius - j.hit_radius) < 1e-7f,
          "de volta: rigidez %.4f, gravidade %.4f, arrasto %.4f, raio %.4f", k.stiffness, k.gravity_power, k.drag, k.hit_radius);
    // the same equilibrium: VRM's sag angle tan = gravity / stiffness; Tlender's sag gravity * g / 24^2 / alpha (a length)
    float sag_vrm = j.gravity_power / j.stiffness, sag_tl = d.gravity * 9.81f / (24.0f * 24.0f) / d.stiffness / 0.25f;
    CHECK(fabsf(sag_vrm - sag_tl) < 1e-3f * sag_vrm, "o mesmo equilíbrio sob a gravidade (%.4f, %.4f)", sag_vrm, sag_tl);
    j.gravity_dir[0] = 1, j.gravity_dir[1] = 0; // sideways: no part down
    gltf_vrm_joint_to_dynamics(&j, 0.25f, &d);
    CHECK(d.gravity == 0, "gravidade de lado: só a parte para baixo (%.3f)", d.gravity);
}

static void test_vrm_import_v1(void) {
    printf("vrm: VRMC_springBone (VRM 1.0)\n");
    GtBuild b;
    memset(&b, 0, sizeof b);
    char body[8192];
    vrm_body(&b, body, sizeof body,
             "\"VRMC_springBone\":{\"specVersion\":\"1.0\","
             "\"colliders\":[{\"node\":5,\"shape\":{\"sphere\":{\"offset\":[0,0.1,0],\"radius\":0.12}}},"
             "{\"node\":1,\"shape\":{\"capsule\":{\"offset\":[0,0,0],\"radius\":0.1,\"tail\":[0,0.4,0]}}}],"
             "\"colliderGroups\":[{\"name\":\"Body\",\"colliders\":[0,1]}],"
             "\"springs\":[{\"name\":\"Hair\",\"joints\":["
             "{\"node\":2,\"hitRadius\":0.03,\"stiffness\":1.5,\"gravityPower\":0.2,\"gravityDir\":[0,-1,0],\"dragForce\":0.4},"
             "{\"node\":3,\"hitRadius\":0.02,\"stiffness\":1.0,\"gravityPower\":0.2,\"gravityDir\":[0,-1,0],\"dragForce\":0.4},"
             "{\"node\":4}],\"colliderGroups\":[0]}]}");
    const char* path = "tlender_test_vrm1.gltf";
    CHECK(gb_write_gltf(&b, path, body), "VRM 1.0: gravado");
    static Scene s;
    IoReport rep;
    char err[256] = "";
    bool ok = gt_import(&s, path, NULL, &rep, err, sizeof err);
    CHECK(ok, "VRM 1.0: importado (%s)", err);
    int obj;
    const Armature* a = ok ? vrm_armature(&s, &obj) : NULL;
    int h0 = a ? armature_find_bone(a, "Hair.0") : -1, h1 = a ? armature_find_bone(a, "Hair.1") : -1;
    int h2 = a ? armature_find_bone(a, "Hair.2") : -1, head = a ? armature_find_bone(a, "Head") : -1;
    int hips = a ? armature_find_bone(a, "Hips") : -1;
    CHECK(a && h0 >= 0 && h1 >= 0 && h2 >= 0 && head >= 0 && hips >= 0, "os ossos do arquivo");
    if (!a || h0 < 0 || h1 < 0 || h2 < 0 || head < 0 || hips < 0) {
        scene_clear(&s);
        tl_remove_file(path);
        return;
    }
    const BoneDynamics* d0 = &a->bones[h0].dyn;
    const BoneDynamics* d1 = &a->bones[h1].dyn;
    CHECK(d0->enabled && d1->enabled && !a->bones[h2].dyn.enabled && !a->bones[hips].dyn.enabled,
          "Hair.0 e Hair.1 simulam; Hair.2 (a última junta) é só a ponta");
    float l0 = vrm_bone_len(&s, obj, a, h0);
    float want_k = 60.0f * 1.5f / (24.0f * 24.0f * l0), want_d = 1.0f - powf(0.6f, 2.5f), want_g = 60.0f * 0.2f / 9.81f;
    CHECK(fabsf(d0->stiffness - fminf(want_k, 1)) < 1e-4f && fabsf(d0->damping - want_d) < 1e-4f && fabsf(d0->gravity - want_g) < 1e-4f,
          "Hair.0: rigidez %.3f (%.3f), amortecimento %.3f (%.3f), gravidade %.3f (%.3f)", d0->stiffness, want_k, d0->damping,
          want_d, d0->gravity, want_g);
    CHECK(fabsf(d0->radius - 0.03f) < 1e-5f && fabsf(d1->radius - 0.02f) < 1e-5f && d0->collide_bones && !d0->collide_mesh,
          "raios 0,03 e 0,02, colidem com os colisores e não com malhas");
    CHECK(d0->mode == BSIM_CHAIN && d0->inertia == 1.0f && d1->stiffness < d0->stiffness, "cadeia, inércia no mundo, a 2ª junta mais solta");
    // the colliders: the head's sphere 0.1 m above it (a helper bone), the hips' capsule 0.4 m up (a helper too: not its
    // own capsule)
    int hc = armature_find_bone(a, "Head_collider"), pc = armature_find_bone(a, "Hips_collider");
    CHECK(hc >= 0 && pc >= 0, "ossos colisores Head_collider e Hips_collider");
    if (hc >= 0 && pc >= 0) {
        const Bone* hb = &a->bones[hc];
        const Bone* pb = &a->bones[pc];
        vec3 hw = vrm_world(&s, obj, hb->head), want = v3_add(vrm_world(&s, obj, a->bones[head].head), v3(0, 0, 0.1f));
        CHECK(hb->parent == head && hb->dyn.collider && !hb->dyn.enabled && !hb->deform && fabsf(hb->dyn.radius - 0.12f) < 1e-5f &&
                  v3_len(v3_sub(hw, want)) < 1e-4f && vrm_bone_len(&s, obj, a, hc) < 0.01f,
              "a esfera: filho de Head, 0,1 m acima, raio 0,12, curto (%.4f m fora)", v3_len(v3_sub(hw, want)));
        vec3 ph = vrm_world(&s, obj, pb->head), pt = vrm_world(&s, obj, pb->tail);
        CHECK(pb->parent == hips && pb->dyn.collider && fabsf(pb->dyn.radius - 0.1f) < 1e-5f && v3_len(v3_sub(ph, v3(0, 0, 1))) < 1e-4f &&
                  v3_len(v3_sub(pt, v3(0, 0, 1.4f))) < 1e-4f,
              "a cápsula: de 1 m a 1,4 m sobre Hips, raio 0,1");
    }
    CHECK(strstr(rep.warnings, "spring bones do VRM") != NULL, "relatado: %s", rep.warnings);
    // it plays: the armature moves 1 m along X in 10 frames, the hair lags and stays finite, its tail out of the head
    int ao = obj;
    s.objects[ao].loc = v3(0, 0, 0);
    anim_key_object(&s, ao, 1.0f, KEY_LOC, 0, 0);
    s.objects[ao].loc = v3(1, 0, 0);
    anim_key_object(&s, ao, 10.0f, KEY_LOC, 0, 0);
    s.frame_start = 1, s.frame_end = 40;
    rig_touch(&s);
    float lag = 0;
    bool finite = true;
    for (int f = 1; f <= 40; f++) {
        rp3_eval(&s, f);
        a = object_armature_c(&s, &s.objects[ao]);
        vec3 tip = rp3_tail_world(&s, ao, h1), still = vrm_world(&s, ao, a->bones[h1].tail);
        lag = fmaxf(lag, v3_len(v3_sub(tip, still)));
        finite = finite && rp3_finite_pose(a);
    }
    CHECK(rigphys_armature_active(&s, ao) && finite && lag > 0.01f, "toca: o cabelo atrasa (%.3f m) e fica finito", lag);
    scene_clear(&s);
    tl_remove_file(path);
}

static void test_vrm_import_v0(void) {
    printf("vrm: secondaryAnimation (VRM 0.x, .vrm)\n");
    GtBuild b;
    memset(&b, 0, sizeof b);
    char body[8192];
    vrm_body(&b, body, sizeof body,
             "\"VRM\":{\"specVersion\":\"0.0\",\"secondaryAnimation\":{"
             "\"boneGroups\":[{\"comment\":\"Hair\",\"stiffiness\":1.5,\"gravityPower\":0.2,\"gravityDir\":{\"x\":0,\"y\":-1,\"z\":0},"
             "\"dragForce\":0.4,\"center\":-1,\"hitRadius\":0.03,\"bones\":[2],\"colliderGroups\":[0]}],"
             "\"colliderGroups\":[{\"node\":5,\"colliders\":[{\"offset\":{\"x\":0,\"y\":0.1,\"z\":0.05},\"radius\":0.12}]}]}}");
    const char* path = "tlender_test_vrm0.vrm";
    CHECK(vrm_write_glb(&b, path, body), "VRM 0.x: gravado");
    CHECK(io_format_for_path(path) == &g_io_gltf, "um .vrm abre pelo glTF");
    static Scene s;
    IoReport rep;
    char err[256] = "";
    bool ok = gt_import(&s, path, NULL, &rep, err, sizeof err);
    CHECK(ok, "VRM 0.x: importado (%s)", err);
    int obj;
    const Armature* a = ok ? vrm_armature(&s, &obj) : NULL;
    int h0 = a ? armature_find_bone(a, "Hair.0") : -1, h2 = a ? armature_find_bone(a, "Hair.2") : -1;
    int head = a ? armature_find_bone(a, "Head") : -1, hc = a ? armature_find_bone(a, "Head_collider") : -1;
    CHECK(a && h0 >= 0 && h2 >= 0 && a->bones[h0].dyn.enabled && a->bones[h2].dyn.enabled && !a->bones[head].dyn.enabled,
          "a árvore de Hair.0 inteira simula (a folha também, como no UniVRM 0.x)");
    if (a && h0 >= 0) {
        float want_d = 1.0f - powf(0.6f, 2.5f);
        CHECK(fabsf(a->bones[h0].dyn.damping - want_d) < 1e-4f && fabsf(a->bones[h0].dyn.radius - 0.03f) < 1e-5f &&
                  a->bones[h0].dyn.collide_bones,
              "os ajustes do grupo (stiffiness, dragForce, hitRadius)");
    }
    if (a && hc >= 0 && head >= 0) {
        // Unity's offset with Z reversed: glTF (0, 0.1, -0.05) -> Tlender (0, 0.05, 0.1)
        vec3 hw = vrm_world(&s, obj, a->bones[hc].head), want = v3_add(vrm_world(&s, obj, a->bones[head].head), v3(0, 0.05f, 0.1f));
        CHECK(a->bones[hc].dyn.collider && v3_len(v3_sub(hw, want)) < 1e-4f, "a esfera do grupo de colisores no lugar (%.4f m fora)",
              v3_len(v3_sub(hw, want)));
    } else {
        CHECK(false, "o osso colisor Head_collider");
    }
    scene_clear(&s);
    tl_remove_file(path);
}

// The bone simulation scene of the bonesim tests with a collider bone: exported, read as JSON and imported back.
static void test_vrm_export(void) {
    printf("vrm: exportar a simulação como VRMC_springBone e ler de volta\n");
    static Scene s, r;
    scene_init_empty(&s);
    int arm = bsim_scene(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int wall = armature_add_bone(a, "Wall", v3(0.0f, -0.3f, 0.8f), v3(0.0f, -0.3f, 1.0f));
    armature_set_bone_parent(a, wall, 0, false);
    a->bones[wall].deform = false;
    a->revision++;
    armature_update(a);
    bonesim_set_kind(&a->bones[wall], BSK_COLLIDER);
    a->bones[wall].dyn.radius = 0.04f;
    int nb = a->bone_count;
    const char* path = "tlender_test_vrm_export.glb";
    IoExportOptions opt;
    io_format_defaults(&g_io_gltf, NULL, &opt);
    opt.animation = false;
    IoReport rep;
    char err[256] = "";
    bool ok = gltf_export_file(&s, path, &opt, &rep, err, sizeof err);
    CHECK(ok, "exportado (%s)", err);
    static GltfDoc doc;
    ok = ok && gltf_doc_load(&doc, path, err, sizeof err);
    if (ok) {
        const JsonValue* sb = json_get(json_get(doc.root, "extensions"), "VRMC_springBone");
        const JsonValue* springs = json_get(sb, "springs");
        bool used = false;
        for (size_t i = 0; i < json_len(json_get(doc.root, "extensionsUsed")); i++)
            used |= strcmp(json_str(json_at(json_get(doc.root, "extensionsUsed"), i), ""), "VRMC_springBone") == 0;
        CHECK(sb && used && json_len(springs) == 3 && json_len(json_get(sb, "colliders")) == 1, "3 molas (Belly, Tail, Ring), 1 colisor (Wall)");
        size_t tail_joints = 0;
        for (size_t i = 0; i < json_len(springs); i++)
            if (strcmp(json_get_str(json_at(springs, i), "name", ""), "Tail.0") == 0) tail_joints = json_len(json_get(json_at(springs, i), "joints"));
        CHECK(tail_joints == 4, "a cadeia Tail: 3 ossos + a ponta (%d juntas)", (int)tail_joints);
        gltf_doc_free(&doc);
    }
    CHECK(strstr(rep.warnings, "jiggle"), "a mola de Belly relatada como cadeia");
    ok = ok && gt_import(&r, path, NULL, &rep, err, sizeof err);
    CHECK(ok, "lido de volta (%s)", err);
    int ro;
    const Armature* b = ok ? vrm_armature(&r, &ro) : NULL;
    CHECK(b && b->bone_count == nb + 3, "os ossos e as 3 pontas (%d de %d)", b ? b->bone_count : 0, nb + 3);
    bool same = b != NULL;
    float worst = 0;
    static const char* const names[] = { "Belly", "Tail.0", "Tail.1", "Tail.2", "Ring" };
    for (int i = 0; b && i < 5; i++) {
        const BoneDynamics* x = &a->bones[armature_find_bone(a, names[i])].dyn;
        int k = armature_find_bone(b, names[i]);
        const BoneDynamics* y = k >= 0 ? &b->bones[k].dyn : NULL;
        if (!y || !y->enabled) {
            same = false;
            continue;
        }
        float keep_x = (1 - x->damping) * (1 - x->drag), keep_y = (1 - y->damping) * (1 - y->drag);
        worst = fmaxf(worst, fabsf(x->stiffness - y->stiffness));
        worst = fmaxf(worst, fabsf(x->gravity - y->gravity));
        worst = fmaxf(worst, fabsf(keep_x - keep_y));
        worst = fmaxf(worst, fabsf(x->radius - y->radius));
    }
    CHECK(same && worst < 1e-3f, "os ossos simulam de novo com os mesmos ajustes (pior %.2e)", worst);
    int rw = b ? armature_find_bone(b, "Wall") : -1;
    CHECK(rw >= 0 && b->bones[rw].dyn.collider && fabsf(b->bones[rw].dyn.radius - 0.04f) < 1e-5f &&
              fabsf(vrm_bone_len(&r, ro, b, rw) - 0.2f) < 1e-3f,
          "Wall volta colisor, o próprio osso (sem osso extra), 0,2 m");
    int te = b ? armature_find_bone(b, "Tail.2_end") : -1;
    CHECK(te >= 0 && !b->bones[te].dyn.enabled, "a ponta Tail.2_end não simula");
    scene_clear(&r);
    scene_clear(&s);
    tl_remove_file(path);
}

static void test_vrm_all(void) {
    test_vrm_conversion();
    test_vrm_import_v1();
    test_vrm_import_v0();
    test_vrm_export();
}
