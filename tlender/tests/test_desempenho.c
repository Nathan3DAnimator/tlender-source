// Viewport performance of a user's animated scene (subchat "desempenho da viewport", 12/11/2026):
// `tlender_tests bench-cena <arquivo.tlend> [quadros]` loads the file and measures, by stage of scene_evaluate and by
// object (scene_eval.h), what playback (frame after frame), scrub (jumps back and forth, as dragging the timeline) and
// idle cost. GPU skinning is on as in the app (the CPU copy of a plain Armature deformation is left for whoever reads
// it), so the numbers are the CPU part of an interface frame.

static double bc_now_ms(void) { return tl_time_seconds() * 1000.0; }

typedef struct BcRun {
    double eval_ms, worst_ms, stage[SCENE_STAGE_COUNT];
    int frames;
} BcRun;

static void bc_frame(Scene* s, int f, BcRun* r) {
    double t0 = bc_now_ms();
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s); // what app_set_frame does
    scene_evaluate(s, -1); // what the main loop does after it
    double dt = bc_now_ms() - t0;
    r->eval_ms += dt;
    r->worst_ms = fmax(r->worst_ms, dt);
    SceneEvalStats st = scene_eval_stats(s);
    for (int k = 0; k < SCENE_STAGE_COUNT; k++) r->stage[k] += st.stage_ms[k];
    r->frames++;
}

static void bc_print(const char* label, const BcRun* r) {
    int n = r->frames ? r->frames : 1;
    printf("  %-10s %6.2f ms por quadro (pior %6.2f)  |", label, r->eval_ms / n, r->worst_ms);
    for (int k = 0; k < SCENE_STAGE_COUNT; k++)
        if (r->stage[k] / n >= 0.01) printf(" %s %.2f", scene_stage_name(k), r->stage[k] / n);
    printf("\n");
}

