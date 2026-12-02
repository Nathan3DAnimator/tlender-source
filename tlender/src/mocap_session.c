// The Mocap tab's session: RGB MoCap's job queue on the engine (mocap_session.h, plan RG4).
#include "mocap_session.h"
#include "mocap_people.h"
#include "mocap_engine_fit.h"
#include "mocap_progress.h"
#include "mocap_rotate.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "platform_files.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ms_defaults(MsSettings* s) {
    memset(s, 0, sizeof *s);
    snprintf(s->model, sizeof s->model, "exmr"); // RGB MoCap's default model
    s->resource_safety = true;
    s->exmr_smooth = true; // exmr_options.DEFAULTS: static camera, global smoothing
    s->flow_interval = 0;  // "Moving / Unknown - Auto"
    s->flow_fast_sam = s->flow_batch4 = s->flow_gpu_crop = s->flow_hand_stride4 = true;
    s->correction = true; // "Enable Correction" starts checked
    snprintf(s->preset, sizeof s->preset, "normal");
    s->foot_lock = true;
    s->auto_floor = true;
    s->fit_image = true; // the user's call (plan RG, 20/11/2026): on by default
}

void ms_init(MocapSession* ms) {
    memset(ms, 0, sizeof *ms);
    ms_defaults(&ms->set);
}

void ms_free(MocapSession* ms) {
    msp_free(ms); // several people (mocap_people.c)
    ms_fit_cancel(ms);
    if (ms->job) {
        mocap_job_cancel(ms->job);
        mocap_job_free(ms->job);
        ms->job = NULL;
    }
    if (ms->request[0]) tl_remove_file(ms->request), ms->request[0] = 0;
    ms_progress_free(ms);
}

bool ms_open_engine(MocapSession* ms, const char* source, const char* home) {
    char err[1024];
    ms->engine_ok = mocap_engine_open(&ms->eng, source, home, err, sizeof err) && mocap_engine_check(&ms->eng, err, sizeof err);
    if (!ms->engine_ok) snprintf(ms->status, sizeof ms->status, "%s", err);
    return ms->engine_ok;
}

void ms_set_video(MocapSession* ms, const char* path, double start, double end) {
    if (strcmp(ms->video, path ? path : "")) ms->root[0] = ms->project[0] = 0, ms->result_ready = false, msp_clear(ms); // another video: another project
    snprintf(ms->video, sizeof ms->video, "%s", path ? path : "");
    ms->start = start, ms->end = end;
}

const char* ms_result_kind(const MsSettings* s) { return s->correction ? "corrected_initial" : "initial"; }

bool ms_busy(const MocapSession* ms) { return ms->state == MS_RUNNING; }

int ms_stage_env(const MsSettings* s, char env[][256], int cap) {
    int n = 0;
#define ADD(...)                                          \
    do {                                                  \
        if (n < cap) snprintf(env[n++], 256, __VA_ARGS__); \
    } while (0)
    ADD("RGB_MOCAP_COMPUTE_MODE=%s", s->low_memory ? "low_memory" : "auto");
    ADD("RGB_MOCAP_RESOURCE_SAFETY=%d", s->resource_safety ? 1 : 0);
    ADD("RGB_MOCAP_FLOW_INTERVAL=%d", s->flow_interval);
    bool hamer = s->flow_hamer; // HaMeR turns Fast SAM and the 4-frame hand sampling on (gui.py, worker.py)
    ADD("RGB_MOCAP_FLOW_FAST_SAM=%d", s->flow_fast_sam || hamer ? 1 : 0);
    ADD("RGB_MOCAP_FLOW_BATCH4=%d", s->flow_batch4 ? 1 : 0);
    ADD("RGB_MOCAP_FLOW_GPU_CROP=%d", s->flow_gpu_crop ? 1 : 0);
    ADD("RGB_MOCAP_FLOW_HAND_STRIDE4=%d", s->flow_hand_stride4 || hamer ? 1 : 0);
    ADD("RGB_MOCAP_FLOW_HAMER=%d", hamer ? 1 : 0);
    ADD("RGB_MOCAP_EXMR_OPTIONS={\"static_camera\": %s, \"smoothing\": \"%s\"}", s->exmr_moving ? "false" : "true",
        s->exmr_smooth ? "global" : "none");
#undef ADD
    return n;
}

