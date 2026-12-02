// `tlender_tests mocap-engine`: the mocap engine (mocap_engine.h, plan RG1/RG2). Without anything installed: the
// protocol lines and the default home. With an RGB MoCap installation (TLENDER_MOCAP_SOURCE, or the one
// Preferences > AI finds by itself: tl_test_mocap_source): a stand-in worker (tests/data/mocap_engine/fake_worker.py on the
// installation's Python) checks arguments with spaces, quotes and backslashes, the events in order, a failure and a
// cancel; then the real engine is mounted into a test home (%TEMP%/tlender_mocap_engine_home, kept between runs: the
// second mount is a quick check), its runtimes are checked against the code and RGB MoCap's `diagnose` stage runs.
// Included by test_core.c.
#include "mocap_engine.h"
#include "mocap_manager.h"

// The RGB MoCap installation of the mocap tests: TLENDER_MOCAP_SOURCE, else the one Preferences > AI finds by itself
// (mocap_manager_find_source: <drive>:\toyxyz_RGBMocap, <drive>:\Mocap\toyxyz_RGBMocap... of every fixed drive). False
// (and out "") when there is none.
static bool tl_test_mocap_source(char* out, size_t cap) {
    const char* env = getenv("TLENDER_MOCAP_SOURCE");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        return mocap_engine_is_install(out);
    }
    return mocap_manager_find_source(NULL, out, cap);
}

static void test_mocap_engine_parse(void) {
    MocapEvent ev;
    mocap_engine_parse_line("@@MOCAP@@{\"type\": \"progress\", \"stage\": \"track\", \"current\": 3, \"total\": 10, \"message\": \"Rastreando\"}", &ev);
    CHECK(ev.kind == MEV_PROGRESS && !strcmp(ev.stage, "track") && ev.current == 3 && ev.total == 10 && !strcmp(ev.message, "Rastreando"),
          "motor: linha de progresso lida (%d %s %g/%g %s)", ev.kind, ev.stage, ev.current, ev.total, ev.message);
    mocap_engine_parse_line("@@MOCAP@@{\"type\": \"complete\", \"stage\": \"exmr\", \"output\": \"E:\\\\p\\\\hmr4d_results.pt\"}", &ev);
    CHECK(ev.kind == MEV_COMPLETE && !strcmp(ev.output, "E:\\p\\hmr4d_results.pt"), "motor: complete com a saída (%s)", ev.output);
    mocap_engine_parse_line("@@MOCAP@@{\"type\": \"failed\", \"message\": \"sem modelo\"}", &ev);
    CHECK(ev.kind == MEV_FAILED && !strcmp(ev.message, "sem modelo"), "motor: failed com a mensagem");
    mocap_engine_parse_line("@@MOCAP@@{\"type\": \"people_found\", \"project\": \"x\"}", &ev);
    CHECK(ev.kind == MEV_OTHER && !strcmp(ev.type, "people_found") && strstr(ev.json, "\"project\""), "motor: outro evento guarda o JSON");
    mocap_engine_parse_line("100%|#####| 30/30", &ev);
    CHECK(ev.kind == MEV_LOG && !strcmp(ev.message, "100%|#####| 30/30"), "motor: linha comum vira registro");
    mocap_engine_parse_line("@@MOCAP@@{quebrado", &ev);
    CHECK(ev.kind == MEV_LOG, "motor: JSON quebrado vira registro");
    char home[1024];
    mocap_engine_default_home("X:\\Mocap\\toyxyz_RGBMocap", home, sizeof home);
    CHECK(!strcmp(home, "X:\\Mocap\\Tlender-Motor"), "motor: home padrão ao lado da instalação (%s)", home);
    mocap_engine_default_home("X:/Mocap/toyxyz_RGBMocap/", home, sizeof home);
    CHECK(!strcmp(home, "X:/Mocap/Tlender-Motor"), "motor: home padrão com barra no fim (%s)", home);
    CHECK(!mocap_engine_is_install(TLENDER_SOURCE_DIR), "motor: a pasta do Tlender não é uma instalação do RGB MoCap");
}

static bool mte_source(char* out, size_t cap) { return tl_test_mocap_source(out, cap); }

