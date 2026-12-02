// `tlender_tests mocap-rg4`: the Mocap tab's contacts timeline, face and export (plan RG4: mocap_contacts.h,
// mocap_face_capture.h, mocap_export.h). Without anything installed: a small project in %TEMP%/tlender_rg4 made from
// tests/data/mocap_engine/rg4 (made by RGB MoCap's own code with make_rg4_data.py): the contacts read as its window reads
// them, edited (add, move, delete, undo/redo, a track and all of them back to automatic) and saved in its files; the
// face capture (its One Euro against its own numbers, the held frames, the neutral face) keyed onto ARKit shape keys;
// the export request. With an RGB MoCap installation (TLENDER_MOCAP_SOURCE or the one found: tl_test_mocap_source) its own reader
// (check_footlock.py: foot_contacts.read_edit) reads what we saved. `mocap-rg4 real [<project>]` (default: the ExMR
// project given by TLENDER_RG_SOURCE or the argument) also edits a contact and runs Apply Correction, tracks the face,
// exports FBX and BVH and imports the FBX back. Included by test_core.c.
#include "io_face_anim.h"
#include "io_npy.h"
#include "mocap_contacts.h"
#include "mocap_engine_scene.h"
#include "mocap_export.h"
#include "mocap_face_capture.h"
#include "mocap_session.h"

static void rg4_data(char* out, size_t cap, const char* name) { snprintf(out, cap, "%s/tests/data/mocap_engine/rg4/%s", TLENDER_SOURCE_DIR, name); }

static bool rg4_write(const char* path, const char* text) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(text, 1, strlen(text), f) == strlen(text);
    return fclose(f) == 0 && ok;
}

static char* rg4_read(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (b) b[n] = 0;
    return b;
}

static bool rg4_copy(const char* src, const char* dst) {
    FILE* f = tl_fopen(src, "rb");
    if (!f) return false;
    FILE* g = tl_fopen(dst, "wb");
    bool ok = g != NULL;
    char buf[8192];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, f)) > 0) ok = fwrite(buf, 1, n, g) == n;
    fclose(f);
    if (g) ok = fclose(g) == 0 && ok;
    return ok;
}

// The small project: 12 frames at 30 fps, a corrected_initial with contacts, a face capture
static bool rg4_project(char* proj, size_t cap) {
    const char* tmp = getenv("TEMP");
    snprintf(proj, cap, "%s/tlender_rg4/proj", tmp ? tmp : ".");
    tl_remove_tree(proj);
    tl_make_dirs(proj);
    char p[1200], q[1200];
    snprintf(p, sizeof p, "%s/hmr4d_results.pt", proj);
    char blob[1001];
    memset(blob, 'x', 1000), blob[1000] = 0;
    bool ok = rg4_write(p, blob);
    uint64_t sz = 0;
    int64_t mt = 0;
    bool dir;
    ok = ok && tl_file_stat(p, &sz, &mt, &dir);
    char text[2048];
    // json.dumps(indent=2) of {name: [size, mtime_ns]}
    snprintf(text, sizeof text, "{\n  \"hmr4d_results.pt\": [\n    %llu,\n    %lld123456789\n  ]\n}", (unsigned long long)sz, (long long)mt);
    snprintf(p, sizeof p, "%s/corrected_initial_sources.json", proj);
    ok = ok && rg4_write(p, text);
    snprintf(p, sizeof p, "%s/corrected_initial_correction.json", proj);
    ok = ok && rg4_write(p, "{\n  \"version\": 1,\n  \"frames\": 12,\n  \"fps\": 30.0,\n  \"mode\": \"flat\",\n  \"hand_lock\": {\"segments\": [{\"foot\": 0, "
                           "\"start\": 3, \"end\": 6}], \"automatic\": [[[3, 6]], []], \"contacts\": 1}\n}");
    snprintf(p, sizeof p, "%s/project.json", proj);
    ok = ok && rg4_write(p, "{\"version\": 1, \"start\": 0.0, \"end\": 0.4, \"fps\": 30, \"frames\": 12}");
    rg4_data(q, sizeof q, "contacts.npz");
    snprintf(p, sizeof p, "%s/corrected_initial_contacts.npz", proj);
    ok = ok && rg4_copy(q, p);
    rg4_data(q, sizeof q, "face_capture.npz");
    snprintf(p, sizeof p, "%s/face_capture.npz", proj);
    ok = ok && rg4_copy(q, p);
    snprintf(p, sizeof p, "%s/corrected_initial_mixamo.json", proj);
    ok = ok && rg4_write(p, "{\"names\": [], \"fps\": 30.0, \"bvh_file\": \"corrected_initial_rig-abc.bvh\", \"frames_file\": \"x.npy\", \"asset_file\": \"y.npz\"}");
    return ok;
}

