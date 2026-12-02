// perf-scene <file.tlend> [objects] (pedido de 21/11/2026: otimização da animação, dos modificadores, do play e da
// viewport): a scene with many separate meshes and a character whose meshes have long modifier stacks over an
// armature, to measure in the app (TLENDER_FRAME_LOG, TLENDER_AUTOPLAY) and with bench-cena / eval-file.
// - `objects` separate primitives (own meshes, 1 in 3 animated in location and rotation, 1 in 8 with a static Bevel,
//   1 in 8 with a static Subdivision), on a grid around the character;
// - the bench rig (300 bones, IK, drivers, B-Bones) with every bone animated (rotation keys every 6 frames);
// - "Corpo": a 64 x 240 tube with Mirror -> Armature -> Delta Mush -> Subdivision 1 -> Solidify -> Displace;
// - "Roupa": a 48 x 120 tube with Armature -> Solidify -> Subdivision 1 -> Weighted Normal (smooth);
// - 24 props parented to bones.
// Included by test_core.c after test_rigperf.c (rp_weight_mesh, bench_rig_build, add_tube, add_chain).
#include "mod_mesh.h"
#include "modifier_eval.h"
#include "renderer_internal.h"
#include "scene_eval.h"

static int ps_skinned_tube(Scene* s, int arm, int around, int rings, float widen, const char* name) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int mo = add_tube(s, around, rings, 4.4f, v3(0, 0, 0.5f));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v].x *= widen, m->co[v].y *= widen;
    mesh_set_smooth(m, true);
    mesh_rebuild(m);
    armature_update(a);
    rp_weight_mesh(m, a, v3(0, 0, 0.5f), 4);
    Object* o = &s->objects[mo];
    o->parent = arm;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
    scene_rename_object(s, mo, name);
    return mo;
}

