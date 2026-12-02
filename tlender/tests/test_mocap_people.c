// RG4: Find person and several people on the Mocap tab (mocap_people.h): `tlender_tests mocap-people`.
// Without an installation: the queue Find person builds (Standard, SAM 3.1, the group's cached detection), the list read
// from people.json, the person jobs, queue_groups.grouped_jobs (batches, phases, the request files), the takes of the
// events (and of people.json when the event is cut), the rig and scene steps, where the takes stand. With
// TLENDER_MOCAP_PEOPLE_VIDEO (or TLENDER_MOCAP_SESSION_VIDEO) and an installation: Find person, the list edited, the
// checked people reconstructed with ExMR end to end, each take in the scene where RGB MoCap places it, Apply Correction.
#include "mocap_engine_scene.h"
#include "mocap_people.h"
#include "mocap_session.h"

static bool mpt_arg(const MsJob* j, const char* a, const char* v) {
    for (int i = 0; i + 1 < j->nargs; i++)
        if (!strcmp(j->args[i], a) && (!v || !strcmp(j->args[i + 1], v))) return true;
    return false;
}
static const char* mpt_val(const MsJob* j, const char* a) {
    for (int i = 0; i + 1 < j->nargs; i++)
        if (!strcmp(j->args[i], a)) return j->args[i + 1];
    return "";
}

static void mpt_write(const char* path, const char* text) {
    FILE* f = tl_fopen(path, "wb");
    if (f) fputs(text, f), fclose(f);
}

// A group as person_tracking.discover leaves it: two people, the second with a take
static void mpt_group(const char* root) {
    char p[1200];
    static const char* const old[] = { "people/g1/person_0001/takes/000000030_000000150/corrected_initial_mixamo.json",
                                       "people/g1/person_0002/takes/000000030_000000150/corrected_initial_mixamo.json",
                                       "tlender_people_scene.json" };
    for (int i = 0; i < 3; i++) snprintf(p, sizeof p, "%s/%s", root, old[i]), tl_remove_file(p); // a run before this one
    snprintf(p, sizeof p, "%s/people/g1/person_0001", root), tl_make_dirs(p);
    snprintf(p, sizeof p, "%s/people/g1/person_0002/takes/000000030_000000150", root), tl_make_dirs(p);
    snprintf(p, sizeof p, "%s/project.json", root);
    mpt_write(p, "{\"version\": 1, \"start\": 1.0, \"end\": 7.0, \"fps\": 30, \"frames\": 180, \"width\": 1920, \"height\": 540, "
                 "\"pipeline\": {\"model\": \"exmr\"}}");
    snprintf(p, sizeof p, "%s/people.json", root);
    mpt_write(p, "{\n  \"version\": 1,\n  \"input\": [3513869, 1795191930649745700],\n  \"people\": [\n"
                 "    {\"id\": 1, \"name\": \"Person 1\", \"color\": \"#b5b5b5\", \"checked\": true, \"first\": 0, \"last\": 180, "
                 "\"observations\": 180, \"preview\": \"people/g1/person_0001\", \"takes\": []},\n"
                 "    {\"id\": 2, \"name\": \"Ana\", \"color\": \"#7569db\", \"checked\": false, \"first\": 10, \"last\": 170, "
                 "\"observations\": 150, \"preview\": \"people/g1/person_0002\", \"takes\": [{\"project\": "
                 "\"people/g1/person_0002/takes/000000030_000000150\", \"first\": 30, \"end\": 150}]}\n  ],\n"
                 "  \"observations\": \"people/g1/observations.sqlite\", \"active\": 1, \"method\": \"BoT-SORT + OSNet x0.25 MSMT17\"\n}");
}

static void mpt_event(MocapEvent* ev, MocapEventKind kind, const char* type, const char* stage, const char* json) {
    memset(ev, 0, sizeof *ev);
    ev->kind = kind;
    snprintf(ev->type, sizeof ev->type, "%s", type);
    snprintf(ev->stage, sizeof ev->stage, "%s", stage);
    snprintf(ev->json, sizeof ev->json, "%s", json);
}