static bool rg4_track_is(const MocapContacts* c, int t, const int* pairs, int n) {
    if (c->ranges[t].n != n) return false;
    for (int i = 0; i < n; i++)
        if (c->ranges[t].r[i].start != pairs[2 * i] || c->ranges[t].r[i].end != pairs[2 * i + 1]) return false;
    return true;
}

static void rg4_print_track(const MocapContacts* c, int t, char* out, size_t cap) {
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < c->ranges[t].n && o + 24 < cap; i++) o += (size_t)snprintf(out + o, cap - o, "[%d,%d]", c->ranges[t].r[i].start, c->ranges[t].r[i].end);
}

static bool rg4_source(char* out, size_t cap) { return tl_test_mocap_source(out, cap); }

// RGB MoCap's reader (check_footlock.py) on the project: its printed lines into out
static bool rg4_python_read(const char* project, const char* base, char* out, size_t cap) {
    char source[1024], python[1100], script[1200], code[1200];
    if (!rg4_source(source, sizeof source)) return false;
    snprintf(python, sizeof python, "%s/runtime/python.exe", source);
    rg4_data(script, sizeof script, "check_footlock.py");
    snprintf(code, sizeof code, "%s/mocap_engine", TLENDER_SOURCE_DIR);
    const char* argv[] = { python, "-I", "-X", "utf8", "-B", script, code, project, base };
    char err[256];
    MocapJob* j = mocap_engine_start_argv(argv, 9, NULL, err, sizeof err);
    if (!j) return false;
    int code_ = -1;
    double t0 = tl_time_seconds();
    while (!mocap_job_done(j, &code_) && tl_time_seconds() - t0 < 60) tl_sleep_seconds(0.02);
    MocapEvent ev;
    size_t o = 0;
    out[0] = 0;
    while (mocap_job_next(j, &ev))
        if (ev.kind == MEV_LOG && o + strlen(ev.message) + 2 < cap) o += (size_t)snprintf(out + o, cap - o, "%s\n", ev.message);
    if (!out[0]) snprintf(out, cap, "%s", mocap_job_log_tail(j));
    mocap_job_free(j);
    return code_ == 0;
}