static MsJob* push(MocapSession* ms, const char* stage, bool with_project) {
    if (ms->njobs >= MS_MAX_JOBS) return NULL;
    MsJob* j = &ms->jobs[ms->njobs++];
    memset(j, 0, sizeof *j);
    snprintf(j->stage, sizeof j->stage, "%s", stage);
    j->with_project = with_project;
    return j;
}

static void arg(MsJob* j, const char* fmt, ...) {
    if (!j || j->nargs >= MS_MAX_ARGS) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(j->args[j->nargs++], sizeof j->args[0], fmt, ap);
    va_end(ap);
}

static void correction_args(MocapSession* ms, MsJob* j) {
    const MsSettings* s = &ms->set;
    if (!s->auto_floor) arg(j, "--floor"), arg(j, "%g", (double)s->floor);
    arg(j, "--correction-preset"), arg(j, "%s", s->preset);
    arg(j, "--correction-mode"), arg(j, "%s", s->multi_level ? "multi_level" : "flat");
    arg(j, "--foot-lock"), arg(j, "%d", s->foot_lock ? 1 : 0);
    arg(j, "--hand-lock"), arg(j, "%d", s->hand_lock ? 1 : 0);
    arg(j, "--pelvis-offset"), arg(j, "%g", (double)s->pelvis_offset);
}

static void export_jobs(MocapSession* ms, const char* kind) {
    bool flow = !strcmp(ms->set.model, "flowhmr");
    MsJob* j = push(ms, flow ? "flow_export" : "export", true);
    arg(j, "--result"), arg(j, "%s", kind);
}

bool ms_build_reconstruct(MocapSession* ms) {
    const char* m = ms->set.model;
    bool exmr = !strcmp(m, "exmr"), flow = !strcmp(m, "flowhmr"), gvhmr = !strcmp(m, "gvhmr");
    if (!exmr && !flow && !gvhmr) return false;
    ms->njobs = ms->head = 0;
    const char* kind = ms_result_kind(&ms->set);
    snprintf(ms->kind, sizeof ms->kind, "%s", kind);
    MsJob* j = push(ms, "prepare", false);
    arg(j, "--video"), arg(j, "%s", ms->video);
    arg(j, "--start"), arg(j, "%.6f", ms->start);
    if (ms->end > ms->start) arg(j, "--end"), arg(j, "%.6f", ms->end);
    if (ms->root[0]) arg(j, "--project"), arg(j, "%s", ms->root);
    arg(j, "--motion-tool"), arg(j, "%s", m);
    arg(j, "--result"), arg(j, "%s", kind);
    if (ms->set.correction) correction_args(ms, j);
    push(ms, "track", true);
    // the stages after track; exmr_batch / flow_batch are joined when they run (queue_groups.join_single_pipeline)
    if (exmr) push(ms, "exmr_preprocess", true), push(ms, "exmr_features", true), push(ms, "exmr", true);
    if (flow) push(ms, "flow_camera", true), push(ms, "flow_features", true), push(ms, "flowhmr", true);
    if (gvhmr) push(ms, "gvhmr", true);
    if (ms->set.correction) {
        j = push(ms, "correct", true);
        arg(j, "--result"), arg(j, "%s", kind);
    }
    export_jobs(ms, kind);
    return true;
}

bool ms_start_queue(MocapSession* ms) {
    if (!ms->engine_ok) {
        if (!ms->status[0]) snprintf(ms->status, sizeof ms->status, "%s", TR("O motor de mocap não está pronto (Preferências > IA)."));
        ms->state = MS_FAILED;
        return false;
    }
    ms->state = MS_RUNNING;
    ms->face_only = false;
    ms->result_ready = false;
    ms->console[0] = 0;
    ms->status[0] = 0;
    ms->current = ms->total = 0;
    ms->fit_state = 0, ms->fit_note[0] = 0;
    ms_rotate_prepend(ms); // a turned video: its copy first (mocap_rotate.h)
    ms_progress_start(ms); // the steps of the bar (mocap_progress.h)
    return true;
}