static void test_mocap_people_group(void) {
    // queue_groups.grouped_jobs, as RGB MoCap groups the stages of the takes
    char st[16][48];
    int of[16];
    MspGroupJob g[16];
    const char* ex[] = { "exmr_preprocess", "exmr_features", "exmr" };
    int n = 0;
    for (int t = 0; t < 2; t++)
        for (int s = 0; s < 3; s++) snprintf(st[n], 48, "%s", ex[s]), of[n++] = t;
    int ng = msp_group((const char(*)[48])st, of, n, 2, g, 16);
    CHECK(ng == 1 && !strcmp(g[0].stage, "exmr_batch") && !strcmp(g[0].phase, "all") && g[0].nitems == 2 && g[0].items[0] == 0 &&
              g[0].items[1] == 1,
          "pessoas: ExMR de 2 takes = um exmr_batch 'all' com os dois (%d)", ng);
    n = 0;
    for (int s = 0; s < 3; s++) snprintf(st[n], 48, "%s", ex[s]), of[n++] = 0;
    ng = msp_group((const char(*)[48])st, of, n, 1, g, 16);
    CHECK(ng == 1 && !strcmp(g[0].stage, "exmr_batch") && g[0].nitems == 1, "pessoas: ExMR de 1 take também em lote");
    const char* fl[] = { "flow_camera", "flow_features", "flowhmr" };
    n = 0;
    for (int t = 0; t < 2; t++)
        for (int s = 0; s < 3; s++) snprintf(st[n], 48, "%s", fl[s]), of[n++] = t;
    ng = msp_group((const char(*)[48])st, of, n, 2, g, 16);
    CHECK(ng == 4 && !strcmp(g[0].stage, "flow_camera") && !g[0].phase[0] && g[0].items[0] == 0 && !strcmp(g[1].stage, "flow_camera") &&
              g[1].items[0] == 1 && !strcmp(g[2].stage, "flow_batch") && !strcmp(g[2].phase, "flow_features") && g[2].nitems == 2 &&
              !strcmp(g[3].phase, "flowhmr") && g[3].nitems == 2,
          "pessoas: FlowHMR de 2 takes: flow_camera de cada, flow_batch flow_features, flow_batch flowhmr (%d)", ng);
    n = 0;
    for (int s = 0; s < 3; s++) snprintf(st[n], 48, "%s", fl[s]), of[n++] = 0;
    ng = msp_group((const char(*)[48])st, of, n, 1, g, 16);
    CHECK(ng == 2 && !strcmp(g[0].stage, "flow_camera") && !strcmp(g[1].stage, "flow_batch") && !strcmp(g[1].phase, "all"),
          "pessoas: FlowHMR de 1 take: flow_camera e flow_batch 'all'");
    n = 0;
    snprintf(st[n], 48, "gvhmr"), of[n++] = 0;
    snprintf(st[n], 48, "gvhmr"), of[n++] = 1;
    ng = msp_group((const char(*)[48])st, of, n, 2, g, 16);
    CHECK(ng == 1 && !strcmp(g[0].stage, "gvhmr_batch") && !strcmp(g[0].phase, "all") && g[0].nitems == 2, "pessoas: GVHMR de 2 takes em gvhmr_batch");
    ng = msp_group((const char(*)[48])st, of, 1, 1, g, 16);
    CHECK(ng == 1 && !strcmp(g[0].stage, "gvhmr") && !g[0].phase[0], "pessoas: GVHMR de 1 take sozinho");
    const char* projects[] = { "C:/p/a \"x\"", "C:/p/b" };
    char* req = msp_request_json("C:/p", "all", projects, 2, "corrected_initial");
    JsonDoc d;
    char err[128];
    bool ok = req && json_parse(req, strlen(req), &d, err, sizeof err);
    CHECK(ok && json_get_int(&d.root, "version", 0) == 1 && !strcmp(json_get_str(&d.root, "root", ""), "C:/p") &&
              !strcmp(json_get_str(&d.root, "phase", ""), "all") && json_len(json_get(&d.root, "jobs")) == 2 &&
              !strcmp(json_get_str(json_at(json_get(&d.root, "jobs"), 0), "project", ""), "C:/p/a \"x\"") &&
              !strcmp(json_get_str(json_at(json_get(&d.root, "jobs"), 1), "result", ""), "corrected_initial") &&
              !json_get_bool(json_at(json_get(&d.root, "jobs"), 1), "force", true),
          "pessoas: pedido do lote como o queue_groups.write_request");
    if (ok) json_free(&d);
    free(req);
}

