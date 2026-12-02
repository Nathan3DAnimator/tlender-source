// Cached playback (I9): the rig graph's memo. The poses with it are the ones without it, bit for bit, on the animation
// regression scenes and on three characters; the second pass over a range finds every node; a changed key makes only
// the frames it reaches run again; the time of a frame with and without it.
// Included by test_core.c after test_rigperf.c and test_am.c (shares rp_poses, bench_rig_build, am_path).

typedef struct PlcPass {
    int frames, bad_frames; // frames whose poses differ from the reference
    long hits, misses, evaluated;
    int frames_with_misses;
    double ms;              // per frame
} PlcPass;

// Evaluates frames f0..f1 and compares the poses with ref (frames x floats; NULL: writes them to out_ref).
static PlcPass plc_pass(Scene* s, int f0, int f1, const float* ref, float* out_ref, size_t stride, int* miss_frames) {
    PlcPass p;
    memset(&p, 0, sizeof p);
    float* cur = malloc(sizeof(float) * (stride ? stride : 1));
    double t0 = tl_time_seconds();
    for (int f = f0; f <= f1; f++, p.frames++) {
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        RigMemoStats ms = rig_memo_stats(s);
        p.hits += ms.hits, p.misses += ms.misses, p.evaluated += rig_stats(s).evaluated;
        if (ms.misses > 0) {
            if (miss_frames && p.frames_with_misses < 256) miss_frames[p.frames_with_misses] = f;
            p.frames_with_misses++;
        }
        size_t n = rp_poses(s, out_ref ? out_ref + (size_t)(f - f0) * stride : cur, stride);
        if (ref && (n != stride || memcmp(cur, ref + (size_t)(f - f0) * stride, sizeof(float) * stride) != 0)) p.bad_frames++;
    }
    p.ms = (tl_time_seconds() - t0) * 1000.0 / (p.frames ? p.frames : 1);
    free(cur);
    return p;
}

static size_t plc_stride(const Scene* s) {
    size_t n = 0;
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) n += (size_t)s->armatures[i].bone_count * 16;
    return n;
}

static int plc_cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

// The time of a frame with and without the memo (filled), steadily: PLC_ROUNDS rounds alternating the two, each pass
// after an untimed one in the same mode (turning the memo on or off makes the next frame hash every node again), and
// the medians compared, both on the serial loop. (0.50: one pass of each, ~25 ms, under RIG_PARALLEL_AUTO compared two
// schedules, not the memo: rig_evaluate picks the pool by the nodes the last frame EVALUATED, and with every unit
// taken from the memo only the 318 drivers count (< RIG_PARALLEL_MIN_NODES), so the cached frame ran serial, ~0.45 ms,
// against the plain one on the pool, 0.33..0.84 ms by the pool's wake-ups: 1.383 against 1.132 in the suite, 4 of 6
// idle runs failed. Serial against serial the memo is ~3x: 0.5 against 1.6 ms.)
enum { PLC_ROUNDS = 9 };
static void plc_timing(const char* label, Scene* s, int f0, int f1, const float* ref, size_t stride) {
    rig_set_parallel(s, RIG_PARALLEL_OFF);
    double plain[PLC_ROUNDS], memo[PLC_ROUNDS];
    int bad = 0;
    long misses = 0;
    for (int k = 0; k < PLC_ROUNDS; k++) {
        rig_memo_enable(s, false);
        plc_pass(s, f0, f1, NULL, NULL, 0, NULL);
        PlcPass p = plc_pass(s, f0, f1, ref, NULL, stride, NULL);
        rig_memo_enable(s, true);
        plc_pass(s, f0, f1, NULL, NULL, 0, NULL);
        PlcPass m = plc_pass(s, f0, f1, ref, NULL, stride, NULL);
        plain[k] = p.ms, memo[k] = m.ms;
        bad += p.bad_frames + m.bad_frames;
        misses += m.misses;
    }
    rig_set_parallel(s, RIG_PARALLEL_AUTO);
    qsort(plain, PLC_ROUNDS, sizeof plain[0], plc_cmp_double);
    qsort(memo, PLC_ROUNDS, sizeof memo[0], plc_cmp_double);
    double mp = plain[PLC_ROUNDS / 2], mm = memo[PLC_ROUNDS / 2];
    printf("  %-22s tempo em %d rodadas (laço serial): sem cache mediana %.3f ms (%.3f..%.3f), com cache mediana %.3f ms (%.3f..%.3f)\n", label,
           PLC_ROUNDS, mp, plain[0], plain[PLC_ROUNDS - 1], mm, memo[0], memo[PLC_ROUNDS - 1]);
    CHECK(bad == 0 && misses == 0, "playcache: %s: nas rodadas de tempo as poses são as reais e o cache acha tudo (%d quadros diferentes, %ld calculados)",
          label, bad, misses);
    CHECK(mm < mp, "playcache: %s: com o cache o quadro custa menos (mediana de %d rodadas: %.3f ms contra %.3f ms)", label, PLC_ROUNDS, mm, mp);
}