static int bench_cena(const char* path, int frames) {
    static Scene s;
    char err[256] = "";
    double t0 = bc_now_ms();
    if (!scene_load_file(&s, NULL, path, err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("cena: %s (aberta em %.0f ms): %d objetos, quadros %d-%d\n", path, bc_now_ms() - t0, s.object_count, s.frame_start,
           s.frame_end);
    s.gpu_skinning = !getenv("TLENDER_BENCH_CPU_SKIN"); // as in the app with a video card
    if (getenv("TLENDER_BENCH_SERIAL")) scene_eval_set_parallel(&s, SCENE_PARALLEL_OFF); // to compare with the pool
    int a = s.frame_start, b = s.frame_end;
    if (b <= a) b = a + 1;
    if (frames <= 0) frames = b - a + 1;
    anim_evaluate_scene(&s, (float)a);
    scene_update_world(&s);
    t0 = bc_now_ms();
    scene_evaluate(&s, -1);
    printf("primeira avaliação: %.1f ms\n", bc_now_ms() - t0);
    scene_eval_profile_reset(&s);
    BcRun play = { 0 }, scrub = { 0 }, idle = { 0 };
    for (int k = 0; k < frames; k++) bc_frame(&s, a + 1 + k % (b - a), &play);
    unsigned seed = 12345u;
    for (int k = 0; k < frames; k++) { // the timeline dragged: steps of 1 to 6 frames, both ways
        seed = seed * 1103515245u + 12345u;
        int step = 1 + (int)((seed >> 16) % 6);
        int f = s.frame_current + ((k / 10) % 2 ? -step : step);
        if (f < a) f = a;
        if (f > b) f = b;
        bc_frame(&s, f, &scrub);
    }
    for (int k = 0; k < 30; k++) bc_frame(&s, s.frame_current, &idle);
    printf("avaliação da cena (CPU), skinning na GPU %s:\n", s.gpu_skinning ? "ligado" : "desligado");
    bc_print("reprodução", &play);
    bc_print("scrub", &scrub);
    bc_print("parado", &idle);
    uint32_t hits, builds, fails;
    mods_stencil_stats(&hits, &builds, &fails);
    printf("subdivisão por estêncil: %u quadros, %u tabelas, %u recusadas; Solidify só nas posições: %u\n", hits, builds, fails,
           mods_solidify_fast_hits());
    SceneProfItem items[24];
    int n = scene_eval_profile_items(&s, items, 24);
    printf("objetos mais caros (ms por avaliação, suavizado):\n");
    for (int k = 0; k < n; k++) {
        const Object* o = &s.objects[items[k].object];
        const Mesh* m = o->mesh >= 0 ? &s.meshes[o->mesh] : NULL;
        printf("  %-28s %-12s %6.2f ms  %5u vezes  %6u vértices\n", o->name, items[k].kind == SCENE_NODE_DEFORM ? "deformação" : "modificadores",
               items[k].ms, items[k].runs, m ? m->vert_count : 0);
    }
    scene_clear(&s);
    return 0;
}

// --- tlender_tests desempenho: the modifier stacks of the subchat (correctness and the evaluations saved) ----------

static bool dz_same(const Mesh* a, const Mesh* b) {
    return a && b && a->vert_count == b->vert_count && a->face_count == b->face_count && a->loop_count == b->loop_count &&
           memcmp(a->co, b->co, sizeof *a->co * a->vert_count) == 0 && memcmp(a->loops, b->loops, sizeof *a->loops * a->loop_count) == 0;
}

static float dz_max_diff(const Mesh* a, const Mesh* b) {
    if (!a || !b || a->vert_count != b->vert_count) return 1e30f;
    float d = 0.0f;
    for (uint32_t v = 0; v < a->vert_count; v++) d = fmaxf(d, v3_len(v3_sub(a->co[v], b->co[v])));
    return d;
}

// The object's evaluated mesh against its stack evaluated from scratch (mods_eval_export: no cache, no templates)
static float dz_vs_fresh(Scene* s, int o, bool* exact) {
    Mesh* fresh = mods_eval_export(s, o, true, false);
    const Mesh* em = object_eval_mesh(s, &s->objects[o]);
    float d = fresh ? dz_max_diff(em, fresh) : 1e30f;
    if (exact) *exact = fresh && dz_same(em, fresh);
    if (fresh) mods_mesh_delete(fresh);
    return d;
}

static void dz_select_only(Scene* s, int o) {
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = i == o;
    s->active = o;
}

// Armature + Solidify + Subdivision on every mesh of a character (the stack of the user's scene); one mesh mirrored
// about the armature object (a mirror object: its placement is read)
static void dz_dress(Scene* s, const int* meshes, int n, bool subsurf, int mirror_object) {
    mods_sync(s); // the Armature fields become the stack's first item
    for (int k = 0; k < n; k++) {
        if (k == 2) { // a painted color (the user's meshes carry attributes): kept by the positions-only path
            Mesh* m = &s->meshes[s->objects[meshes[k]].mesh];
            float* c = mesh_attr_ensure(m, "Cor", MESH_ATTR_POINT, 4, true);
            for (uint32_t v = 0; c && v < m->vert_count; v++) c[v * 4] = (float)(v % 7) / 7.0f, c[v * 4 + 1] = 0.5f, c[v * 4 + 2] = 0.2f, c[v * 4 + 3] = 1.0f;
            mesh_attr_changed(m, "Cor");
        }
        if (k == 1) {
            int mi = mods_add(s, meshes[k], MOD_MIRROR);
            if (mi >= 0) s->mods.items[mi].mirror.object = mirror_object;
        }
        int sd = mods_add(s, meshes[k], MOD_SOLIDIFY);
        if (sd >= 0) s->mods.items[sd].solidify.thickness = 0.05f, s->mods.items[sd].solidify.even = k % 2 == 1;
        if (subsurf) {
            int ss = mods_add(s, meshes[k], MOD_SUBSURF);
            if (ss >= 0) s->mods.items[ss].subsurf.levels = 1;
        }
    }
}

static void test_desempenho_all(void) {
    printf("desempenho: pilhas de modificadores (cópias ligadas, paralelo, Solidify, pilha sem mudança)\n");
    // 1. Linked duplicates with a Mirror about an empty: each one its own result, and nothing runs again
    static Scene s;
    scene_init_empty(&s);
    int e = scene_add_empty(&s, v3(6, 0, 0));
    int a = add_tube(&s, 12, 4, 1.0f, v3(3, 0, 0));
    int md = mods_add(&s, a, MOD_MIRROR);
    if (md >= 0) s.mods.items[md].mirror.object = e;
    dz_select_only(&s, a);
    int b = scene_duplicate_selected_ex(&s, true) > 0 ? s.active : -1;
    if (b >= 0) s.objects[b].loc = v3(0, 4, 0);
    dz_select_only(&s, b);
    int c = scene_duplicate_selected_ex(&s, true) > 0 ? s.active : -1;
    if (c >= 0) s.objects[c].loc = v3(-2, -3, 1);
    scene_evaluate(&s, -1);
    bool ok = b >= 0 && c >= 0 && s.objects[a].mesh == s.objects[b].mesh && s.objects[b].mesh == s.objects[c].mesh;
    const Mesh *ra = object_eval_mesh(&s, &s.objects[a]), *rb = ok ? object_eval_mesh(&s, &s.objects[b]) : NULL,
               *rc = ok ? object_eval_mesh(&s, &s.objects[c]) : NULL;
    bool ea = false, eb = false, ec = false;
    if (ok) dz_vs_fresh(&s, a, &ea), dz_vs_fresh(&s, b, &eb), dz_vs_fresh(&s, c, &ec);
    CHECK(ok && ra != rb && rb != rc && ra != rc && ea && eb && ec, "3 cópias ligadas com Mirror por um empty: cada uma com o próprio resultado, igual à pilha avaliada do zero");
    uint32_t runs = ok ? mods_eval_count(&s, a) + mods_eval_count(&s, b) + mods_eval_count(&s, c) : 0;
    scene_evaluate(&s, -1);
    scene_evaluate(&s, -1);
    uint32_t again = ok ? mods_eval_count(&s, a) + mods_eval_count(&s, b) + mods_eval_count(&s, c) - runs : 99;
    CHECK(runs == 3 && again == 0, "avaliar de novo sem mudança não roda nenhuma das 3 pilhas (rodou %u; antes cada uma desfazia a outra)", again);
    s.objects[e].loc.x = 7.0f; // the empty moves: the three again, each its own
    scene_evaluate(&s, -1);
    if (ok) dz_vs_fresh(&s, a, &ea), dz_vs_fresh(&s, b, &eb), dz_vs_fresh(&s, c, &ec);
    CHECK(ok && ea && eb && ec && mods_eval_count(&s, a) + mods_eval_count(&s, b) + mods_eval_count(&s, c) == runs + 3,
          "o empty se move: as 3 refeitas, cada uma igual à avaliada do zero");
    // a duplicate deleted: the others keep theirs (its slot is freed and taken by the next one)
    if (ok) {
        dz_select_only(&s, b);
        scene_delete_selected(&s, NULL, 0);
        int a2 = -1, c2 = -1;
        for (int i = 0; i < s.object_count; i++)
            if (s.objects[i].type == OBJ_MESH) (a2 < 0 ? (a2 = i) : (c2 = i));
        scene_evaluate(&s, -1);
        bool e1 = false, e2 = false;
        if (a2 >= 0) dz_vs_fresh(&s, a2, &e1);
        if (c2 >= 0) dz_vs_fresh(&s, c2, &e2);
        CHECK(a2 >= 0 && c2 >= 0 && e1 && e2 && object_eval_mesh(&s, &s.objects[a2]) != object_eval_mesh(&s, &s.objects[c2]),
              "uma cópia excluída: as outras duas seguem com os próprios resultados");
    }
    // 2. A stack that changes nothing (Subdivision with 0 levels in the viewport) is not run again
    int z = add_tube(&s, 8, 2, 1.0f, v3(0, -6, 0));
    int zs = mods_add(&s, z, MOD_SUBSURF);
    if (zs >= 0) s.mods.items[zs].subsurf.levels = 0;
    scene_evaluate(&s, -1);
    uint32_t z0 = mods_eval_count(&s, z);
    scene_evaluate(&s, -1);
    scene_evaluate(&s, -1);
    CHECK(z0 >= 1 && mods_eval_count(&s, z) == z0 && object_eval_mesh(&s, &s.objects[z]) == &s.meshes[s.objects[z].mesh],
          "pilha que não muda a malha (Subdivisão 0): mostra a malha e não roda de novo (%u -> %u)", z0, mods_eval_count(&s, z));
    scene_clear(&s);

    // 3. Characters with Armature + Solidify + Subdivision: the pool equals the serial loop bit for bit, and the
    // Solidify's positions-only path equals the stage from scratch bit for bit (a stack ending in the Solidify)
    static Scene p, q;
    scene_init_empty(&p);
    scene_init_empty(&q);
    int parms[2], qarms[2], pm[2][RP_CHAR_MESHES], qm[2][RP_CHAR_MESHES];
    for (int k = 0; k < 2; k++) {
        parms[k] = rp_character(&p, 4.0f * (float)k, 24, 40, pm[k]);
        qarms[k] = rp_character(&q, 4.0f * (float)k, 24, 40, qm[k]);
        dz_dress(&p, pm[k], RP_CHAR_MESHES, k == 0, parms[k]);
        dz_dress(&q, qm[k], RP_CHAR_MESHES, k == 0, qarms[k]);
    }
    scene_eval_set_parallel(&p, SCENE_PARALLEL_OFF);
    scene_eval_set_parallel(&q, SCENE_PARALLEL_ON);
    bool same = true, pooled = true, solid_exact = true;
    uint32_t fast0 = mods_solidify_fast_hits();
    float sub_worst = 0.0f;
    int pool_n = 0;
    for (int f = 1; f <= 20; f++) {
        for (int k = 0; k < 2; k++) {
            rp_pose_character(&p, parms[k], (float)(f + 5 * k));
            rp_pose_character(&q, qarms[k], (float)(f + 5 * k));
        }
        scene_evaluate(&p, -1);
        scene_evaluate(&q, -1);
        pool_n = mods_parallel_last();
        pooled &= pool_n == 2 * RP_CHAR_MESHES || tl_pool_threads() < 2;
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < RP_CHAR_MESHES; i++) {
                same &= dz_same(object_eval_mesh(&p, &p.objects[pm[k][i]]), object_eval_mesh(&q, &q.objects[qm[k][i]]));
                if (f % 5) continue;
                bool exact = false;
                float d = dz_vs_fresh(&q, qm[k][i], &exact);
                if (k == 1) solid_exact &= exact; // ends in the Solidify
                else sub_worst = fmaxf(sub_worst, d); // the Subdivision's stencil sums in another order
            }
    }
    CHECK(same && pooled, "8 pilhas Armature + Solidify (+ Subdivisão) em 20 quadros: no pool iguais às da série, bit a bit (%d no pool)", pool_n);
    uint32_t fast = mods_solidify_fast_hits() - fast0;
    CHECK(solid_exact && fast >= 2 * 2 * RP_CHAR_MESHES * 15, "Solidify depois do Armature só nas posições (%u vezes): igual ao estágio avaliado do zero, bit a bit", fast);
    CHECK(sub_worst < 1e-5f, "com a Subdivisão depois: igual à avaliada do zero (diferença %.2g)", sub_worst);
    scene_clear(&p);
    scene_clear(&q);
}

// --- The textures decoded together (image_cache_prefetch): the same texels as one by one ----------------------------

typedef struct DzImg {
    int w, h;
    bool alpha;
    uint32_t* texels;
} DzImg;

static void dz_img_take(const TlImage* im, DzImg* out) {
    memset(out, 0, sizeof *out);
    if (!im || !im->texels) return;
    out->w = im->width, out->h = im->height, out->alpha = im->has_alpha;
    out->texels = malloc(sizeof(uint32_t) * (size_t)im->width * im->height);
    if (out->texels) memcpy(out->texels, im->texels, sizeof(uint32_t) * (size_t)im->width * im->height);
}

static bool dz_img_same(const TlImage* im, const DzImg* a) {
    return im && im->texels && a->texels && im->width == a->w && im->height == a->h && im->has_alpha == a->alpha &&
           memcmp(im->texels, a->texels, sizeof(uint32_t) * (size_t)a->w * a->h) == 0;
}

static void test_desempenho_images(void) {
    printf("desempenho: texturas decodificadas juntas (PNG, JPEG, com alfa, UDIM) iguais às de uma em uma\n");
    enum { NP = 6, NJ = 3, NT = 2 };
    char keys[NP + NJ + 1][64], tiles[NT][64];
    const int W = 173, H = 91;
    uint8_t* px = malloc((size_t)W * H * 4);
    bool wrote = px != NULL;
    for (int f = 0; wrote && f < NP + NJ + NT; f++) {
        for (int i = 0; i < W * H; i++) { // a different gradient and noise per file; alpha in the odd PNGs
            uint32_t r = (uint32_t)(i * 2654435761u + (uint32_t)f * 40503u);
            px[i * 4 + 0] = (uint8_t)(i % W * 255 / W);
            px[i * 4 + 1] = (uint8_t)(i / W * 255 / H);
            px[i * 4 + 2] = (uint8_t)(r >> 24);
            px[i * 4 + 3] = f < NP && f % 2 ? (uint8_t)(r >> 16) : 255;
        }
        if (f < NP) {
            snprintf(keys[f], sizeof keys[f], "tlender_test_prefetch_%d.png", f);
            wrote = png_write_rgba(keys[f], px, W, H);
        } else if (f < NP + NJ) {
            snprintf(keys[f], sizeof keys[f], "tlender_test_prefetch_%d.jpg", f);
            uint8_t* rgb = malloc((size_t)W * H * 3);
            for (int i = 0; rgb && i < W * H; i++) memcpy(rgb + i * 3, px + i * 4, 3);
            size_t len = 0;
            uint8_t* jpg = rgb ? jpeg_encode(rgb, W, H, 3, 90, &len) : NULL;
            FILE* fp = jpg ? fopen(keys[f], "wb") : NULL;
            wrote = fp && fwrite(jpg, 1, len, fp) == len;
            if (fp) fclose(fp);
            free(jpg);
            free(rgb);
        } else {
            int t = f - NP - NJ;
            snprintf(tiles[t], sizeof tiles[t], "tlender_test_prefetch_udim.%d.png", 1001 + t);
            wrote = png_write_rgba(tiles[t], px, W, H);
        }
    }
    free(px);
    snprintf(keys[NP + NJ], sizeof keys[0], "tlender_test_prefetch_udim.<UDIM>.png");
    CHECK(wrote, "arquivos de teste gravados");
    if (!wrote) return;
    // one by one, as the compiler asked for them
    DzImg ref[NP + NJ], tref[NT];
    image_cache_clear();
    for (int f = 0; f < NP + NJ; f++) dz_img_take(image_cache_get(keys[f]), &ref[f]);
    const TlImage* ti = image_cache_get(keys[NP + NJ]);
    for (int t = 0; t < NT; t++) dz_img_take(ti && t < ti->tile_count ? ti->tile[t] : NULL, &tref[t]);
    // together on the pool, then asked for
    image_cache_clear();
    const char* list[NP + NJ + 1];
    for (int f = 0; f < NP + NJ + 1; f++) list[f] = keys[f];
    double t0 = tl_time_seconds();
    image_cache_prefetch(list, NP + NJ + 1);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    bool same = true, alpha_seen = false;
    for (int f = 0; f < NP + NJ; f++) {
        const TlImage* im = image_cache_get(keys[f]);
        same &= dz_img_same(im, &ref[f]) && im->revision == 1; // decoded once, by the prefetch
        alpha_seen |= ref[f].alpha;
    }
    ti = image_cache_get(keys[NP + NJ]);
    bool tiles_ok = ti && ti->tile_count == NT;
    for (int t = 0; tiles_ok && t < NT; t++) tiles_ok = dz_img_same(ti->tile[t], &tref[t]);
    CHECK(same && alpha_seen, "6 PNG (3 com alfa) e 3 JPEG decodificados juntos: os mesmos texels e alfa, cada um lido uma vez (%.1f ms)", ms);
    CHECK(tiles_ok, "imagem UDIM: os 2 blocos decodificados juntos e achados pela entrada em blocos");
    image_cache_prefetch(list, NP + NJ + 1); // already in the cache: nothing again
    bool kept = true;
    for (int f = 0; f < NP + NJ; f++) kept &= image_cache_get(keys[f])->revision == 1;
    CHECK(kept, "pedir de novo não lê os arquivos de novo");
    image_cache_clear();
    for (int f = 0; f < NP + NJ; f++) free(ref[f].texels), remove(keys[f]);
    for (int t = 0; t < NT; t++) free(tref[t].texels), remove(tiles[t]);
}