// Runs the stand-in worker to its end; returns the exit code, the events in evs (up to cap)
static int mte_fake(const char* python, const char* const* extra, int n, MocapEvent* evs, int cap, int* count, bool cancel) {
    char script[1024];
    snprintf(script, sizeof script, "%s/tests/data/mocap_engine/fake_worker.py", TLENDER_SOURCE_DIR);
    const char* argv[16] = { python, "-I", "-X", "utf8", "-u", "-B", script };
    int argc = 7;
    for (int i = 0; i < n && argc < 16; i++) argv[argc++] = extra[i];
    char err[512];
    MocapJob* j = mocap_engine_start_argv(argv, argc, NULL, err, sizeof err);
    CHECK(j != NULL, "motor: o worker falso começa (%s)", err);
    if (!j) return -1;
    *count = 0;
    int code = -1;
    double t0 = tl_time_seconds();
    for (;;) {
        bool done = mocap_job_done(j, &code);
        MocapEvent ev;
        while (mocap_job_next(j, &ev))
            if (*count < cap) evs[(*count)++] = ev;
        if (done) break;
        if (cancel && *count > 0) {
            mocap_job_cancel(j);
            cancel = false;
        }
        if (tl_time_seconds() - t0 > 30) {
            mocap_job_cancel(j);
            break;
        }
        tl_sleep_seconds(0.02);
    }
    mocap_job_free(j);
    return code;
}

static void test_mocap_engine_fake(const char* source) {
    char python[1100];
    snprintf(python, sizeof python, "%s/runtime/python.exe", source);
    static MocapEvent evs[32];
    int count = 0;
    const char* echo[] = { "echo", "com espaço", "aspas \"dentro\"", "C:\\pasta com espaço\\", "ç ã é" };
    int code = mte_fake(python, echo, 5, evs, 32, &count, false);
    CHECK(code == 0 && count == 1 && evs[0].kind == MEV_COMPLETE, "motor: echo termina com um complete (%d, %d)", code, count);
    if (count) CHECK(!strcmp(evs[0].output, "com espaço|aspas \"dentro\"|C:\\pasta com espaço\\|ç ã é"), "motor: argumentos chegam iguais (%s)", evs[0].output);
    const char* steps[] = { "steps", "4" };
    code = mte_fake(python, steps, 2, evs, 32, &count, false);
    int prog = 0, logs = 0, info = 0, done = 0;
    for (int i = 0; i < count; i++) {
        if (evs[i].kind == MEV_PROGRESS && evs[i].current == prog + 1 && evs[i].total == 4) prog++;
        logs += evs[i].kind == MEV_LOG;
        info += evs[i].kind == MEV_INFO;
        done += evs[i].kind == MEV_COMPLETE && !strcmp(evs[i].output, "feito");
    }
    CHECK(code == 0 && prog == 4 && info == 1 && done == 1, "motor: 4 progressos em ordem, info e complete (%d %d %d %d)", code, prog, info, done);
    CHECK(logs == 3, "motor: linhas comuns e a barra com \\r separadas (%d)", logs);
    const char* fail[] = { "fail" };
    code = mte_fake(python, fail, 1, evs, 32, &count, false);
    bool failed = false;
    for (int i = 0; i < count; i++) failed |= evs[i].kind == MEV_FAILED && !strcmp(evs[i].message, "falhou de propósito");
    CHECK(code == 3 && failed, "motor: falha com o código e a mensagem (%d)", code);
    double t0 = tl_time_seconds();
    const char* sleep[] = { "sleep" };
    mte_fake(python, sleep, 1, evs, 32, &count, true);
    CHECK(tl_time_seconds() - t0 < 10, "motor: cancelar mata o processo na hora (%.1f s)", tl_time_seconds() - t0);
}

typedef struct MteSeen {
    bool diagnostics, cuda;
} MteSeen;
static bool mte_on_event(void* user, const MocapEvent* ev) {
    MteSeen* s = user;
    if (!strcmp(ev->type, "diagnostics")) {
        s->diagnostics = true;
        s->cuda = strstr(ev->json, "\"cuda\": true") != NULL;
    }
    return true;
}