bool ms_reconstruct(MocapSession* ms) {
    if (ms_busy(ms)) return false;
    if (!ms->video[0]) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Abra um vídeo primeiro."));
        return false;
    }
    if (msp_active(ms)) return msp_reconstruct(ms); // Find person found a group: the checked people (mocap_people.c)
    if (!ms_build_reconstruct(ms)) {
        snprintf(ms->status, sizeof ms->status, TR("Modelo de movimento não suportado: %s"), ms->set.model);
        return false;
    }
    return ms_start_queue(ms);
}

bool ms_prepare_face(MocapSession* ms) {
    if (ms_busy(ms)) return false;
    if (!ms->video[0]) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Abra um vídeo primeiro."));
        return false;
    }
    if (!ms_build_reconstruct(ms)) { // its prepare (the clip, the project) is the one the body would have
        snprintf(ms->status, sizeof ms->status, TR("Modelo de movimento não suportado: %s"), ms->set.model);
        return false;
    }
    ms->njobs = 1;                                  // prepare alone
    push(ms, "face_track", true);                   // the face on the whole picture (no body boxes: it searches)
    if (!ms_start_queue(ms)) return false;
    ms->face_only = true; // after the start (every queue starts without it)
    return true;
}

// A top-level key of a project.json set to a JSON value (the helper writes it atomically, as RGB MoCap does)
static bool set_json_key(MocapSession* ms, const char* file, const char* key, const char* value, char* err, size_t cap) {
    char python[1100], script[1100];
    snprintf(python, sizeof python, "%s/runtime/python.exe", ms->eng.home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_run.py", ms->eng.home);
    const char* argv[] = { python, "-I", "-X", "utf8", "-B", script, "--set-json", file, key, value };
    MocapJob* j = mocap_engine_start_argv(argv, 10, ms->eng.home, err, cap);
    if (!j) return false;
    int code = -1;
    double t0 = tl_time_seconds();
    MocapEvent ev;
    while (!mocap_job_done(j, &code) && tl_time_seconds() - t0 < 30) tl_sleep_seconds(0.02);
    while (mocap_job_next(j, &ev)) {
    }
    if (code != 0) snprintf(err, cap, "%s", mocap_job_log_tail(j));
    mocap_job_free(j);
    return code == 0;
}

bool ms_apply_correction(MocapSession* ms) {
    if (ms_busy(ms)) return false;
    if (msp_active(ms)) return msp_apply_correction(ms); // every take of the group, one shared floor
    if (!ms->project[0]) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Reconstrua primeiro."));
        return false;
    }
    const MsSettings* s = &ms->set;
    char file[1200], value[512], err[512] = "";
    snprintf(file, sizeof file, "%s/project.json", ms->project);
    snprintf(value, sizeof value,
             "{\"auto_floor\": %s, \"floor\": %g, \"preset\": \"%s\", \"pelvis_offset\": %g, \"mode\": \"%s\", \"foot_lock\": %s, \"hand_lock\": %s}",
             s->auto_floor ? "true" : "false", (double)s->floor, s->preset, (double)s->pelvis_offset, s->multi_level ? "multi_level" : "flat",
             s->foot_lock ? "true" : "false", s->hand_lock ? "true" : "false");
    (void)err;
    (void)set_json_key;
    ms->njobs = ms->head = 0;
    snprintf(ms->kind, sizeof ms->kind, "corrected_initial");
    // project.json gets the correction by the helper as the queue's first job (before: waited for here, a Python start on
    // the interface's thread at the click)
    MsJob* j = push(ms, "@setjson", false);
    arg(j, "%s", file), arg(j, "correction"), arg(j, "%s", value);
    j = push(ms, "correct", true);
    arg(j, "--result"), arg(j, "%s", ms->kind);
    export_jobs(ms, ms->kind);
    return ms_start_queue(ms);
}