static void test_mocap_rg4_contacts(const char* proj) {
    static MocapContacts c;
    mct_init(&c);
    char err[400], tr[256];
    bool ok = mct_load(&c, proj, "corrected_initial", err, sizeof err);
    CHECK(ok && c.available && c.frames == 12 && c.fps == 30.0 && !c.manual && !c.revision[0], "rg4: contatos lidos (%s; %d quadros a %g)", err,
          c.frames, c.fps);
    static const int f0[] = { 0, 5, 7, 12 }, f1_gen[] = { 2, 9 }, f1_auto[] = { 2, 8 }, h0[] = { 3, 6 };
    CHECK(rg4_track_is(&c, 0, f0, 2) && rg4_track_is(&c, 1, f1_gen, 1) && rg4_track_is(&c, 2, h0, 1) && c.ranges[3].n == 0,
          "rg4: sem edição valem os segmentos que a correção aplicou (pé E, pé D 2-9, mão E 3-6)");
    CHECK(c.automatic[1].n == 1 && c.automatic[1].r[0].start == 2 && c.automatic[1].r[0].end == 8, "rg4: os automáticos à parte (pé D 2-8)");
    CHECK(!mct_load(&c, proj, "initial", err, sizeof err) && !err[0], "rg4: o resultado sem correção não tem contatos (sem erro)");
    mct_load(&c, proj, "corrected_initial", err, sizeof err);
    // edits as the window makes them
    CHECK(mct_find(&c, 0, 4) == 0 && mct_find(&c, 0, 5) == -1 && mct_active(&c, 1, 8) && !mct_active(&c, 1, 9), "rg4: fim exclusivo (quadro 5 fora)");
    int low, high;
    mct_limits(&c, 0, 1, true, &low, &high);
    CHECK(low == 5 && high == 12, "rg4: limites do arraste entre os vizinhos (%d..%d)", low, high);
    CHECK(mct_add(&c, 3, 4) && c.ranges[3].n == 1 && c.ranges[3].r[0].start == 4 && c.ranges[3].r[0].end == 12,
          "rg4: adicionar no quadro 4 = 0,3 s até o fim (%d..%d)", c.ranges[3].n ? c.ranges[3].r[0].start : -1, c.ranges[3].n ? c.ranges[3].r[0].end : -1);
    CHECK(!mct_add(&c, 0, 2), "rg4: adicionar dentro de uma trava não faz nada");
    McRange before = c.ranges[1].r[0], after = { 3, 10 };
    CHECK(mct_change(&c, 1, 0, &before, &after) && c.ranges[1].r[0].start == 3, "rg4: mover a trava do pé D");
    c.sel_track = 0, c.sel_index = 1;
    CHECK(mct_delete_selected(&c) && c.ranges[0].n == 1 && c.sel_index == -1, "rg4: apagar a selecionada");
    CHECK(mct_undo(&c) && c.ranges[0].n == 2 && mct_undo(&c) && c.ranges[1].r[0].start == 2 && c.nredo == 2, "rg4: desfazer duas vezes");
    CHECK(mct_redo(&c) && c.ranges[1].r[0].start == 3 && mct_redo(&c) && c.ranges[0].n == 1 && !mct_redo(&c), "rg4: refazer até o fim");
    // saved as its window saves: state + edit1, then edit0
    ok = mct_save(&c, true, err, sizeof err);
    char p[1300];
    snprintf(p, sizeof p, "%s/footlock_initial_state.json", proj);
    char* state = rg4_read(p);
    CHECK(ok && state && strstr(state, "\"manual\": true") && strstr(state, "\"file\": \"footlock_initial_edit1.json\"") &&
              strstr(state, "\"fps\": 30.0") && strstr(state, "\"frames\": 12") && strstr(state, "hmr4d_results.pt") && strstr(state, c.revision),
          "rg4: gravado o estado (manual, edit1, fps, quadros, fontes, revisão): %s", err);
    free(state);
    snprintf(p, sizeof p, "%s/footlock_initial_edit1.json", proj);
    char* edit = rg4_read(p);
    CHECK(edit && strstr(edit, c.revision) && strstr(edit, "\"ranges\""), "rg4: o edit1 tem a revisão e os intervalos");
    free(edit);
    char rev1[64];
    snprintf(rev1, sizeof rev1, "%s", c.revision);
    ok = mct_save(&c, true, err, sizeof err);
    state = rg4_read((snprintf(p, sizeof p, "%s/footlock_initial_state.json", proj), p));
    CHECK(ok && state && strstr(state, "footlock_initial_edit0.json") && strcmp(rev1, c.revision), "rg4: a gravação seguinte alterna para o edit0");
    free(state);
    // read back
    static MocapContacts d;
    mct_init(&d);
    ok = mct_load(&d, proj, "corrected_initial", err, sizeof err);
    static const int e0[] = { 0, 5 }, e1[] = { 3, 10 }, e3[] = { 4, 12 };
    CHECK(ok && d.manual && rg4_track_is(&d, 0, e0, 1) && rg4_track_is(&d, 1, e1, 1) && rg4_track_is(&d, 2, h0, 1) && rg4_track_is(&d, 3, e3, 1) &&
              !strcmp(d.revision, c.revision),
          "rg4: lido de volta igual (manual)");
    // RGB MoCap's own reader on our files
    char out[2048], src[1024];
    if (rg4_source(src, sizeof src)) {
        ok = rg4_python_read(proj, "initial", out, sizeof out);
        CHECK(ok && strstr(out, "ranges=[[[0, 5]], [[3, 10]], [[3, 6]], [[4, 12]]]") && strstr(out, c.revision), "rg4: o read_edit do RGB MoCap lê as edições: %s",
              out);
    } else
        printf("    (sem instalação do RGB MoCap: o leitor dele não roda)\n");
    // a track back to automatic, then all
    mct_reset_track(&c, 1);
    CHECK(rg4_track_is(&c, 1, f1_auto, 1) && c.nundo == 0, "rg4: a trilha volta ao automático (2-8) e limpa o desfazer");
    ok = mct_save(&c, false, err, sizeof err);
    mct_load(&d, proj, "corrected_initial", err, sizeof err);
    CHECK(ok && !d.manual && d.revision[0] && rg4_track_is(&d, 1, f1_auto, 1) && d.ranges[3].n == 0 && rg4_track_is(&d, 0, f0, 2),
          "rg4: todas ao automático: com revisão valem os automáticos (pé D 2-8)");
    if (rg4_source(src, sizeof src)) {
        ok = rg4_python_read(proj, "initial", out, sizeof out);
        CHECK(ok && strstr(out, "ranges=null") && strstr(out, d.revision), "rg4: o read_edit dele não acha edição (manual falso): %s", out);
    }
    // edits of an older motion are ignored with the warning
    snprintf(p, sizeof p, "%s/footlock_initial_state.json", proj);
    mct_add(&d, 3, 0);
    mct_save(&d, true, err, sizeof err);
    state = rg4_read(p);
    char* at = state ? strstr(state, "\"frames\": 12") : NULL;
    if (at) memcpy(at, "\"frames\": 11", 12), rg4_write(p, state);
    free(state);
    ok = mct_load(&d, proj, "corrected_initial", err, sizeof err);
    rg4_print_track(&d, 3, tr, sizeof tr);
    CHECK(ok && !d.manual && d.warning[0] && d.ranges[3].n == 0, "rg4: edição de outro movimento é ignorada com aviso (%s; mão D %s)", d.warning, tr);
    // normalize: sorted, overlaps joined, out of range refused
    McTrack t = { 0 };
    McRange rs[] = { { 6, 9 }, { 0, 3 }, { 2, 5 } };
    t.r = rs, t.n = 3, t.cap = 3;
    CHECK(mct_normalize(&t, 12) && t.n == 2 && t.r[0].start == 0 && t.r[0].end == 5 && t.r[1].start == 6, "rg4: intervalos ordenados e juntados");
    McRange bad[] = { { 5, 13 } };
    t.r = bad, t.n = 1;
    CHECK(!mct_normalize(&t, 12), "rg4: intervalo fora do movimento é recusado");
    mct_free(&c);
    mct_free(&d);
}