static int make_perf_scene(const char* path, int nobj) {
    static Scene s;
    scene_init_empty(&s);
    int arm = bench_rig_build(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bo = &a->bones[b];
        bo->deform = !rp_is_control(bo->name);
        if (strncmp(bo->name, "limb", 4) == 0 && !strchr(bo->name, '_')) bo->bbone_segments = 6;
    }
    a->revision++;
    scene_rename_object(&s, arm, "Rig");
    // every bone animated: a small swing around X and Z, out of phase
    int act = scene_add_action(&s, "Anim");
    for (int b = 0; b < a->bone_count; b++) {
        FCurve* cx = action_ensure_curve(&s.actions[act], a->bones[b].name, CH_ROT_X, NULL);
        FCurve* cz = action_ensure_curve(&s.actions[act], a->bones[b].name, CH_ROT_Z, NULL);
        FCurve* cw = action_ensure_curve(&s.actions[act], a->bones[b].name, CH_ROT_W, NULL);
        for (int f = 1; f <= 121; f += 6) {
            float x = 0.12f * sinf(0.2f * (float)f + 0.37f * (float)b), z = 0.08f * cosf(0.15f * (float)f + 0.21f * (float)b);
            fcurve_insert(cx, (float)f, x);
            fcurve_insert(cz, (float)f, z);
            fcurve_insert(cw, (float)f, sqrtf(fmaxf(0.0f, 1.0f - x * x - z * z)));
        }
    }
    s.objects[arm].layer_action[0] = act;

    int body = ps_skinned_tube(&s, arm, 64, 240, 3.2f, "Corpo");
    // TLENDER_PS_STACK: the body's stack, one letter per stage (M Mirror, A Armature, D Delta Mush, S Subdivision,
    // L Solidify, P Displace, T Triangulate, N Nonlinear, B Bevel); default "MADSLP"
    const char* stack = getenv("TLENDER_PS_STACK") ? getenv("TLENDER_PS_STACK") : "MADSLP";
    int md;
    for (const char* c = stack; *c; c++) {
        switch (*c) {
        case 'M': md = mods_add(&s, body, MOD_MIRROR); s.mods.items[md].mirror.merge = true; break;
        case 'A': mods_add(&s, body, MOD_ARMATURE); s.objects[body].deform_armature = arm; break;
        case 'D': mods_add(&s, body, MOD_DELTA_MUSH); break;
        case 'S': md = mods_add(&s, body, MOD_SUBSURF); s.mods.items[md].subsurf.levels = 1; break;
        case 'L': md = mods_add(&s, body, MOD_SOLIDIFY); s.mods.items[md].solidify.thickness = 0.02f; break;
        case 'P': md = mods_add(&s, body, MOD_DISPLACE); s.mods.items[md].displace.strength = 0.01f; break;
        case 'T': mods_add(&s, body, MOD_TRIANGULATE); break;
        case 'N': mods_add(&s, body, MOD_NONLINEAR); break;
        case 'B': md = mods_add(&s, body, MOD_BEVEL); s.mods.items[md].bevel.width = 0.01f; break;
        default: break;
        }
    }

    int cloth = ps_skinned_tube(&s, arm, 48, 120, 3.4f, "Roupa");
    mods_add(&s, cloth, MOD_ARMATURE);
    s.objects[cloth].deform_armature = arm;
    md = mods_add(&s, cloth, MOD_SOLIDIFY);
    s.mods.items[md].solidify.thickness = 0.03f;
    md = mods_add(&s, cloth, MOD_SUBSURF);
    s.mods.items[md].subsurf.levels = 1;
    mods_touch(&s);

    // props on bones (belt, buttons, armor plates)
    int props = 0;
    for (int b = 0; b < a->bone_count && props < 24; b++) {
        if (!a->bones[b].deform || b % 5) continue;
        vec3 at = a->bones[b].head;
        int o = scene_add_primitive(&s, props % 2 ? PRIM_CUBE : PRIM_ICO_SPHERE, at);
        s.objects[o].scale = v3(0.15f, 0.15f, 0.15f);
        char nm[64];
        snprintf(nm, sizeof nm, "Peca.%03d", props);
        scene_rename_object(&s, o, nm);
        scene_update_world(&s);
        scene_set_parent(&s, o, arm, PARENT_BONE, a->bones[b].name, PARENT_SET_OBJECT);
        props++;
    }

    // the separate meshes around
    static const PrimitiveType prims[] = { PRIM_CUBE, PRIM_UV_SPHERE, PRIM_ICO_SPHERE, PRIM_CYLINDER, PRIM_CONE, PRIM_TORUS };
    int side = (int)ceilf(sqrtf((float)nobj));
    for (int i = 0; i < nobj; i++) {
        int gx = i % side - side / 2, gy = i / side - side / 2;
        if (abs(gx) < 3 && abs(gy) < 3) gx += gx >= 0 ? 6 : -6; // leave the character free
        vec3 at = v3(2.5f * (float)gx, 2.5f * (float)gy, 0.5f);
        int o = scene_add_primitive(&s, prims[i % 6], at);
        if (o < 0) break;
        s.objects[o].scale = v3(0.6f, 0.6f, 0.6f);
        s.objects[o].color[0] = 0.3f + 0.7f * (float)((i * 37) % 11) / 10.0f;
        s.objects[o].color[1] = 0.3f + 0.7f * (float)((i * 53) % 13) / 12.0f;
        s.objects[o].color[2] = 0.3f + 0.7f * (float)((i * 71) % 7) / 6.0f;
        char nm[64];
        snprintf(nm, sizeof nm, "Objeto.%04d", i);
        scene_rename_object(&s, o, nm);
        if (i % 8 == 3) {
            int b = mods_add(&s, o, MOD_BEVEL);
            if (b >= 0) s.mods.items[b].bevel.width = 0.05f;
        } else if (i % 8 == 6) {
            int b = mods_add(&s, o, MOD_SUBSURF);
            if (b >= 0) s.mods.items[b].subsurf.levels = 1;
        }
        if (i % 3 == 0) {
            Action* oa = anim_object_action(&s, o, 0, true);
            if (!oa) continue;
            FCurve* lz = action_ensure_curve(oa, "", CH_LOC_Z, NULL);
            FCurve* rz = action_ensure_curve(oa, "", CH_ROT_Z, NULL);
            for (int f = 1; f <= 121; f += 20) {
                fcurve_insert(lz, (float)f, 0.5f + 0.5f * sinf(0.1f * (float)(f + i)));
                fcurve_insert(rz, (float)f, 0.05f * (float)f);
            }
        }
    }
    mods_touch(&s);
    s.frame_start = 1;
    s.frame_end = 120;
    scene_select_only(&s, arm);
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 2.5f);
    v.dist = 30.0f;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s: %d objetos, %d modificadores\n" : "falhou: %s\n", ok ? path : err, s.object_count, s.mods.count);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// --- tlender_tests perf: the fast paths of the 21/11 optimization give the full evaluation's results -------------

static float ps_max_diff(const Mesh* a, const Mesh* b) {
    if (!a || !b || a->vert_count != b->vert_count) return 1e30f;
    float d = 0.0f;
    for (uint32_t v = 0; v < a->vert_count; v++) d = fmaxf(d, v3_len(v3_sub(a->co[v], b->co[v])));
    return d;
}