void ms_cancel(MocapSession* ms) {
    if (!ms_busy(ms)) return;
    ms_fit_cancel(ms);
    if (ms->job) mocap_job_cancel(ms->job);
    ms->njobs = ms->head;
    ms->state = MS_CANCELLED;
    snprintf(ms->status, sizeof ms->status, "%s", TR("Cancelado."));
    ms_progress_finish(ms, false);
    if (ms->job) {
        mocap_job_free(ms->job);
        ms->job = NULL;
    }
    if (ms->request[0]) tl_remove_file(ms->request), ms->request[0] = 0;
    msp_run_ended(ms, false);
}

static void json_escape(const char* s, char* out, size_t cap) {
    size_t l = 0;
    for (; *s && l + 3 < cap; s++) {
        if (*s == '\\' || *s == '"') out[l++] = '\\';
        out[l++] = *s;
    }
    out[l] = 0;
}

// queue_groups.write_request: HOME/cache/worker_jobs/<id>.json = {version, root, phase, jobs}
static bool write_batch_request(MocapSession* ms, const char* project, const char* result, char* out, size_t cap) {
    static int serial;
    char dir[1100], p[2300], r[300];
    snprintf(dir, sizeof dir, "%s/cache/worker_jobs", ms->eng.home);
    tl_make_dirs(dir);
    snprintf(out, cap, "%s/tlender_%lld_%d.json", dir, (long long)(tl_time_seconds() * 1000.0), ++serial);
    json_escape(project, p, sizeof p);
    json_escape(result, r, sizeof r);
    FILE* f = tl_fopen(out, "wb");
    if (!f) return false;
    fprintf(f, "{\"version\": 1, \"root\": \"%s\", \"phase\": \"all\", \"jobs\": [{\"project\": \"%s\", \"result\": \"%s\", \"force\": false}]}", p, p, r);
    fclose(f);
    return true;
}

static void console_add(MocapSession* ms, const char* line) {
    size_t l = strlen(ms->console), n = strlen(line);
    if (n + 2 >= sizeof ms->console) return;
    if (l + n + 2 >= sizeof ms->console) {
        size_t drop = l + n + 2 - sizeof ms->console;
        const char* nl = strchr(ms->console + drop, '\n');
        drop = nl ? (size_t)(nl - ms->console) + 1 : l;
        memmove(ms->console, ms->console + drop, l - drop + 1);
        l -= drop;
    }
    memcpy(ms->console + l, line, n);
    ms->console[l + n] = '\n';
    ms->console[l + n + 1] = 0;
}

static bool file_exists(const char* p) {
    int64_t sz, mt;
    return tl_file_info(p, &sz, &mt);
}

// The workspace root above a model project (".../<stem>_<key>_project/<model>[/clips/<range>]")
static void root_of(const char* project, char* out, size_t cap) {
    out[0] = 0;
    const char* at = strstr(project, "_project");
    while (at) {
        if (at[8] == '/' || at[8] == '\\' || at[8] == 0) {
            size_t n = (size_t)(at + 8 - project);
            if (n < cap) memcpy(out, project, n), out[n] = 0;
            return;
        }
        at = strstr(at + 1, "_project");
    }
}