static int rg4_face_mesh(Scene* s, const char* const* keys, int nkeys) {
    int o = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    if (o < 0) return -1;
    Mesh* m = &s->meshes[s->objects[o].mesh];
    shapekey_add(m, "Basis", false);
    for (int i = 0; i < nkeys; i++) shapekey_add(m, keys[i], false);
    return o;
}

static float rg4_key(Scene* s, int o, const char* key, float frame) {
    anim_evaluate_scene(s, frame);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    int k = shapekey_find(m, key);
    return k > 0 ? m->sk->keys[k].value : -1.0f;
}

static void test_mocap_rg4_face(const char* proj) {
    char root[1100], err[400];
    CHECK(mfc_root_for(proj, root, sizeof root, err, sizeof err) && !strcmp(root, proj), "rg4: a raiz do rosto é o projeto (sem grupo de pessoas)");
    MocapFaceCapture fc;
    bool ok = mfc_load(root, &fc, err, sizeof err);
    CHECK(ok && fc.people == 1 && fc.frames == 12 && fc.ids[0] == 1 && fc.identity && strstr(fc.identity, "tracking.npz") && fc.fps == 30,
          "rg4: face_capture.npz lido (%s; %d pessoas, %d quadros, identidade %s)", err, fc.people, fc.frames, fc.identity ? fc.identity : "-");
    if (!ok) return;
    int jaw = face_arkit_find("jawOpen"), c_jaw = -1;
    for (int c = 0; c < MFC_CHANNELS; c++)
        if (!strcmp(mfc_channel_name(c), "jawOpen")) c_jaw = c;
    CHECK(jaw >= 0 && c_jaw >= 0 && fc.arkit[c_jaw] == jaw, "rg4: canais do RGB MoCap ligados à ordem ARKit");
    // One Euro against its own
    TlNpz z;
    char path[1200];
    rg4_data(path, sizeof path, "face_capture.npz");
    ok = npz_read_file(path, &z, err, sizeof err);
    const TlNpy* want = ok ? npz_get(&z, "expected_smooth") : NULL;
    float* v = malloc((size_t)fc.frames * MFC_CHANNELS * sizeof(float));
    memcpy(v, fc.values, (size_t)fc.frames * MFC_CHANNELS * sizeof(float));
    mfc_smooth(v, fc.valid, fc.frames, fc.fps);
    double worst = 1e9;
    if (want && want->count == (size_t)fc.frames * MFC_CHANNELS) {
        worst = 0;
        for (size_t i = 0; i < want->count; i++) worst = fmax(worst, fabs(v[i] - want->data[i]));
    }
    CHECK(worst < 1e-5, "rg4: o One Euro igual ao do RGB MoCap (diferença máxima %.2g)", worst);
    free(v);
    npz_free(&z);
    // held frames
    int sample;
    int idx = mfc_resolve(&fc, 0, 0.0, 30.0, 5, &sample);
    CHECK(idx == 5 && sample == 4, "rg4: quadro sem rosto mantém o último (5 -> %d)", sample);
    mfc_resolve(&fc, 0, 0.0, 30.0, 0, &sample);
    CHECK(sample == -1, "rg4: antes do primeiro rosto não há valor");
    // the neutral face
    CHECK(!mfc_set_neutral(&fc, 1, 5, err, sizeof err) && err[0], "rg4: neutro num quadro mantido é recusado");
    CHECK(mfc_set_neutral(&fc, 1, 3, err, sizeof err) && mfc_neutral_frame(&fc, 1) == 3, "rg4: neutro no quadro 3 (%s)", err);
    char np[1200];
    snprintf(np, sizeof np, "%s/face_neutral.json", root);
    char* nj = rg4_read(np);
    JsonDoc jd;
    char jerr[128];
    ok = nj && json_parse(nj, strlen(nj), &jd, jerr, sizeof jerr);
    CHECK(ok && json_get_int(&jd.root, "version", 0) == 1 && !strcmp(json_get_str(&jd.root, "identity", ""), fc.identity) &&
              json_get_int(json_get(json_get(&jd.root, "people"), "1"), "frame", -1) == 3,
          "rg4: face_neutral.json como o dele (versão 1, identidade, pessoa 1 quadro 3)");
    if (ok) json_free(&jd);
    free(nj);
    // to shape keys: relative to the neutral, held values, nothing before the first face
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    const char* keys[] = { "jawOpen", "eyeBlinkLeft" };
    int o = rg4_face_mesh(&s, keys, 2);
    FaceAnim fa;
    ok = mfc_to_faceanim(&fc, proj, false, 1, &fa, err, sizeof err);
    CHECK(ok && fa.count == 12 && !fa.has[0] && fa.has[5] && fa.frame[5] == 5, "rg4: 12 linhas, a 1ª sem rosto, a 6ª mantida (%s)", err);
    float base = fc.values[3 * MFC_CHANNELS + c_jaw], raw = fc.values[4 * MFC_CHANNELS + c_jaw];
    float rel = (raw - base) / fmaxf(1.0f - base, 0.1f);
    rel = rel < 0 ? 0 : rel > 1 ? 1 : rel;
    CHECK(ok && fabsf(fa.value[5][jaw] - rel) < 1e-6f, "rg4: o quadro mantido leva o valor relativo ao neutro (%g x %g)", ok ? fa.value[5][jaw] : -1, rel);
    FaceAnimReport rep;
    ok = ok && faceanim_apply(&s, o, &fa, fa.fps, &rep, err, sizeof err);
    float k6 = rg4_key(&s, o, "jawOpen", 6.0f), k4 = rg4_key(&s, o, "jawOpen", 4.0f);
    CHECK(ok && rep.matched == 2 && rep.missing == 1 && fabsf(k6 - rel) < 1e-4f && fabsf(k4) < 1e-4f,
          "rg4: nas shape keys (quadro 6 = %g, quadro 4 = neutro %g; %d chaves, %d sem rosto): %s", k6, k4, rep.matched, rep.missing, err);
    faceanim_free(&fa);
    CHECK(mfc_reset_neutral(root, 1, err, sizeof err) && mfc_neutral_frame(&fc, 1) == -1, "rg4: redefinir o neutro");
    ok = mfc_to_faceanim(&fc, proj, true, 10, &fa, err, sizeof err);
    CHECK(ok && fa.frame[0] == 9 && fa.has[1], "rg4: suavizado, começando no quadro 10 da cena");
    faceanim_free(&fa);
    scene_clear(&s);
    mfc_free(&fc);
}