static void test_mocap_engine_real(const char* source) {
    char code_dir[1024];
    if (!mocap_engine_code_dir(code_dir, sizeof code_dir)) {
        printf("  (motor: sem a pasta mocap_engine ao lado do exe: montagem pulada)\n");
        return;
    }
    char home[1024];
    const char* tmp = getenv("TEMP");
    snprintf(home, sizeof home, "%s/tlender_mocap_engine_home", tmp && tmp[0] ? tmp : ".");
    MocapEngine e;
    char err[1024];
    double t0 = tl_time_seconds();
    bool ok = mocap_engine_open(&e, source, home, err, sizeof err);
    CHECK(ok, "motor: monta a home de teste (%s)", err);
    if (!ok) return;
    printf("  motor: home montada em %.1f s\n", tl_time_seconds() - t0);
    t0 = tl_time_seconds();
    ok = mocap_engine_open(&e, source, home, err, sizeof err);
    CHECK(ok && tl_time_seconds() - t0 < 5, "motor: a 2a vez só confere (%.1f s, %s)", tl_time_seconds() - t0, err);
    ok = mocap_engine_check(&e, err, sizeof err);
    CHECK(ok, "motor: runtimes instalados batem com o código (%s)", err);
    if (!ok) return;
    MteSeen seen = { 0 };
    ok = mocap_engine_run(&e, "diagnose", NULL, 0, mte_on_event, &seen, NULL, 0, err, sizeof err);
    CHECK(ok && seen.diagnostics, "motor: a etapa diagnose do RGB MoCap roda (%s)", err);
    if (seen.diagnostics) printf("  motor: diagnose %s\n", seen.cuda ? "com CUDA" : "SEM CUDA");
    JsonDoc info;
    ok = mocap_engine_info(&e, &info, err, sizeof err);
    CHECK(ok, "motor: lê as tabelas do RGB MoCap (%s)", err);
    if (!ok) return;
    const JsonValue* tools = json_get(&info.root, "tools");
    bool exmr = false;
    for (size_t i = 0; i < json_len(tools); i++) {
        const JsonValue* t = json_at(tools, i);
        if (strcmp(json_get_str(t, "key", ""), "exmr")) continue;
        const JsonValue* st = json_get(t, "stages");
        exmr = json_len(st) >= 4 && !strcmp(json_str(json_at(st, 0), ""), "track") && !strcmp(json_str(json_at(st, 3), ""), "exmr");
    }
    int ready = 0, n = (int)json_len(json_get(&info.root, "models"));
    for (int i = 0; i < n; i++) ready += json_get_bool(json_at(json_get(&info.root, "models"), (size_t)i), "ready", false);
    CHECK(exmr && n > 20, "motor: ExMR com as etapas track..exmr e o catálogo de modelos (%d modelos)", n);
    printf("  motor: %d de %d arquivos de modelo prontos\n", ready, n);
    json_free(&info);
}

static void test_mocap_engine_scene(void);
static void test_mocap_engine_root_motion(void);
static void test_mocap_session_queue(void);
static void test_mocap_session_real(const char* source);
static void test_mocap_engine(void) {
    test_mocap_engine_parse();
    test_mocap_engine_scene();
    test_mocap_engine_root_motion();
    test_mocap_session_queue();
    char source[1024];
    if (!mte_source(source, sizeof source)) {
        printf("  (motor: sem instalação do RGB MoCap (TLENDER_MOCAP_SOURCE): worker falso e montagem pulados)\n");
        return;
    }
    test_mocap_engine_fake(source);
    test_mocap_engine_real(source);
    test_mocap_session_real(source);
}

// --- RG5: the result in the scene -----------------------------------------------------------------------------------------
#include "mocap_engine_scene.h"

// Worst head distance (m) and axis angle (deg) between the armature's evaluated pose and the motion, every frame
static void mte_compare(Scene* s, int object, const MocapRigMotion* m, int start, float* worst_pos, float* worst_deg) {
    Armature* a = object_armature(s, &s->objects[object]);
    *worst_pos = 0, *worst_deg = 0;
    for (int f = 0; f < m->frames; f++) {
        anim_evaluate_scene(s, (float)(start + f));
        scene_update_world(s);
        for (int j = 0; j < m->bones; j++) {
            float w[16];
            mocap_rig_motion_bone_world(m, f, j, w);
            const mat4* p = &a->bones[j].pose;
            float d = sqrtf((p->m[12] - w[12]) * (p->m[12] - w[12]) + (p->m[13] - w[13]) * (p->m[13] - w[13]) + (p->m[14] - w[14]) * (p->m[14] - w[14]));
            if (d > *worst_pos) *worst_pos = d;
            for (int c = 0; c < 3; c++) { // each axis of the bone against the file's (atan2 of cross and dot: exact near 0)
                double x[3] = { p->m[c * 4], p->m[c * 4 + 1], p->m[c * 4 + 2] }, y[3] = { w[c * 4], w[c * 4 + 1], w[c * 4 + 2] };
                double cx = x[1] * y[2] - x[2] * y[1], cy = x[2] * y[0] - x[0] * y[2], cz = x[0] * y[1] - x[1] * y[0];
                float deg = (float)(atan2(sqrt(cx * cx + cy * cy + cz * cz), x[0] * y[0] + x[1] * y[1] + x[2] * y[2]) * 57.29577951);
                if (deg > *worst_deg) *worst_deg = deg;
            }
        }
    }
}