static void test_mocap_people_queue(void) {
    char tmp[1024], root[1100], home[1100];
    snprintf(tmp, sizeof tmp, "%s", getenv("TEMP") ? getenv("TEMP") : ".");
    for (char* c = tmp; *c; c++)
        if (*c == '\\') *c = '/';
    snprintf(root, sizeof root, "%s/tlender_mocap_people/v_0_project/exmr", tmp);
    snprintf(home, sizeof home, "%s/tlender_mocap_people/home", tmp);
    tl_make_dirs(root), tl_make_dirs(home);
    mpt_group(root);
    static MocapSession ms;
    ms_init(&ms);
    snprintf(ms.eng.home, sizeof ms.eng.home, "%s", home);
    ms_set_video(&ms, "C:/v/duas pessoas.mp4", 1.0, 5.0);
    // Find person with no group yet: prepare without a result, then people on the prepared project
    CHECK(msp_build_find(&ms) && ms.njobs == 2 && !strcmp(ms.jobs[0].stage, "prepare") && !strcmp(ms.jobs[1].stage, "people") &&
              ms.jobs[1].with_project && !mpt_arg(&ms.jobs[0], "--result", NULL) && mpt_arg(&ms.jobs[0], "--motion-tool", "exmr") &&
              mpt_arg(&ms.jobs[0], "--video", "C:/v/duas pessoas.mp4") && mpt_arg(&ms.jobs[0], "--end", NULL),
          "pessoas: Achar pessoas = prepare (sem --result) + people --project");
    char e[512];
    bool ok = msp_load(&ms, root, e, sizeof e);
    MsPeople* p = ms.people;
    CHECK(ok && p->count == 2 && p->people[1].id == 2 && !strcmp(p->people[1].name, "Ana") && !strcmp(p->people[1].color, "#7569db") &&
              !p->people[1].checked && p->people[0].checked && p->people[1].ntakes == 1 && p->people[1].takes[0].first == 30 &&
              p->people[1].takes[0].end == 150 && strstr(p->people[1].takes[0].project, "takes/000000030_000000150") &&
              fabs(p->start - 1.0) < 1e-9 && fabs(p->end - 7.0) < 1e-9 && p->fps == 30 && p->width == 1920 && !strcmp(p->model, "exmr"),
          "pessoas: a lista lida do people.json (%s)", e);
    CHECK(msp_active(&ms), "pessoas: grupo ativo com o mesmo modelo");
    snprintf(ms.set.model, sizeof ms.set.model, "flowhmr");
    CHECK(!msp_active(&ms), "pessoas: outro modelo: o grupo não vale (achar de novo)");
    snprintf(ms.set.model, sizeof ms.set.model, "exmr");
    // the group's own trim: the detection is reused (people --project <root>)
    ms_set_video(&ms, "C:/v/duas pessoas.mp4", 1.0, 7.0);
    CHECK(msp_build_find(&ms) && ms.njobs == 1 && !strcmp(ms.jobs[0].stage, "people") && mpt_arg(&ms.jobs[0], "--project", root) &&
              !ms.jobs[0].with_project,
          "pessoas: o corte do grupo: só people --project <raiz>");
    // SAM 3.1 with a prompt and two clicks
    p->sam31 = true, p->npoints = 2, p->mark_time = 2.5;
    p->points[0][0] = 0.25f, p->points[0][1] = 0.5f, p->points[1][0] = 0.75f, p->points[1][1] = 0.5f;
    snprintf(p->prompt, sizeof p->prompt, "dancer");
    ms_set_video(&ms, "C:/v/duas pessoas.mp4", 0.0, 4.0);
    ok = msp_build_find(&ms) && ms.njobs == 2 && !strcmp(ms.jobs[1].stage, "sam31_people");
    JsonDoc d;
    char jerr[64];
    ok = ok && json_parse(mpt_val(&ms.jobs[1], "--sam31-options"), strlen(mpt_val(&ms.jobs[1], "--sam31-options")), &d, jerr, sizeof jerr);
    CHECK(ok && !strcmp(json_get_str(&d.root, "prompt", ""), "dancer") && fabs(json_get_num(&d.root, "time", 0) - 2.5) < 1e-6 &&
              json_len(json_get(&d.root, "points")) == 2 && fabs(json_num(json_at(json_at(json_get(&d.root, "points"), 1), 0), 0) - 0.75) < 1e-6,
          "pessoas: SAM 3.1: sam31_people --sam31-options {prompt, time, points}");
    if (ok) json_free(&d);
    p->sam31 = false, p->npoints = 0;
    char why[256];
    CHECK(!msp_sam31_ready(&ms, why, sizeof why) && why[0], "pessoas: SAM 3.1 sem runtime: indisponível com o motivo");

    // Reconstruct 3D with the group: options, then a person job per checked person (people_ui.input_person_jobs)
    msp_set_checked(&ms, 2, true);
    CHECK(p->people[1].checked && strstr(p->edit_patch, "\"id\":2") && strstr(p->edit_patch, "\"checked\":true"),
          "pessoas: marcar grava o pedido de edição do people.json");
    p->edit_patch[0] = 0;
    ms_set_video(&ms, "C:/v/duas pessoas.mp4", 2.0, 6.0);
    ms.set.auto_floor = false, ms.set.floor = 0.25f;
    ok = msp_build_reconstruct(&ms);
    CHECK(ok && ms.njobs == 3 && !strcmp(ms.jobs[0].stage, "@people") && !strcmp(ms.jobs[0].args[0], "options") &&
              strstr(ms.jobs[0].args[2], "\"exmr_options\":{\"static_camera\":true,\"smoothing\":\"global\"}") &&
              strstr(ms.jobs[0].args[2], "\"floor\":{") && !strcmp(ms.jobs[1].stage, "person") && !strcmp(ms.jobs[2].stage, "person"),
          "pessoas: Reconstruir: opções do ExMR e o chão no grupo, depois um person por pessoa marcada (%d)", ms.njobs);
    const MsJob* j = &ms.jobs[2];
    CHECK(mpt_arg(j, "--project", root) && mpt_arg(j, "--person-id", "2") && mpt_arg(j, "--first-frame", "30") &&
              mpt_arg(j, "--end-frame", "150") && mpt_arg(j, "--result", "corrected_initial") && mpt_arg(j, "--correction-preset", "normal") &&
              mpt_arg(j, "--correction-mode", "flat") && mpt_arg(j, "--foot-lock", "1") && mpt_arg(j, "--hand-lock", "0") &&
              mpt_arg(j, "--pelvis-offset", "0") && mpt_arg(j, "--floor", "0.25"),
          "pessoas: person --project <raiz> --person-id --first-frame/--end-frame no corte (2..6 s = 30..150) e a correção");
    ms.set.auto_floor = true;
    // the run as the worker tells it: the first person, then the second (its event cut: takes from people.json)
    ms.head = 2; // the options job and the first person ran
    char ev_json[2048], t1[1200], t2[1200];
    snprintf(t1, sizeof t1, "%s\\people\\g1\\person_0001\\takes\\000000030_000000150", root);
    snprintf(t2, sizeof t2, "%s/people/g1/person_0002/takes/000000030_000000150", root);
    char esc[1300];
    size_t l = 0;
    for (const char* c = t1; *c && l + 3 < sizeof esc; c++) {
        if (*c == '\\') esc[l++] = '\\';
        esc[l++] = *c;
    }
    esc[l] = 0;
    snprintf(ev_json, sizeof ev_json, "{\"type\": \"person_prepared\", \"project\": \"x\", \"person_id\": 1, \"projects\": [\"%s\"], \"result\": \"corrected_initial\"}", esc);
    MocapEvent ev;
    mpt_event(&ev, MEV_OTHER, "person_prepared", "", ev_json);
    msp_on_event(&ms, &ev);
    mpt_event(&ev, MEV_COMPLETE, "complete", "person", "{}");
    msp_on_event(&ms, &ev); // a person job is still queued: nothing grouped yet
    CHECK(p->nrun == 1 && ms.njobs == 3 && !strcmp(p->run[0], t1), "pessoas: person_prepared guarda o take; espera o último person");
    ms.head = 3;
    mpt_event(&ev, MEV_OTHER, "person_prepared", "", "{\"type\": \"person_prepared\", \"project\": \"cut..., \"person_id\": 2, \"projects\": [\"E:\\\\very");
    msp_on_event(&ms, &ev);
    mpt_event(&ev, MEV_COMPLETE, "complete", "person", "{}");
    msp_on_event(&ms, &ev);
    CHECK(p->nrun == 2 && strstr(p->run[1], "person_0002/takes/000000030_000000150"), "pessoas: evento cortado: o take vem do people.json");
    // grouped: one exmr_batch for both takes (its request written now), then correct + export of each take
    const char* want[] = { "exmr_batch", "correct", "export", "correct", "export" };
    bool order = ms.njobs == 5 && ms.head == 0;
    for (int i = 0; order && i < 5; i++) order = !strcmp(ms.jobs[i].stage, want[i]);
    CHECK(order, "pessoas: depois do último person: exmr_batch, correct/export de cada take (%d jobs)", ms.njobs);
    const char* reqp = mpt_val(&ms.jobs[0], "--request");
    size_t rl = 0;
    char* text = NULL;
    if (reqp[0]) {
        FILE* f = tl_fopen(reqp, "rb");
        if (f) {
            text = (char*)calloc(1, 65536);
            rl = fread(text, 1, 65535, f);
            fclose(f);
        }
    }
    ok = text && rl && json_parse(text, rl, &d, jerr, sizeof jerr);
    CHECK(ok && strstr(reqp, "cache/worker_jobs") && !strcmp(json_get_str(&d.root, "phase", ""), "all") &&
              !strcmp(json_get_str(&d.root, "root", ""), root) && json_len(json_get(&d.root, "jobs")) == 2 &&
              !strcmp(json_get_str(json_at(json_get(&d.root, "jobs"), 0), "project", ""), t1) &&
              mpt_arg(&ms.jobs[0], "--project", t1),
          "pessoas: pedido do lote em <home>/cache/worker_jobs com os 2 takes (%s)", reqp);
    if (ok) json_free(&d);
    free(text);
    CHECK(mpt_arg(&ms.jobs[1], "--project", t1) && mpt_arg(&ms.jobs[1], "--result", "corrected_initial") && mpt_arg(&ms.jobs[3], "--project", p->run[1]),
          "pessoas: correct/export com --project do take e --result");
    // the queue ends: rig for the takes without <K>_mixamo.json, then the shared scene, then the takes placed
    ms.head = ms.njobs;
    int r = msp_queue_end(&ms);
    CHECK(r == 1 && ms.njobs == 2 && !strcmp(ms.jobs[0].stage, "rig") && mpt_arg(&ms.jobs[1], "--project", p->run[1]), "pessoas: rig dos takes sem o resultado");
    char mix[1300];
    snprintf(mix, sizeof mix, "%s/corrected_initial_mixamo.json", t2), mpt_write(mix, "{}");
    tl_make_dirs(t1); // the event's path (with backslashes) is the same folder
    snprintf(mix, sizeof mix, "%s/people/g1/person_0001/takes/000000030_000000150/corrected_initial_mixamo.json", root), mpt_write(mix, "{}");
    ms.head = ms.njobs;
    r = msp_queue_end(&ms);
    CHECK(r == 1 && ms.njobs == 1 && !strcmp(ms.jobs[0].stage, "@people") && !strcmp(ms.jobs[0].args[0], "scene") &&
              !strcmp(ms.jobs[0].args[2], "corrected_initial"),
          "pessoas: depois a cena comum (@people scene <raiz> <tipo>)");
    char scene[1300];
    snprintf(scene, sizeof scene, "%s/tlender_people_scene.json", root);
    char body[4096];
    snprintf(body, sizeof body,
             "{\"version\": 1, \"kind\": \"corrected_initial\", \"takes\": [{\"person\": 2, \"project\": \"%s\", \"first\": 30, \"end\": 150, "
             "\"transform\": [[1, 0, 0, 0.5], [0, 1, 0, 0], [0, 0, 1, -2], [0, 0, 0, 1]], \"error\": null}]}",
             "E:/elsewhere/v_0_project/exmr/people/g1/person_0002/takes/000000030_000000150");
    mpt_write(scene, body);
    ms.head = ms.njobs;
    r = msp_queue_end(&ms);
    const MspPlaced* a = p->nplaced == 2 ? &p->placed[0] : NULL;
    const MspPlaced* b = p->nplaced == 2 ? &p->placed[1] : NULL;
    CHECK(r == 0 && a && b && !a->placed && a->first == 30 && a->end == 150 && b->placed && b->person == 2 && !strcmp(b->name, "Ana") &&
              fabsf(b->transform[3] - 0.5f) < 1e-6f && fabsf(b->transform[11] + 2.0f) < 1e-6f,
          "pessoas: os takes lidos da cena comum (um sem posição fica onde o modelo pôs)");
    msp_run_ended(&ms, true);
    CHECK(p->finished == MSP_RECONSTRUCT && p->mode == MSP_NONE && strstr(ms.status, "2"), "pessoas: fim da reconstrução (%s)", ms.status);
    ms_free(&ms);
}