// One scene: reference without the memo, a pass that fills it, a pass that finds everything, a pass that checks every
// remembered result against the real one.
static void plc_scene(const char* label, Scene* s, int f0, int f1, bool timing) {
    size_t stride = plc_stride(s);
    int nf = f1 - f0 + 1;
    float* ref = malloc(sizeof(float) * stride * (size_t)nf + 16);
    if (!ref || !stride) { // a scene without bones: nothing of the rig to remember
        free(ref);
        return;
    }
    rig_memo_enable(s, false);
    PlcPass r0 = plc_pass(s, f0, f1, NULL, ref, stride, NULL);
    PlcPass r1 = plc_pass(s, f0, f1, ref, NULL, stride, NULL); // the plain evaluation repeats itself
    rig_memo_enable(s, true);
    PlcPass fill = plc_pass(s, f0, f1, ref, NULL, stride, NULL);
    PlcPass again = plc_pass(s, f0, f1, ref, NULL, stride, NULL);
    rig_memo_verify(s, true);
    PlcPass ver = plc_pass(s, f0, f1, ref, NULL, stride, NULL);
    RigMemoStats st = rig_memo_stats(s);
    rig_memo_verify(s, false);
    printf("  %-22s %3d quadros, %d nós (%d lembráveis): sem cache %.3f ms/quadro; enchendo %.3f ms (%ld calculados); de novo %.3f ms (%ld do cache, %ld calculados, %ld avaliados); %d resultados, %.1f MB\n",
           label, nf, st.nodes, st.memo_nodes, r1.ms, fill.ms, fill.misses, again.ms, again.hits, again.misses, again.evaluated, st.entries,
           (double)st.bytes / (1024.0 * 1024.0));
    CHECK(r1.bad_frames == 0, "playcache: %s: a avaliação sem cache se repete (%d quadros diferentes)", label, r1.bad_frames);
    CHECK(fill.bad_frames == 0 && again.bad_frames == 0 && ver.bad_frames == 0,
          "playcache: %s: poses iguais às sem cache, bit a bit (diferentes: enchendo %d, de novo %d, verificando %d)", label, fill.bad_frames,
          again.bad_frames, ver.bad_frames);
    CHECK(st.verify_bad == 0, "playcache: %s: todo resultado lembrado é o real (%d diferentes)", label, st.verify_bad);
    if (st.memo_nodes > 0)
        CHECK(again.misses == 0 && again.hits > 0, "playcache: %s: a segunda passada acha tudo no cache (%ld achados, %ld calculados)", label, again.hits,
              again.misses);
    if (timing) plc_timing(label, s, f0, f1, ref, stride);
    (void)r0;
    free(ref);
}