static void mte_rot_x(float deg, float R[9]) {
    float c = cosf(deg / 57.2957795f), s = sinf(deg / 57.2957795f);
    float M[9] = { 1, 0, 0, 0, c, -s, 0, s, c };
    memcpy(R, M, sizeof M);
}

static void test_mocap_engine_scene_synth(void) {
    // three bones up the file's Y (Y up): a hips that walks along Z, a spine that bends 90 degrees about X, a head
    static MocapRigMotion m;
    memset(&m, 0, sizeof m);
    m.bones = 3, m.frames = 3, m.fps = 30;
    const char* names[3] = { "Hips", "Spine", "Head" };
    for (int j = 0; j < 3; j++) {
        snprintf(m.names[j], sizeof m.names[j], "%s", names[j]);
        m.parents[j] = j - 1;
        m.rest[j][1] = 1.0f + 0.3f * (float)j;
        float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        memcpy(m.rest_frames[j], I, sizeof I), memcpy(m.display[j], I, sizeof I);
        m.tip[j][1] = 0.2f;
    }
    m.world = calloc((size_t)m.frames * 3 * 16, sizeof(float));
    for (int f = 0; f < m.frames; f++) {
        float bend = 45.0f * (float)f, R0[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, R1[9];
        mte_rot_x(bend, R1);
        float pos[3][3] = { { 0, 1.0f, 0.1f * (float)f }, { 0, 1.3f, 0.1f * (float)f }, { 0, 0, 0 } };
        // the head sits 0.3 up the bent spine
        pos[2][0] = pos[1][0] + R1[1] * 0.3f, pos[2][1] = pos[1][1] + R1[4] * 0.3f, pos[2][2] = pos[1][2] + R1[7] * 0.3f;
        const float* R[3] = { R0, R1, R1 };
        for (int j = 0; j < 3; j++) {
            float* M = m.world + ((size_t)f * 3 + (size_t)j) * 16;
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) M[r * 4 + c] = R[j][r * 3 + c];
                M[r * 4 + 3] = pos[j][r];
            }
            M[15] = 1;
        }
    }
    static Scene s;
    scene_init_empty(&s);
    char err[256];
    MocapRigSceneOptions o = { "teste", 1, true, true };
    int obj = mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err);
    CHECK(obj >= 0, "resultado na cena: armature criada (%s)", err);
    if (obj >= 0) {
        Armature* a = object_armature(&s, &s.objects[obj]);
        CHECK(a->bone_count == 3 && a->bones[2].parent == 1 && fabsf(a->bones[1].head.z - 1.3f) < 1e-6f && fabsf(a->bones[1].tail.z - 1.6f) < 1e-6f,
              "resultado na cena: o repouso em Z para cima (Y do arquivo vira Z)");
        float wp, wd;
        mte_compare(&s, obj, &m, 1, &wp, &wd);
        CHECK(wp < 1e-5f && wd < 0.01f, "resultado na cena: as chaves repetem o arquivo (%.2g m, %.3g graus)", (double)wp, (double)wd);
        // frame 3: the spine bent 90 degrees about X: the file's Y goes to its Z, Tlender's Z to -Y
        anim_evaluate_scene(&s, 3.0f);
        scene_update_world(&s);
        vec3 hd = bone_pose_head(&a->bones[2]);
        CHECK(fabsf(hd.x) < 1e-5f && fabsf(hd.y - (-0.2f - 0.3f)) < 1e-4f && fabsf(hd.z - 1.3f) < 1e-4f,
              "resultado na cena: o giro em X vira o giro certo nos eixos do Tlender (cabeça em %.3f %.3f %.3f)", (double)hd.x, (double)hd.y, (double)hd.z);
        CHECK(s.fps == 30 && s.frame_end >= 3, "resultado na cena: fps e fim da cena");
    }
    scene_clear(&s);
    free(m.world);
}