static uint32_t ps_fast_hits(void) {
    uint32_t hits, builds, fails;
    mods_stencil_stats(&hits, &builds, &fails);
    return mods_deform_fast_hits() + mods_solidify_fast_hits() + hits;
}

// A 4-bone chain with every bone swinging (keys) and a 32 x 80 tube skinned to it with the stack `stack` (the letters
// of TLENDER_PS_STACK). Returns the mesh object.
static int ps_small_rig(Scene* s, const char* stack) {
    int arm = add_chain(s, 4, 4.0f, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    int act = scene_add_action(s, "Swing");
    for (int b = 0; b < a->bone_count; b++) {
        FCurve* cx = action_ensure_curve(&s->actions[act], a->bones[b].name, CH_ROT_X, NULL);
        FCurve* cw = action_ensure_curve(&s->actions[act], a->bones[b].name, CH_ROT_W, NULL);
        for (int f = 1; f <= 25; f += 4) {
            float x = 0.25f * sinf(0.5f * (float)f + (float)b);
            fcurve_insert(cx, (float)f, x);
            fcurve_insert(cw, (float)f, sqrtf(1.0f - x * x));
        }
    }
    s->objects[arm].layer_action[0] = act;
    int mo = add_tube(s, 32, 80, 4.0f, v3(0, 0, 0));
    Mesh* m = &s->meshes[s->objects[mo].mesh];
    mesh_set_smooth(m, true);
    mesh_rebuild(m);
    armature_update(a);
    rp_weight_mesh(m, a, v3(0, 0, 0), 4);
    s->objects[mo].parent = arm;
    s->objects[mo].parent_type = PARENT_OBJECT;
    s->objects[mo].parent_inv = mat4_identity();
    for (const char* c = stack; *c; c++) {
        int md = -1;
        switch (*c) {
        case 'M': md = mods_add(s, mo, MOD_MIRROR); s->mods.items[md].mirror.merge = true; break;
        case 'A': mods_add(s, mo, MOD_ARMATURE); s->objects[mo].deform_armature = arm; break;
        case 'D': mods_add(s, mo, MOD_DELTA_MUSH); break;
        case 'S': md = mods_add(s, mo, MOD_SUBSURF); s->mods.items[md].subsurf.levels = 1; break;
        case 'L': md = mods_add(s, mo, MOD_SOLIDIFY); s->mods.items[md].solidify.thickness = 0.05f; break;
        case 'P':
            md = mods_add(s, mo, MOD_DISPLACE);
            s->mods.items[md].displace.strength = 0.05f;
            s->mods.items[md].displace.direction = DISP_NORMAL;
            break;
        case 'N': md = mods_add(s, mo, MOD_NONLINEAR); s->mods.items[md].nonlinear.curvature = 0.6f; break;
        case 'B': md = mods_add(s, mo, MOD_BEVEL); s->mods.items[md].bevel.width = 0.01f; break;
        default: break;
        }
    }
    mods_touch(s);
    rig_touch(s);
    return mo;
}

static void ps_play(Scene* s, int f) {
    anim_evaluate_scene(s, (float)f);
    s->frame_current = f;
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void test_perf_stacks(void) {
    static const char* stacks[] = { "ASLP", "APS", "ADL", "ADSL", "ANSL", "MASLP", "SAP", "ASB", "AP" };
    for (int k = 0; k < (int)(sizeof stacks / sizeof *stacks); k++) {
        static Scene s;
        scene_init_empty(&s);
        int mo = ps_small_rig(&s, stacks[k]);
        uint32_t fast0 = ps_fast_hits();
        float worst = 0.0f;
        for (int f = 1; f <= 20; f++) {
            ps_play(&s, f);
            if (f < 4) continue; // the templates and stencils settle
            Mesh* fresh = mods_eval_export(&s, mo, true, false);
            worst = fmaxf(worst, ps_max_diff(object_eval_mesh(&s, &s.objects[mo]), fresh));
            if (fresh) mods_mesh_delete(fresh);
        }
        uint32_t fast = ps_fast_hits() - fast0;
        printf("  pilha %-6s maior distância %.2e, %u etapas pelos caminhos só de posições\n", stacks[k], worst, fast);
        CHECK(worst < 2e-5f, "pilha %s: os caminhos rápidos dão a pilha do zero em 17 quadros (maior distância %.2e)", stacks[k], worst);
        CHECK(fast > 0, "pilha %s: os caminhos só de posições foram usados (%u etapas)", stacks[k], fast);
        scene_clear(&s);
    }
}

// mod_vertex_normals on the pool (large meshes) gives the serial loop's bits, and only reads a shell copy's lists
static void test_perf_vertex_normals(void) {
    static Scene s;
    scene_init_empty(&s);
    int mo = add_tube(&s, 96, 400, 4.0f, v3(0, 0, 0)); // 38 k vertices
    Mesh* m = &s.meshes[s.objects[mo].mesh];
    for (uint32_t v = 0; v < m->vert_count; v++) // a wobbly surface
        m->co[v] = v3_add(m->co[v], v3(0.05f * sinf((float)v * 0.37f), 0.04f * cosf((float)v * 0.21f), 0.03f * sinf((float)v * 0.11f)));
    mesh_update_positions(m);
    vec3* ref = calloc(m->vert_count, sizeof *ref);
    for (uint32_t f = 0; ref && f < m->face_count; f++) { // the serial loop of mod_vertex_normals
        uint32_t st = m->face_start[f], k = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[st + i], vp = m->loops[st + (i + k - 1) % k], vn = m->loops[st + (i + 1) % k];
            vec3 a = v3_sub(m->co[vp], m->co[v]), c = v3_sub(m->co[vn], m->co[v]);
            float la = v3_len(a), lc = v3_len(c);
            if (la < 1e-20f || lc < 1e-20f) continue;
            float ang = mesh_acos_approx(clampf(v3_dot(a, c) / (la * lc), -1.0f, 1.0f));
            ref[v] = v3_add(ref[v], v3_scale(fn, ang));
        }
    }
    for (uint32_t v = 0; ref && v < m->vert_count; v++) {
        float l = v3_len(ref[v]);
        ref[v] = l > 1e-20f ? v3_scale(ref[v], 1.0f / l) : v3_norm(m->co[v]);
        if (l <= 1e-20f && v3_len(m->co[v]) < 1e-20f) ref[v] = v3(0, 0, 1);
    }
    vec3* built = mod_vertex_normals(m); // no lists cached: built for the call
    CHECK(ref && built && memcmp(ref, built, sizeof *ref * m->vert_count) == 0, "normais em paralelo = em série, bit a bit (%u vértices)",
          m->vert_count);
    CHECK(mesh_adjacency_peek(m) == NULL, "sem lista em cache: nenhuma ficou guardada na malha");
    (void)mesh_adjacency(m);
    Mesh shell = *m; // a stage's shell copy shares the lists
    vec3* cached = mod_vertex_normals(&shell);
    CHECK(ref && cached && memcmp(ref, cached, sizeof *ref * m->vert_count) == 0, "com a lista em cache: os mesmos bits");
    CHECK(shell.adj == m->adj, "a casca não montou nem soltou a lista da malha");
    free(ref);
    free(built);
    free(cached);
    scene_clear(&s);
}

// The stack by object (scene_eval_mods_index) answers as the scans, and stops answering once the stack changes
static int ps_scan_of(const Scene* s, int object, int* out) {
    int n = 0;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].object == object) out[n++] = i;
    return n;
}