// --- The real thing -----------------------------------------------------------------------------------------------------
static bool mpt_run(MocapSession* ms, double limit) {
    double t0 = tl_time_seconds();
    char last[64] = "";
    while (ms_busy(ms) && tl_time_seconds() - t0 < limit) {
        ms_poll(ms);
        if (strcmp(last, ms->stage)) {
            snprintf(last, sizeof last, "%s", ms->stage);
            printf("  pessoas: %s (%.0f s)\n", last, tl_time_seconds() - t0);
        }
        tl_sleep_seconds(0.05);
    }
    if (ms_busy(ms)) ms_cancel(ms);
    return ms->state == MS_DONE;
}

static void test_mocap_people_real(void) {
    const char* video = getenv("TLENDER_MOCAP_PEOPLE_VIDEO");
    if (!video || !video[0]) video = getenv("TLENDER_MOCAP_SESSION_VIDEO");
    char source[1024];
    tl_test_mocap_source(source, sizeof source);
    if (!video || !video[0] || !mocap_engine_is_install(source)) {
        printf("  (pessoas: sem TLENDER_MOCAP_PEOPLE_VIDEO ou sem instalação: a reconstrução de verdade foi pulada)\n");
        return;
    }
    static MocapSession ms;
    ms_init(&ms);
    bool ok = ms_open_engine(&ms, source, getenv("TLENDER_MOCAP_HOME"));
    CHECK(ok, "pessoas: motor aberto (%s)", ms.status);
    if (!ok) return;
    const char* end = getenv("TLENDER_MOCAP_SESSION_END");
    ms_set_video(&ms, video, 0, end ? atof(end) : 4.0);
    double t0 = tl_time_seconds();
    ok = msp_find(&ms) && mpt_run(&ms, 1800);
    MsPeople* p = ms.people;
    CHECK(ok && p->loaded && p->count >= 2 && p->finished == MSP_FIND, "pessoas: Achar pessoas: %d pessoa(s) em %.0f s (%s)", p ? p->count : 0,
          tl_time_seconds() - t0, ms.status);
    if (!ok || p->count < 2) {
        printf("%s\n", ms.console);
        ms_free(&ms);
        return;
    }
    // the list edited as the window does: the second person checked and renamed, written by RGB MoCap's own code
    msp_set_checked(&ms, p->people[1].id, true);
    msp_rename(&ms, p->people[1].id, "Segunda Pessoa");
    msp_flush_edits(&ms);
    char root[MSP_PATH], e[512];
    snprintf(root, sizeof root, "%s", p->root);
    p->people[1].checked = false, p->people[1].name[0] = 0;
    ok = msp_load(&ms, root, e, sizeof e);
    CHECK(ok && p->people[1].checked && !strcmp(p->people[1].name, "Segunda Pessoa") && p->people[0].checked,
          "pessoas: marcar e renomear gravam o people.json (%s)", e);
    int want = 0;
    for (int i = 0; i < p->count; i++) want += p->people[i].checked;
    t0 = tl_time_seconds();
    ok = ms_reconstruct(&ms) && mpt_run(&ms, 3600);
    CHECK(ok && p->nplaced == want, "pessoas: Reconstruir 3D das %d marcadas até o fim: %d take(s) em %.0f s (%s)", want, p->nplaced,
          tl_time_seconds() - t0, ms.status);
    if (!ok) {
        printf("%s\n", ms.console);
        ms_free(&ms);
        return;
    }
    static Scene s;
    scene_init_empty(&s);
    int objs[8], nobj = 0, placed = 0;
    for (int t = 0; t < p->nplaced && nobj < 8; t++) {
        const MspPlaced* pl = &p->placed[t];
        placed += pl->placed;
        printf("  pessoas: %s, quadros %d..%d, %s, posição (%.3f, %.3f, %.3f) %s\n", pl->name, pl->first, pl->end, pl->project, pl->transform[3],
               pl->transform[7], pl->transform[11], pl->placed ? "" : pl->error);
        MocapRigMotion m;
        char err[512];
        if (!mocap_rig_motion_load(pl->project, p->kind, &m, err, sizeof err)) continue;
        MocapRigSceneOptions o = { pl->name, 1 + pl->first, true, false };
        int ob = mocap_rig_motion_to_scene(&s, &m, &o, err, sizeof err);
        if (ob >= 0) objs[nobj++] = ob;
        mocap_rig_motion_free(&m);
    }
    CHECK(nobj == want && placed == want, "pessoas: cada take vira uma armature (%d) e tem a posição da cena comum (%d)", nobj, placed);
    if (p->nplaced >= 2) { // the two people stand apart in the shared scene (the video has them side by side)
        float dx = p->placed[0].transform[3] - p->placed[1].transform[3], dz = p->placed[0].transform[11] - p->placed[1].transform[11];
        CHECK(sqrtf(dx * dx + dz * dz) > 0.3f, "pessoas: as duas pessoas ficam separadas na cena (%.2f m)", sqrtf(dx * dx + dz * dz));
    }
    scene_clear(&s);
    ms.set.hand_lock = true;
    t0 = tl_time_seconds();
    ok = ms_apply_correction(&ms) && mpt_run(&ms, 1800);
    CHECK(ok && p->nplaced >= want, "pessoas: Aplicar correção em todos os takes (%d) em %.0f s (%s)", p->nplaced, tl_time_seconds() - t0, ms.status);
    ms_free(&ms);
}

static void test_mocap_people(void) {
    test_mocap_people_group();
    test_mocap_people_queue();
    test_mocap_people_real();
}