static void test_mocap_engine_scene_file(const char* project, const char* kind, bool sample) {
    static MocapRigMotion m;
    char err[512];
    bool ok = mocap_rig_motion_load(project, kind, &m, err, sizeof err);
    CHECK(ok, "resultado do RGB MoCap lido: %s (%s)", kind, err);
    if (!ok) return;
    CHECK(m.bones == 52 && !strcmp(m.names[0], "Hips") && !strcmp(m.names[51], "RightHandPinky3") && m.fps == 30,
          "Humanoid52 com Hips..RightHandPinky3 a 30 qps (%d ossos, %s)", m.bones, m.names[m.bones - 1]);
    if (sample) CHECK(m.frames == 10, "amostra com 10 quadros (%d)", m.frames);
    static Scene s;
    scene_init_empty(&s);
    MocapRigSceneOptions o = { "Mocap ExMR", 1, true, true };
    double t0 = tl_time_seconds();
    int obj = mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err);
    double dt = tl_time_seconds() - t0;
    CHECK(obj >= 0, "resultado na cena (%s)", err);
    if (obj >= 0) {
        float wp, wd;
        mte_compare(&s, obj, &m, 1, &wp, &wd);
        CHECK(wp < 1e-4f && wd < 0.05f, "%s: as 52 juntas e os eixos iguais aos do FBX do RGB MoCap em todos os quadros (%.3g mm, %.3g graus)", kind,
              (double)wp * 1000.0, (double)wd);
        printf("  %s: %d quadros na cena em %.2f s; pior junta %.4f mm, pior eixo %.4f graus\n", kind, m.frames, dt, (double)wp * 1000.0, (double)wd);
    }
    scene_clear(&s);
    mocap_rig_motion_free(&m);
}

static void test_mocap_engine_scene(void) {
    test_mocap_engine_scene_synth();
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/tests/data/mocap_engine/rig", TLENDER_SOURCE_DIR);
    test_mocap_engine_scene_file(dir, "sample", true);
    const char* real = getenv("TLENDER_MOCAP_PROJECT"); // a project's model folder: its corrected_initial (or initial)
    if (real && real[0]) test_mocap_engine_scene_file(real, getenv("TLENDER_MOCAP_KIND") ? getenv("TLENDER_MOCAP_KIND") : "corrected_initial", false);
}

// --- RG4: the tab's session (RGB MoCap's queue) ----------------------------------------------------------------------------
#include "mocap_session.h"

static int mts_find(const MocapSession* ms, const char* stage) {
    for (int i = 0; i < ms->njobs; i++)
        if (!strcmp(ms->jobs[i].stage, stage)) return i;
    return -1;
}
static bool mts_has_arg(const MsJob* j, const char* a, const char* v) {
    for (int i = 0; i + 1 < j->nargs; i++)
        if (!strcmp(j->args[i], a) && (!v || !strcmp(j->args[i + 1], v))) return true;
    return false;
}