static void test_perf_mods_index(void) {
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 40; i++) scene_add_primitive(&s, i % 2 ? PRIM_CUBE : PRIM_UV_SPHERE, v3((float)i, 0, 0));
    static const int types[] = { MOD_BEVEL, MOD_SUBSURF, MOD_MIRROR, MOD_SOLIDIFY, MOD_TRIANGULATE, MOD_DISPLACE };
    unsigned seed = 7u;
    for (int k = 0; k < 120; k++) {
        seed = seed * 1103515245u + 12345u;
        mods_add(&s, (int)((seed >> 8) % 40), types[(seed >> 16) % 6]);
    }
    for (int k = 0; k < 20; k++) { // some moved and removed
        seed = seed * 1103515245u + 12345u;
        int idx = (int)((seed >> 8) % (unsigned)s.mods.count);
        if (k % 3 == 0) mods_remove(&s, idx);
        else mods_move(&s, idx, k % 2 ? 1 : -1);
    }
    scene_eval_mods_index(&s);
    int n0;
    CHECK(scene_eval_mods_of(&s, 3, &n0) != NULL, "índice da pilha montado");
    bool same = true;
    for (int o = 0; o < s.object_count; o++) {
        int a[TL_MOD_MAX_PER_OBJECT], b[TL_MOD_MAX_PER_OBJECT];
        int na = mods_of_object(&s, o, a, TL_MOD_MAX_PER_OBJECT), nb = ps_scan_of(&s, o, b);
        same = same && na == nb && memcmp(a, b, sizeof *a * (size_t)na) == 0 && mods_count_of(&s, o) == nb;
        for (int t = 0; t < 6; t++) {
            int want = -1;
            for (int q = 0; q < nb && want < 0; q++)
                if (s.mods.items[b[q]].type == types[t]) want = b[q];
            same = same && mods_find(&s, o, types[t]) == want;
        }
    }
    CHECK(same, "pelo índice: mods_of_object, mods_count_of e mods_find iguais à varredura (%d objetos, %d modificadores)",
          s.object_count, s.mods.count);
    mods_add(&s, 5, MOD_BEVEL); // the stack changed: the index stops answering, the scan does
    CHECK(scene_eval_mods_of(&s, 5, &n0) == NULL, "a pilha mudou: o índice não responde mais");
    int b[TL_MOD_MAX_PER_OBJECT];
    CHECK(mods_count_of(&s, 5) == ps_scan_of(&s, 5, b), "e a contagem vem da varredura");
    // a stack copied back (undo) with the same count and revision is another array: not the indexed one
    scene_eval_mods_index(&s);
    ModStack copy;
    modstack_copy(&copy, &s.mods);
    ModStack keep = s.mods;
    s.mods = copy;
    CHECK(scene_eval_mods_of(&s, 5, &n0) == NULL, "pilha copiada de volta (desfazer): o índice não vale para ela");
    s.mods = keep;
    modstack_free(&copy);
    scene_clear(&s);
}