static bool start_next(MocapSession* ms) {
    if (ms->head >= ms->njobs) return false;
    MsJob* j = &ms->jobs[ms->head];
    if (!strcmp(j->stage, "@rotate")) return ms_rotate_start(ms, j); // the turned copy (mocap_rotate.h)
    if (!strcmp(j->stage, "@setjson")) { // a key of a project.json (tlender_run.py --set-json, written atomically)
        char python[1100], script[1100], err[512];
        snprintf(python, sizeof python, "%s/runtime/python.exe", ms->eng.home);
        snprintf(script, sizeof script, "%s/_tlender/tlender_run.py", ms->eng.home);
        const char* argv[] = { python, "-I", "-X", "utf8", "-B", script, "--set-json", j->args[0], j->args[1], j->args[2] };
        ms->job = mocap_engine_start_argv(argv, 10, ms->eng.home, err, sizeof err);
        if (!ms->job) {
            snprintf(ms->status, sizeof ms->status, TR("Não deu para salvar a correção: %s"), err);
            return false;
        }
        snprintf(ms->stage, sizeof ms->stage, "setjson");
        ms->head++;
        ms->current = ms->total = 0;
        return true;
    }
    if (j->stage[0] == '@') return msp_start_helper(ms, j); // a helper of mocap_people.c ("@people")
    // join_single_pipeline: the three ExMR stages (or FlowHMR's two) in one process
    const char* batch = NULL;
    int joined = 1;
    if (!strcmp(j->stage, "exmr_preprocess") && ms->head + 2 < ms->njobs && !strcmp(ms->jobs[ms->head + 1].stage, "exmr_features") &&
        !strcmp(ms->jobs[ms->head + 2].stage, "exmr"))
        batch = "exmr_batch", joined = 3;
    else if (!strcmp(j->stage, "flow_features") && ms->head + 1 < ms->njobs && !strcmp(ms->jobs[ms->head + 1].stage, "flowhmr"))
        batch = "flow_batch", joined = 2;
    const char* args[MS_MAX_ARGS + 4];
    int n = 0;
    char reqarg[1100];
    if (batch) {
        if (!write_batch_request(ms, ms->project, ms->kind[0] ? ms->kind : "auto", ms->request, sizeof ms->request)) {
            snprintf(ms->status, sizeof ms->status, "%s", TR("Não deu para gravar o pedido do lote."));
            return false;
        }
        snprintf(reqarg, sizeof reqarg, "%s", ms->request);
        args[n++] = "--request", args[n++] = reqarg, args[n++] = "--project", args[n++] = ms->project;
    } else {
        if (j->with_project) args[n++] = "--project", args[n++] = ms->project;
        for (int i = 0; i < j->nargs; i++) args[n++] = j->args[i];
        if (j->nargs >= 2 && !strcmp(j->args[0], "--request")) snprintf(ms->request, sizeof ms->request, "%s", j->args[1]); // a people batch
    }
    char envs[16][256];
    int ne = ms_stage_env(&ms->set, envs, 16);
    const char* env[16];
    for (int i = 0; i < ne; i++) env[i] = envs[i];
    const char* stage = batch ? batch : j->stage;
    char err[512];
    ms->job = mocap_engine_start_env(&ms->eng, env, ne, stage, args, n, err, sizeof err);
    if (!ms->job) {
        snprintf(ms->status, sizeof ms->status, "%s", err);
        return false;
    }
    snprintf(ms->stage, sizeof ms->stage, "%s", stage);
    ms->head += joined;
    ms->current = ms->total = 0;
    char line[200];
    snprintf(line, sizeof line, "> %s", stage);
    console_add(ms, line);
    return true;
}

static void finish(MocapSession* ms, MsState st) {
    ms->state = st;
    ms->face_only = false;
    ms_progress_finish(ms, st == MS_DONE);
    if (ms->request[0]) tl_remove_file(ms->request), ms->request[0] = 0;
    if (st == MS_DONE) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Pronto."));
        ms->result_ready = true;
        ms->result_serial++;
    }
    msp_run_ended(ms, st == MS_DONE);
}