static void test_mocap_session_queue(void) {
    static MocapSession ms;
    ms_init(&ms);
    ms_set_video(&ms, "C:/v/a b.mp4", 1.5, 4);
    CHECK(!strcmp(ms.set.model, "exmr") && ms.set.correction && ms.set.foot_lock && !ms.set.hand_lock && !strcmp(ms.set.preset, "normal"),
          "sessão: padrões do RGB MoCap (ExMR, correção ligada, pé sim, mão não, normal)");
    CHECK(ms_build_reconstruct(&ms), "sessão: fila do ExMR");
    const char* want[] = { "prepare", "track", "exmr_preprocess", "exmr_features", "exmr", "correct", "export" };
    bool order = ms.njobs == 7;
    for (int i = 0; order && i < 7; i++) order = !strcmp(ms.jobs[i].stage, want[i]);
    CHECK(order, "sessão: prepare, track, as 3 etapas do ExMR, correct, export (%d)", ms.njobs);
    const MsJob* p = &ms.jobs[0];
    CHECK(mts_has_arg(p, "--video", "C:/v/a b.mp4") && mts_has_arg(p, "--motion-tool", "exmr") && mts_has_arg(p, "--result", "corrected_initial") &&
              mts_has_arg(p, "--correction-preset", "normal") && mts_has_arg(p, "--foot-lock", "1") && mts_has_arg(p, "--hand-lock", "0") &&
              mts_has_arg(p, "--correction-mode", "flat") && !mts_has_arg(p, "--floor", NULL) && !mts_has_arg(p, "--project", NULL),
          "sessão: argumentos do prepare como a janela dele");
    CHECK(mts_has_arg(&ms.jobs[5], "--result", "corrected_initial") && ms.jobs[5].with_project && mts_has_arg(&ms.jobs[6], "--result", "corrected_initial"),
          "sessão: correct e export com --result");
    ms.set.correction = false, ms.set.auto_floor = false;
    snprintf(ms.set.model, sizeof ms.set.model, "flowhmr");
    ms_build_reconstruct(&ms);
    CHECK(mts_find(&ms, "correct") < 0 && mts_find(&ms, "flow_camera") == 2 && mts_find(&ms, "flow_export") == 5 && !strcmp(ms.kind, "initial") &&
              !mts_has_arg(&ms.jobs[0], "--floor", NULL),
          "sessão: FlowHMR sem correção: flow_camera, flow_features, flowhmr, flow_export de initial");
    char env[16][256];
    ms.set.flow_hamer = true, ms.set.flow_fast_sam = false, ms.set.flow_interval = -1, ms.set.exmr_moving = true;
    int n = ms_stage_env(&ms.set, env, 16);
    bool hamer = false, fast = false, interval = false, exmr = false;
    for (int i = 0; i < n; i++) {
        hamer |= !strcmp(env[i], "RGB_MOCAP_FLOW_HAMER=1");
        fast |= !strcmp(env[i], "RGB_MOCAP_FLOW_FAST_SAM=1");
        interval |= !strcmp(env[i], "RGB_MOCAP_FLOW_INTERVAL=-1");
        exmr |= !strcmp(env[i], "RGB_MOCAP_EXMR_OPTIONS={\"static_camera\": false, \"smoothing\": \"global\"}");
    }
    CHECK(hamer && fast && interval && exmr, "sessão: ambiente da etapa (HaMeR liga o Fast SAM, câmera parada, ExMR com câmera em movimento)");
    ms_free(&ms);
}

// The real thing (TLENDER_MOCAP_SESSION_VIDEO, TLENDER_MOCAP_HOME optional; seconds by TLENDER_MOCAP_SESSION_END, 4 by
// default): Reconstruct 3D with ExMR end to end, the result in the scene, then Apply Correction with the hand lock.
static bool mts_run(MocapSession* ms, double limit) {
    double t0 = tl_time_seconds();
    char last[64] = "";
    while (ms_busy(ms) && tl_time_seconds() - t0 < limit) {
        ms_poll(ms);
        if (strcmp(last, ms->stage)) {
            snprintf(last, sizeof last, "%s", ms->stage);
            printf("  sessão: %s (%.0f s)\n", last, tl_time_seconds() - t0);
        }
        tl_sleep_seconds(0.05);
    }
    if (ms_busy(ms)) ms_cancel(ms);
    return ms->state == MS_DONE;
}