// The Scene Collection's objects (objects in no collection) and the frustum culling's box test
static void test_perf_colls_and_culling(void) {
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 30; i++) scene_add_primitive(&s, PRIM_CUBE, v3((float)i, 0, 0));
    scene_colls_ensure(&s);
    int c = scene_coll_new(&s, 0, "Grupo");
    for (int i = 0; i < 30; i += 3) scene_coll_link(&s, c, i);
    int out[64], n = scene_coll_objects(&s, 0, false, out, 64), want = 0;
    for (int i = 0; i < s.object_count; i++) { // its own links, then the objects in no collection
        bool in0 = false, any = false;
        for (int l = 0; l < s.colls.link_count; l++) {
            any = any || s.colls.links[l].object == i;
            in0 = in0 || (s.colls.links[l].object == i && s.colls.links[l].collection == 0);
        }
        want += in0 || !any;
    }
    CHECK(n == want, "Scene Collection: %d objetos (esperados %d)", n, want);
    scene_clear(&s);

    mat4 look = mat4_look_at(v3(0, -10, 0), v3(0, 0, 0), v3(0, 0, 1));
    mat4 vp = mat4_mul(mat4_perspective(0.8f, 1.5f, 0.1f, 100.0f), look);
    CHECK(!mat4_box_outside_clip(vp, v3(-1, -1, -1), v3(1, 1, 1)), "caixa no centro da vista: desenhada");
    CHECK(mat4_box_outside_clip(vp, v3(40, -1, -1), v3(42, 1, 1)), "caixa bem à direita: pulada");
    CHECK(mat4_box_outside_clip(vp, v3(-1, -1, 30), v3(1, 1, 32)), "caixa bem acima: pulada");
    CHECK(mat4_box_outside_clip(vp, v3(-30, -20, -1), v3(-28, -18, 1)), "caixa atrás e ao lado: pulada");
    CHECK(!mat4_box_outside_clip(vp, v3(-2, -12, -2), v3(2, -8, 2)), "caixa em volta do olho: desenhada");
    CHECK(!mat4_box_outside_clip(vp, v3(-50, 5, -1), v3(50, 6, 1)), "caixa larga atravessando a vista: desenhada");
    mat4 ortho = mat4_mul(mat4_ortho(-5, 5, -5, 5, 0.1f, 100.0f), look);
    CHECK(!mat4_box_outside_clip(ortho, v3(4, -1, -1), v3(6, 1, 1)), "ortográfica: caixa na borda desenhada");
    CHECK(mat4_box_outside_clip(ortho, v3(6, -1, -1), v3(8, 1, 1)), "ortográfica: caixa fora pulada");
}

static void test_perf_all(void) {
    printf("perf: caminhos rápidos da pilha, normais em paralelo, índice da pilha, coleções e recorte da vista\n");
    test_perf_stacks();
    test_perf_vertex_normals();
    test_perf_mods_index();
    test_perf_colls_and_culling();
}