static void test_mocap_rg4_export(const char* proj) {
    MocapExportOptions o;
    mex_defaults(&o);
    o.rest_a = true, o.prepend_tpose = true, o.export_face = true, o.face_csv = true, o.smooth_face = true;
    snprintf(o.rig_name, sizeof o.rig_name, "Ator \"1\"");
    char req[1300], err[400], target[1200];
    const char* tmp = getenv("TEMP");
    snprintf(target, sizeof target, "%s/tlender_rg4/out/take.fbx", tmp ? tmp : ".");
    bool ok = mex_write_request(proj, "corrected_initial", target, &o, req, sizeof req, err, sizeof err);
    char* t = ok ? rg4_read(req) : NULL;
    JsonDoc d;
    char jerr[128];
    ok = t && json_parse(t, strlen(t), &d, jerr, sizeof jerr);
    const JsonValue* row = ok ? json_at(&d.root, 0) : NULL;
    CHECK(ok && json_len(&d.root) == 1 && row && strstr(json_get_str(row, "source", ""), "corrected_initial_rig-abc.bvh") &&
              !strcmp(json_get_str(row, "kind", ""), "corrected_initial") && !strcmp(json_get_str(row, "fbx_profile", ""), "generic") &&
              !strcmp(json_get_str(row, "fbx_rest_pose", ""), "a") && json_get_bool(row, "prepend_tpose", false) &&
              !strcmp(json_get_str(row, "face_format", ""), "livelink_csv") && json_get_bool(row, "smooth_face", false) &&
              !strcmp(json_get_str(row, "rig_name", ""), "Ator \"1\"") && strstr(req, ".fbx-export-") && !strcmp(mex_stage(&o), "save_fbx"),
          "rg4: pedido FBX como o da janela dele (%s)", err);
    if (ok) json_free(&d);
    free(t);
    mex_cleanup(req, target);
    int64_t sz, mt;
    CHECK(!tl_file_info(req, &sz, &mt), "rg4: o pedido sai depois");
    // the mannequin: its own rest, no reference frame, no rest pose key
    o.ue5 = true, o.ue5_quinn = true, o.ue5_in_place = true;
    ok = mex_write_request(proj, "corrected_initial", target, &o, req, sizeof req, err, sizeof err);
    t = ok ? rg4_read(req) : NULL;
    ok = t && json_parse(t, strlen(t), &d, jerr, sizeof jerr);
    row = ok ? json_at(&d.root, 0) : NULL;
    CHECK(ok && !strcmp(json_get_str(row, "fbx_profile", ""), "ue5_mannequin") && !strcmp(json_get_str(row, "ue5_target", ""), "quinn") &&
              json_get_bool(row, "ue5_in_place", false) && !json_get(row, "fbx_rest_pose") && !json_get_bool(row, "prepend_tpose", true) &&
              !json_get_bool(row, "place_at_origin", true),
          "rg4: pedido do manequim UE5 (Quinn, no lugar, sem repouso nem referência)");
    if (ok) json_free(&d);
    free(t);
    mex_cleanup(req, target);
    // BVH Biped
    mex_defaults(&o);
    o.bvh = o.biped = true;
    CHECK(!mex_write_request(proj, "corrected_initial", target, &o, req, sizeof req, err, sizeof err) && err[0], "rg4: BVH com destino .fbx recusado");
    snprintf(target, sizeof target, "%s/tlender_rg4/out/take.BVH", tmp ? tmp : ".");
    ok = mex_write_request(proj, "corrected_initial", target, &o, req, sizeof req, err, sizeof err);
    t = ok ? rg4_read(req) : NULL;
    ok = t && json_parse(t, strlen(t), &d, jerr, sizeof jerr);
    row = ok ? json_at(&d.root, 0) : NULL;
    CHECK(ok && !strcmp(json_get_str(row, "bvh_profile", ""), "biped") && !json_get(row, "fbx_profile") && !strcmp(mex_stage(&o), "copy_bvh"),
          "rg4: pedido BVH Biped (copy_bvh)");
    if (ok) json_free(&d);
    free(t);
    mex_cleanup(req, target);
    CHECK(!mex_write_request(proj, "initial", target, &o, req, sizeof req, err, sizeof err) && err[0], "rg4: resultado sem rig recusado (%s)", err);
}