bool ms_poll(MocapSession* ms) {
    if (ms->state != MS_RUNNING) return false;
    bool changed = false;
    if (!ms->job && !msp_edits_idle(ms)) return false; // a people.json edit still being written: the queue waits
    if (!ms->job) {
        int people = ms->head >= ms->njobs && ms->people && ms->people->mode != MSP_NONE ? msp_queue_end(ms) : 1;
        if (people <= 0) { // several people: rig, the shared scene, the list (mocap_people.c)
            finish(ms, people == 0 ? MS_DONE : MS_FAILED);
            return true;
        }
        if (ms->head >= ms->njobs && ms->face_only) { // the face alone: prepared and tracked, nothing more to make
            finish(ms, MS_DONE);
            return true;
        }
        if (ms->head >= ms->njobs) {
            // the export makes the rig; when it did not (an old project), "Prepare Preview" does
            char p[1300];
            snprintf(p, sizeof p, "%s/%s_mixamo.json", ms->project, ms->kind);
            if (!file_exists(p)) {
                bool tried = false;
                for (int i = 0; i < ms->njobs; i++) tried |= !strcmp(ms->jobs[i].stage, "rig");
                if (!tried && ms->njobs < MS_MAX_JOBS) {
                    MsJob* j = push(ms, "rig", true);
                    arg(j, "--result"), arg(j, "%s", ms->kind);
                } else {
                    snprintf(ms->status, sizeof ms->status, TR("O resultado %s não ficou pronto."), ms->kind);
                    finish(ms, MS_FAILED);
                    return true;
                }
            } else {
                if (ms_fit_poll(ms)) { // one step more: RGB MoCap's camera and "Ajustar à imagem"
                    ms_progress_fit(ms);
                    return true;
                }
                finish(ms, MS_DONE);
                return true;
            }
        }
        int first = ms->head;
        if (!start_next(ms)) {
            finish(ms, MS_FAILED);
            return true;
        }
        ms_progress_job(ms, first); // the step(s) this job is
        changed = true;
    }
    int code = 0;
    bool done = mocap_job_done(ms->job, &code);
    MocapEvent ev;
    bool failed = false;
    while (mocap_job_next(ms->job, &ev)) {
        changed = true;
        msp_on_event(ms, &ev); // people_found, person_prepared (mocap_people.c)
        ms_progress_event(ms, &ev);
        switch (ev.kind) {
        case MEV_PROGRESS:
            ms->current = ev.current, ms->total = ev.total;
            if (ev.message[0]) snprintf(ms->status, sizeof ms->status, "%s", ev.message);
            break;
        case MEV_INFO: console_add(ms, ev.message); break;
        case MEV_FAILED:
        case MEV_BLOCKED:
            failed = true;
            snprintf(ms->status, sizeof ms->status, "%s", ev.message);
            console_add(ms, ev.message);
            break;
        case MEV_OTHER:
            if (!strcmp(ev.type, "prepared")) {
                JsonDoc d;
                char jerr[64];
                if (json_parse(ev.json, strlen(ev.json), &d, jerr, sizeof jerr)) {
                    snprintf(ms->project, sizeof ms->project, "%s", json_get_str(&d.root, "project", ""));
                    json_free(&d);
                } else { // the manifest made the line longer than the event keeps: the project comes first
                    const char* at = strstr(ev.json, "\"project\": \"");
                    if (at) {
                        at += 12;
                        size_t l = 0;
                        while (at[l] && !(at[l] == '"' && at[l - 1] != '\\') && l + 1 < sizeof ms->project) l++;
                        char raw[1100];
                        memcpy(raw, at, l), raw[l] = 0;
                        size_t o = 0;
                        for (size_t i = 0; raw[i] && o + 1 < sizeof ms->project; i++) {
                            if (raw[i] == '\\' && raw[i + 1]) i++;
                            ms->project[o++] = raw[i];
                        }
                        ms->project[o] = 0;
                    }
                }
                root_of(ms->project, ms->root, sizeof ms->root);
            }
            break;
        case MEV_LOG: console_add(ms, ev.message); break;
        default: break;
        }
    }
    if (done) {
        if (code != 0 || failed) {
            if (!failed) {
                const char* tail = mocap_job_log_tail(ms->job);
                size_t l = strlen(tail);
                while (l > 0 && (tail[l - 1] == '\n' || tail[l - 1] == '\r')) l--;
                size_t s = l;
                while (s > 0 && tail[s - 1] != '\n') s--;
                snprintf(ms->status, sizeof ms->status, TR("%s falhou (%d): %.*s"), ms->stage, code, (int)(l - s), tail + s);
            }
            mocap_job_free(ms->job);
            ms->job = NULL;
            ms->njobs = ms->head;
            finish(ms, MS_FAILED);
            return true;
        }
        mocap_job_free(ms->job);
        ms->job = NULL;
        ms_progress_job_end(ms, true);
        if (ms->request[0]) tl_remove_file(ms->request), ms->request[0] = 0;
        if (!strcmp(ms->stage, "prepare") && !ms->project[0]) {
            snprintf(ms->status, sizeof ms->status, "%s", TR("O prepare não informou o projeto."));
            ms->njobs = ms->head;
            finish(ms, MS_FAILED);
        }
        changed = true;
    }
    return changed;
}