static void test_playcache_all(void) {
    printf("== Cached Playback (I9) ==\n");
    // the animation regression scenes (tests/data/am): every kind of rig the program evaluates
    static const char* const SCENES[] = { "humano", "quadrupede", "cauda", "curvas", "nla", "camadas", "drivers", "ik", "rigify" };
    static Scene s;
    for (int i = 0; i < (int)(sizeof SCENES / sizeof SCENES[0]); i++) {
        char path[1024], err[256] = "";
        am_path(path, sizeof path, SCENES[i], ".tlend");
        bool ok = scene_load_file(&s, NULL, path, err, sizeof err);
        CHECK(ok, "playcache: abrir %s (%s)", SCENES[i], err);
        if (!ok) continue;
        int f0 = s.frame_start, f1 = s.frame_end;
        if (f1 > f0 + 59) f1 = f0 + 59;
        plc_scene(SCENES[i], &s, f0, f1, false);
        scene_clear(&s);
    }
    // three characters: the time of a frame, and a changed key
    scene_init_empty(&s);
    int arms[3];
    for (int c = 0; c < 3; c++) {
        arms[c] = bench_rig_build(&s);
        s.objects[arms[c]].loc.x = 3.0f * (float)c;
    }
    plc_scene("3 personagens", &s, 1, 48, true);
    // a key changed on one bone at frame 24, between two keys at 20 and 28 that keep what the bone had there
    Armature* a = &s.armatures[s.objects[arms[1]].armature];
    int bone = a->bone_count > 3 ? 3 : 0;
    rig_memo_enable(&s, false);
    for (int k = 0; k < 2; k++) {
        int f = k ? 28 : 20;
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        anim_key_bone(&s, arms[1], bone, (float)f, KEY_ROT, 0, 0);
    }
    size_t stride = plc_stride(&s);
    float* ref = malloc(sizeof(float) * stride * 48 + 16);
    rig_memo_enable(&s, true);
    PlcPass warm = plc_pass(&s, 1, 48, NULL, ref, stride, NULL); // the cache of the animation as it is now
    PlcPass warm2 = plc_pass(&s, 1, 48, ref, NULL, stride, NULL);
    s.frame_current = 24;
    anim_evaluate_scene(&s, 24.0f);
    Bone* b = &a->bones[bone];
    float q[4] = { b->quat[0], b->quat[1] + 0.3f, b->quat[2], b->quat[3] - 0.2f };
    float ql = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; k++) b->quat[k] = q[k] / ql;
    anim_key_bone(&s, arms[1], bone, 24.0f, KEY_ROT, 0, 0);
    int miss_frames[256];
    PlcPass after = plc_pass(&s, 1, 48, NULL, ref, stride, miss_frames);
    rig_memo_enable(&s, false);
    PlcPass plain = plc_pass(&s, 1, 48, ref, NULL, stride, NULL); // the real result of the new animation
    int lo = 99, hi = 0;
    for (int k = 0; k < after.frames_with_misses && k < 256; k++) {
        if (miss_frames[k] < lo) lo = miss_frames[k];
        if (miss_frames[k] > hi) hi = miss_frames[k];
    }
    printf("  key mudada no quadro 24 (entre keys em 20 e 28): %d de 48 quadros refeitos (do %d ao %d), %ld nós calculados; antes da mudança a segunda passada calculou %ld\n",
           after.frames_with_misses, lo, hi, after.misses, warm2.misses);
    CHECK(warm2.misses == 0 && warm.frames == 48, "playcache: antes da mudança tudo no cache");
    CHECK(after.frames_with_misses > 0 && lo > 20 && hi < 28, "playcache: mudar uma key só refaz o trecho que ela alcança (quadros %d a %d, %d quadros)", lo,
          hi, after.frames_with_misses);
    CHECK(plain.bad_frames == 0, "playcache: depois da mudança as poses do cache são as reais (%d quadros diferentes)", plain.bad_frames);
    free(ref);
    scene_clear(&s);
}