// --- With the real project ----------------------------------------------------------------------------------------------
static bool rg4_wait(MocapSession* ms, double limit) {
    double t0 = tl_time_seconds();
    char last[64] = "";
    while (ms_busy(ms) && tl_time_seconds() - t0 < limit) {
        ms_poll(ms);
        if (strcmp(last, ms->stage)) snprintf(last, sizeof last, "%s", ms->stage), printf("    etapa %s (%.0f s)\n", last, tl_time_seconds() - t0);
        tl_sleep_seconds(0.05);
    }
    if (ms_busy(ms)) ms_cancel(ms);
    if (ms->state != MS_DONE) printf("    %s\n%s\n", ms->status, ms->console);
    return ms->state == MS_DONE;
}

static void test_mocap_rg4_real(const char* project) {
    static MocapSession ms;
    char source[1024], err[600], out[2048];
    if (!rg4_source(source, sizeof source)) {
        printf("    (sem instalação do RGB MoCap)\n");
        return;
    }
    ms_init(&ms);
    bool ok = ms_open_engine(&ms, source, NULL);
    CHECK(ok, "rg4 real: motor aberto (%s)", ms.status);
    if (!ok) return;
    snprintf(ms.project, sizeof ms.project, "%s", project);
    snprintf(ms.kind, sizeof ms.kind, "corrected_initial");
    // 1. edit a contact, Apply Correction
    static MocapContacts c;
    mct_init(&c);
    ok = mct_load(&c, project, "corrected_initial", err, sizeof err);
    char tr[512];
    rg4_print_track(&c, 1, tr, sizeof tr);
    CHECK(ok && c.frames > 10, "rg4 real: contatos do projeto (%d quadros; pé D %s) %s", c.frames, tr, err);
    if (!ok) return;
    int t = c.ranges[1].n ? 1 : 0;
    McRange before = c.ranges[t].r[0], after = before;
    after.end = before.end - (before.end - before.start) / 2; // half of the first lock
    ok = mct_change(&c, t, 0, &before, &after) && mct_save(&c, true, err, sizeof err);
    char rev[64];
    snprintf(rev, sizeof rev, "%s", c.revision);
    CHECK(ok, "rg4 real: trava %d..%d -> %d..%d gravada (%s)", before.start, before.end, after.start, after.end, err);
    ok = rg4_python_read(project, "initial", out, sizeof out);
    CHECK(ok && strstr(out, rev), "rg4 real: o leitor do RGB MoCap aceita a edição (%.200s)", out);
    double t0 = tl_time_seconds();
    ok = ms_apply_correction(&ms) && rg4_wait(&ms, 1800);
    char cp[1300];
    snprintf(cp, sizeof cp, "%s/corrected_initial_correction.json", project);
    char* rep = rg4_read(cp);
    CHECK(ok && rep && strstr(rep, rev), "rg4 real: Aplicar correção usou a edição (contact_revision %s, %.0f s)", rev, tl_time_seconds() - t0);
    printf("    medido: trava %d..%d -> %d..%d, Aplicar correção em %.1f s\n", before.start, before.end, after.start, after.end, tl_time_seconds() - t0);
    free(rep);
    static MocapContacts d;
    mct_init(&d);
    ok = mct_load(&d, project, "corrected_initial", err, sizeof err);
    bool same = ok && d.manual && d.ranges[t].n > 0 && d.ranges[t].r[0].start == after.start && d.ranges[t].r[0].end == after.end;
    CHECK(same, "rg4 real: depois da correção as trilhas mostram a edição");
    // the motion changed where the lock was cut
    MocapRigMotion m;
    ok = mocap_rig_motion_load(project, "corrected_initial", &m, err, sizeof err);
    CHECK(ok && m.frames == c.frames, "rg4 real: o rig refeito (%d quadros) %s", ok ? m.frames : 0, err);
    if (ok) mocap_rig_motion_free(&m);
    // back to automatic (the project stays as it was)
    mct_save(&d, false, err, sizeof err);
    ok = ms_apply_correction(&ms) && rg4_wait(&ms, 1800);
    CHECK(ok, "rg4 real: de volta ao automático e corrigido de novo");
    // 2. the face
    static MocapTask task;
    memset(&task, 0, sizeof task);
    char root[1100];
    mfc_root_for(project, root, sizeof root, err, sizeof err);
    const char* fargs[] = { "--project", root };
    t0 = tl_time_seconds();
    MtState st = mtask_run(&task, &ms.eng, NULL, 0, "face_track", fargs, 2, 1800);
    CHECK(st == MT_DONE, "rg4 real: Rastrear rosto (%.0f s): %s", tl_time_seconds() - t0, task.status);
    printf("    medido: Rastrear rosto em %.1f s\n", tl_time_seconds() - t0);
    if (st != MT_DONE) printf("%s\n", task.console);
    MocapFaceCapture fc;
    ok = mfc_load(root, &fc, err, sizeof err);
    int tracked = 0;
    for (int i = 0; ok && i < fc.frames; i++) tracked += fc.valid[i];
    CHECK(ok && fc.frames == c.frames && tracked > fc.frames / 2, "rg4 real: rosto em %d de %d quadros %s", tracked, ok ? fc.frames : 0, err);
    printf("    medido: rosto em %d de %d quadros\n", tracked, ok ? fc.frames : 0);
    if (ok) {
        Scene s;
        memset(&s, 0, sizeof s);
        scene_init_empty(&s);
        const char* keys[] = { "jawOpen", "eyeBlinkLeft", "mouthSmileLeft" };
        int o = rg4_face_mesh(&s, keys, 3);
        FaceAnim fa;
        FaceAnimReport fr;
        ok = mfc_to_faceanim(&fc, project, true, 1, &fa, err, sizeof err) && faceanim_apply(&s, o, &fa, fa.fps, &fr, err, sizeof err);
        float lo = 1, hi = 0;
        for (int f = 1; ok && f <= fa.count; f += 3) {
            float k = rg4_key(&s, o, "jawOpen", (float)f);
            lo = fminf(lo, k), hi = fmaxf(hi, k);
        }
        printf("    medido: jawOpen %.3f..%.3f\n", lo, hi);
        CHECK(ok && fr.matched == 3 && hi > lo, "rg4 real: rosto nas shape keys (jawOpen %.3f..%.3f, %d quadros) %s", lo, hi, fr.frames, err);
        if (ok) faceanim_free(&fa);
        scene_clear(&s);
        mfc_free(&fc);
    }
    // 3. export FBX and BVH with the face, then the FBX back into Tlender
    const char* tmp = getenv("TEMP");
    char dir[1100], fbx[1200], bvh[1200], req[1300];
    snprintf(dir, sizeof dir, "%s/tlender_rg4/out", tmp ? tmp : ".");
    tl_make_dirs(dir);
    snprintf(fbx, sizeof fbx, "%s/todos_rg4.fbx", dir);
    snprintf(bvh, sizeof bvh, "%s/todos_rg4.bvh", dir);
    char face_txt[1300];
    snprintf(face_txt, sizeof face_txt, "%s/todos_rg4_face.txt", dir);
    tl_remove_file(fbx), tl_remove_file(bvh), tl_remove_file(face_txt);
    MocapExportOptions o;
    mex_defaults(&o);
    o.export_face = true;
    ok = mex_write_request(project, "corrected_initial", fbx, &o, req, sizeof req, err, sizeof err);
    const char* eargs[] = { "--project", project, "--output", req };
    t0 = tl_time_seconds();
    st = ok ? mtask_run(&task, &ms.eng, NULL, 0, mex_stage(&o), eargs, 4, 900) : MT_FAILED;
    mex_cleanup(req, fbx);
    printf("    medido: FBX (com o rosto) em %.1f s\n", tl_time_seconds() - t0);
    int64_t sz = 0, mt;
    CHECK(st == MT_DONE && tl_file_info(fbx, &sz, &mt) && sz > 1000, "rg4 real: FBX exportado (%lld bytes): %s %s", (long long)sz, task.status, err);
    if (st != MT_DONE) printf("%s\n", task.console);
    FaceAnim side;
    ok = faceanim_load(face_txt, &side, err, sizeof err);
    CHECK(ok && side.count == c.frames, "rg4 real: o rosto ao lado do FBX (%d linhas) %s", ok ? side.count : 0, err);
    if (ok) faceanim_free(&side);
    mex_defaults(&o);
    o.bvh = true;
    ok = mex_write_request(project, "corrected_initial", bvh, &o, req, sizeof req, err, sizeof err);
    t0 = tl_time_seconds();
    st = ok ? mtask_run(&task, &ms.eng, NULL, 0, mex_stage(&o), eargs, 4, 900) : MT_FAILED;
    mex_cleanup(req, bvh);
    printf("    medido: BVH em %.1f s\n", tl_time_seconds() - t0);
    char* b = rg4_read(bvh);
    char frames_line[64];
    snprintf(frames_line, sizeof frames_line, "Frames: %d", c.frames);
    CHECK(st == MT_DONE && b && !strncmp(b, "HIERARCHY", 9) && strstr(b, frames_line), "rg4 real: BVH exportado (%s) %s", frames_line, task.status);
    free(b);
    // the FBX back (RG6) against the rig the project has
    Scene s;
    memset(&s, 0, sizeof s);
    scene_init_empty(&s);
    IoImportOptions iopt;
    io_format_defaults(&g_io_fbx, &iopt, NULL);
    IoReport irep;
    ok = fbx_import_file(&s, fbx, &iopt, &irep, err, sizeof err) && mocap_rig_motion_load(project, "corrected_initial", &m, err, sizeof err);
    int arm = -1;
    for (int i = 0; ok && i < s.object_count; i++)
        if (s.objects[i].type == OBJ_ARMATURE) arm = i;
    double worst = 0;
    int missing = 0;
    if (ok && arm >= 0) {
        Armature* a = object_armature(&s, &s.objects[arm]);
        for (int f = 0; f < m.frames; f++) {
            anim_evaluate_scene(&s, (float)(s.frame_start + f));
            scene_update_world(&s);
            mat4 om = object_matrix(&s.objects[arm]);
            for (int j = 0; j < m.bones; j++) {
                int bi = armature_find_bone(a, m.names[j]);
                if (bi < 0) {
                    missing += f == 0;
                    continue;
                }
                mat4 w = mat4_mul(om, a->bones[bi].pose);
                float want[16];
                mocap_rig_motion_bone_world(&m, f, j, want);
                double dx = w.m[12] - want[12], dy = w.m[13] - want[13], dz = w.m[14] - want[14];
                worst = fmax(worst, sqrt(dx * dx + dy * dy + dz * dz) * 1000.0);
            }
        }
    }
    printf("    medido: FBX %lld bytes; reimportado: pior junta %.4f mm em %d quadros x %d ossos\n", (long long)sz, worst, ok ? m.frames : 0, ok ? m.bones : 0);
    CHECK(ok && arm >= 0 && !missing && worst < 0.1, "rg4 real: o FBX exportado reimporta igual (pior junta %.4f mm, %d ossos faltando) %s", worst, missing, err);
    if (ok) mocap_rig_motion_free(&m);
    scene_clear(&s);
    mct_free(&c);
    mct_free(&d);
    ms_free(&ms);
}

static void test_mocap_rg4(int argc, char** argv) {
    char proj[1100];
    bool ok = rg4_project(proj, sizeof proj);
    CHECK(ok, "rg4: projeto de teste montado em %s", proj);
    if (!ok) return;
    test_mocap_rg4_contacts(proj);
    test_mocap_rg4_face(proj);
    test_mocap_rg4_export(proj);
    if (argc > 2 && !strcmp(argv[2], "real")) {
        const char* p = argc > 3 ? argv[3] : getenv("TLENDER_RG_SOURCE"); // <engine folder>/projects/<name>/exmr
        if (p && p[0]) test_mocap_rg4_real(p);
        else CHECK(false, "rg4 real: falta o projeto (argumento ou TLENDER_RG_SOURCE)");
    }
}