static void test_mocap_session_real(const char* source) {
    const char* video = getenv("TLENDER_MOCAP_SESSION_VIDEO");
    if (!video || !video[0]) {
        printf("  (sessão: sem TLENDER_MOCAP_SESSION_VIDEO: a reconstrução de verdade foi pulada)\n");
        return;
    }
    static MocapSession ms;
    ms_init(&ms);
    const char* home = getenv("TLENDER_MOCAP_HOME");
    bool ok = ms_open_engine(&ms, source, home);
    CHECK(ok, "sessão: motor aberto (%s)", ms.status);
    if (!ok) return;
    const char* end = getenv("TLENDER_MOCAP_SESSION_END");
    ms_set_video(&ms, video, 0, end ? atof(end) : 4.0);
    ok = ms_reconstruct(&ms) && mts_run(&ms, 3600);
    CHECK(ok && ms.result_ready, "sessão: Reconstruir 3D com o ExMR até o fim (%s)", ms.status);
    if (!ok) {
        printf("%s\n", ms.console);
        ms_free(&ms);
        return;
    }
    printf("  sessão: projeto %s, resultado %s\n", ms.project, ms.kind);
    MocapRigMotion m;
    char err[512];
    ok = mocap_rig_motion_load(ms.project, ms.kind, &m, err, sizeof err);
    CHECK(ok && m.bones == 52 && m.frames > 0, "sessão: o resultado abre (%d quadros, %s)", m.frames, err);
    static Scene s;
    scene_init_empty(&s);
    MocapRigSceneOptions o = { "Mocap", 1, true, true };
    CHECK(ok && mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err) >= 0, "sessão: o resultado vai para a cena (%s)", err);
    scene_clear(&s);
    mocap_rig_motion_free(&m);
    ms.set.hand_lock = true;
    ok = ms_apply_correction(&ms) && mts_run(&ms, 1800);
    CHECK(ok && ms.result_ready && !strcmp(ms.kind, "corrected_initial"), "sessão: Aplicar correção com a mão presa (%s)", ms.status);
    ms_free(&ms);
}

// Root motion: on keeps the travel; in place takes the travel on the floor out and keeps the sway and the height
static void test_mocap_engine_root_motion(void) {
    static MocapRigMotion m;
    memset(&m, 0, sizeof m);
    m.bones = 1, m.frames = 90, m.fps = 30;
    snprintf(m.names[0], sizeof m.names[0], "Hips");
    m.parents[0] = -1;
    m.rest[0][1] = 1.0f;
    float I[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    memcpy(m.rest_frames[0], I, sizeof I), memcpy(m.display[0], I, sizeof I);
    m.tip[0][1] = 0.2f;
    m.world = calloc((size_t)m.frames * 16, sizeof(float));
    for (int f = 0; f < m.frames; f++) { // the file's axes: walks 1 m/s along +Z, sways 3 cm along X, a 20 cm jump at 1.5 s
        float t = (float)f / 30.0f, *M = m.world + (size_t)f * 16;
        M[0] = M[5] = M[10] = M[15] = 1;
        M[3] = 0.03f * sinf(t * 6.2831853f * 2.0f);
        M[7] = 1.0f + (f >= 40 && f <= 50 ? 0.2f : 0.0f);
        M[11] = t;
    }
    static float off[90][2];
    mocap_rig_motion_travel(&m, MOCAP_ROOT_ON, off);
    float most = 0;
    for (int f = 0; f < m.frames; f++) most = fmaxf(most, fabsf(off[f][0]) + fabsf(off[f][1]));
    CHECK(most == 0, "root motion ligado: nada sai do movimento");
    static Scene s;
    scene_init_empty(&s);
    char err[256];
    MocapRigSceneOptions o = { "no lugar", 1, true, true, MOCAP_ROOT_IN_PLACE };
    int obj = mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err);
    CHECK(obj >= 0, "root motion no lugar: armature (%s)", err);
    if (obj >= 0) {
        Armature* a = object_armature(&s, &s.objects[obj]);
        float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f, z_jump = 0, z_rest = 0;
        for (int f = 15; f < 75; f++) { // away from the ends (the average there is one sided)
            anim_evaluate_scene(&s, (float)(1 + f));
            scene_update_world(&s);
            vec3 h = bone_pose_head(&a->bones[0]);
            minx = fminf(minx, h.x), maxx = fmaxf(maxx, h.x), miny = fminf(miny, h.y), maxy = fmaxf(maxy, h.y);
            if (f == 45) z_jump = h.z;
            if (f == 20) z_rest = h.z;
        }
        // Tlender's axes: the file's Z (the walk) is -Y, its X (the sway) is X
        CHECK(maxy - miny < 0.02f, "no lugar: a caminhada de 2 m saiu (o quadril varia %.3f m no chão)", (double)(maxy - miny));
        CHECK(maxx - minx > 0.04f && maxx - minx < 0.07f, "no lugar: o balanço de 6 cm fica (%.3f m)", (double)(maxx - minx));
        CHECK(fabsf(z_jump - z_rest - 0.2f) < 1e-4f, "no lugar: o pulo de 20 cm fica (%.3f m)", (double)(z_jump - z_rest));
    }
    scene_clear(&s);
    free(m.world);
}
