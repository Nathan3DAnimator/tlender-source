// "Find person" and several people on the Mocap tab (mocap_people.h, plan RG4): RGB MoCap's people queue.
#include "mocap_people.h"
#include "i18n.h"
#include "io_json.h"
#include "mocap_session.h"
#include "platform.h"
#include "platform_files.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MsPeople* msp_get(MocapSession* ms) {
    if (!ms->people) {
        ms->people = (MsPeople*)calloc(1, sizeof(MsPeople));
        if (ms->people) snprintf(ms->people->prompt, sizeof ms->people->prompt, "person"); // its prompt dialog's default
    }
    return ms->people;
}

static void remove_requests(MsPeople* p) {
    for (int i = 0; i < p->nrequests; i++) tl_remove_file(p->requests[i]);
    p->nrequests = 0;
}

void msp_free(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p) return;
    msp_flush_edits(ms);
    remove_requests(p);
    free(p);
    ms->people = NULL;
}

void msp_clear(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p) return;
    msp_flush_edits(ms);
    p->loaded = false, p->count = 0, p->root[0] = 0, p->npoints = 0, p->nplaced = 0, p->finished = MSP_NONE;
}

bool msp_active(const MocapSession* ms) {
    const MsPeople* p = ms->people;
    return p && p->loaded && p->count > 0 && !strcmp(p->model, ms->set.model);
}

MspPerson* msp_person(MocapSession* ms, int id) {
    MsPeople* p = ms->people;
    if (!p) return NULL;
    for (int i = 0; i < p->count; i++)
        if (p->people[i].id == id) return &p->people[i];
    return NULL;
}

static bool exists(const char* path) {
    int64_t sz, mt;
    return tl_file_info(path, &sz, &mt);
}

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n > 0 && n < (64l << 20) ? (char*)malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) == (size_t)n) {
        t[n] = 0;
        *len = (size_t)n;
    } else {
        free(t);
        t = NULL;
    }
    fclose(f);
    return t;
}

static bool read_json(const char* path, JsonDoc* d, char* err, size_t cap) {
    size_t len = 0;
    char* t = read_text(path, &len);
    if (!t) {
        snprintf(err, cap, TR("Não deu para ler %s"), path);
        return false;
    }
    char jerr[128];
    bool ok = json_parse(t, len, d, jerr, sizeof jerr);
    free(t);
    if (!ok) snprintf(err, cap, "%s: %s", path, jerr);
    return ok;
}

// A path people.json gives, inside the group (people_store.safe_child)
static bool child_path(const char* root, const char* rel, char* out, size_t cap) {
    if (!rel || !rel[0] || strstr(rel, "..") || rel[0] == '/' || rel[0] == '\\' || strchr(rel, ':')) return false;
    snprintf(out, cap, "%s/%s", root, rel);
    return true;
}

static void read_people(MsPeople* p, const JsonValue* root) {
    const JsonValue* list = json_get(root, "people");
    p->count = 0;
    for (size_t i = 0; i < json_len(list) && p->count < MSP_MAX_PEOPLE; i++) {
        const JsonValue* v = json_at(list, i);
        MspPerson* q = &p->people[p->count];
        memset(q, 0, sizeof *q);
        q->id = json_get_int(v, "id", 0);
        if (q->id < 1) continue;
        snprintf(q->name, sizeof q->name, "%s", json_get_str(v, "name", ""));
        snprintf(q->color, sizeof q->color, "%s", json_get_str(v, "color", "#b5b5b5"));
        q->checked = json_get_bool(v, "checked", false);
        q->first = json_get_int(v, "first", 0), q->last = json_get_int(v, "last", 0);
        q->observations = json_get_int(v, "observations", 0);
        if (!child_path(p->root, json_get_str(v, "preview", ""), q->preview, sizeof q->preview)) continue;
        const JsonValue* takes = json_get(v, "takes");
        for (size_t t = 0; t < json_len(takes) && q->ntakes < MSP_MAX_TAKES; t++) {
            const JsonValue* tv = json_at(takes, t);
            MspTake* k = &q->takes[q->ntakes];
            if (!child_path(p->root, json_get_str(tv, "project", ""), k->project, sizeof k->project)) continue;
            k->first = json_get_int(tv, "first", 0), k->end = json_get_int(tv, "end", 0);
            q->ntakes++;
        }
        p->count++;
    }
    p->active = json_get_int(root, "active", p->count ? p->people[0].id : 0);
    snprintf(p->method, sizeof p->method, "%s", json_get_str(root, "method", ""));
}

bool msp_load(MocapSession* ms, const char* root, char* err, size_t cap) {
    MsPeople* p = msp_get(ms);
    if (!p) return false;
    char path[MSP_PATH + 32];
    JsonDoc d;
    snprintf(path, sizeof path, "%s/project.json", root);
    if (!read_json(path, &d, err, cap)) return false;
    double start = json_get_num(&d.root, "start", 0), end = json_get_num(&d.root, "end", 0), fps = json_get_num(&d.root, "fps", 30);
    int frames = json_get_int(&d.root, "frames", 0), width = json_get_int(&d.root, "width", 0), height = json_get_int(&d.root, "height", 0);
    char model[32];
    snprintf(model, sizeof model, "%s", json_get_str(json_get(&d.root, "pipeline"), "model", "gvhmr"));
    json_free(&d);
    snprintf(path, sizeof path, "%s/people.json", root);
    if (!read_json(path, &d, err, cap)) return false;
    if (json_get_int(&d.root, "version", 0) != 1) {
        json_free(&d);
        snprintf(err, cap, "%s", TR("people.json de outra versão: rode Achar pessoas de novo."));
        return false;
    }
    snprintf(p->root, sizeof p->root, "%s", root);
    snprintf(p->model, sizeof p->model, "%s", model);
    p->start = start, p->fps = fps > 0 ? fps : 30, p->frames = frames, p->width = width, p->height = height;
    double covered = start + (double)frames / p->fps; // people_ui.find_people: min(end, start + frames / fps)
    p->end = end > start && end < covered ? end : covered;
    read_people(p, &d.root);
    json_free(&d);
    p->loaded = true;
    return true;
}

bool msp_sam31_ready(const MocapSession* ms, char* why, size_t cap) {
    char path[1200];
    snprintf(path, sizeof path, "%s/runtime_sam31/runtime.json", ms->eng.home);
    if (!ms->engine_ok || !exists(path)) {
        snprintf(why, cap, "%s", TR("O SAM 3.1 não está instalado: rode o Setup_SAM31.cmd do RGB MoCap (ele usa o runtime do ExMR)."));
        return false;
    }
    snprintf(path, sizeof path, "%s/models/sam31/sam3.1_multiplex_fp16.safetensors", ms->eng.home);
    if (!exists(path)) {
        snprintf(why, cap, "%s", TR("Baixe o modelo do SAM 3.1 em Preferências > IA > Mocap."));
        return false;
    }
    why[0] = 0;
    return true;
}

// --- The queue -------------------------------------------------------------------------------------------------------------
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

static const char* model_of(const MocapSession* ms) { return ms->set.model; }

static void sam31_options(MocapSession* ms, MsJob* j) {
    MsPeople* p = ms->people;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "prompt", p->prompt[0] ? p->prompt : "person");
    jw_kfloat(&w, "time", p->mark_time);
    jw_key(&w, "points");
    jw_arr_begin(&w);
    for (int i = 0; i < p->npoints; i++) {
        jw_arr_begin(&w);
        jw_float(&w, p->points[i][0]), jw_float(&w, p->points[i][1]);
        jw_arr_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    arg(j, "--sam31-options");
    arg(j, "%s", w.buf ? w.buf : "{}");
    jw_free(&w);
}

bool msp_build_find(MocapSession* ms) {
    MsPeople* p = msp_get(ms);
    if (!p) return false;
    ms->njobs = ms->head = 0;
    ms->kind[0] = 0;
    const char* stage = p->sam31 ? "sam31_people" : "people";
    double end = ms->end > ms->start ? ms->end : p->end;
    // people_ui.find_people: the group's detection is reused when the trim is the group's whole input
    if (p->loaded && fabs(ms->start - p->start) < 1e-6 && fabs(end - p->end) < 1e-6) {
        MsJob* j = push(ms, stage, false);
        arg(j, "--project"), arg(j, "%s", p->root);
        if (p->sam31) sam31_options(ms, j);
    } else {
        MsJob* j = push(ms, "prepare", false); // gui.input_jobs without a result
        arg(j, "--video"), arg(j, "%s", ms->video);
        arg(j, "--start"), arg(j, "%.6f", ms->start);
        if (ms->end > ms->start) arg(j, "--end"), arg(j, "%.6f", ms->end);
        if (ms->root[0]) arg(j, "--project"), arg(j, "%s", ms->root);
        if (strcmp(model_of(ms), "gvhmr")) arg(j, "--motion-tool"), arg(j, "%s", model_of(ms));
        j = push(ms, stage, true);
        if (p->sam31) sam31_options(ms, j);
    }
    p->mode = MSP_FIND;
    p->finished = MSP_NONE;
    return true;
}

static bool can_start(MocapSession* ms) {
    if (ms_busy(ms)) return false;
    if (!ms->video[0]) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Abra um vídeo primeiro."));
        return false;
    }
    return true;
}

bool msp_find(MocapSession* ms) {
    if (!can_start(ms) || !msp_get(ms)) return false;
    MsPeople* p = ms->people;
    if (p->sam31) {
        char why[256];
        if (!msp_sam31_ready(ms, why, sizeof why)) {
            snprintf(ms->status, sizeof ms->status, "%s", why);
            return false;
        }
        if (p->npoints && !(p->mark_time >= ms->start && (ms->end <= ms->start || p->mark_time < ms->end))) {
            snprintf(ms->status, sizeof ms->status, "%s", TR("Vá para um quadro dentro do corte antes de marcar as pessoas."));
            return false;
        }
    }
    if (!msp_build_find(ms)) return false;
    msp_edits_into_queue(ms); // the list's last edits first (never waited for here: the click must not freeze)
    if (!ms_start_queue(ms)) {
        p->mode = MSP_NONE;
        return false;
    }
    return true;
}

// The stages after `person` for every take (people_ui.people_event: inference, then correct/export)
static int model_stages(const MocapSession* ms, const char* (*inference)[4], const char* (*post)[3], int* npost) {
    const char* m = model_of(ms);
    int n = 0;
    *npost = 0;
    if (!strcmp(m, "exmr")) (*inference)[n++] = "exmr_preprocess", (*inference)[n++] = "exmr_features", (*inference)[n++] = "exmr";
    else if (!strcmp(m, "flowhmr")) (*inference)[n++] = "flow_camera", (*inference)[n++] = "flow_features", (*inference)[n++] = "flowhmr";
    else if (!strcmp(m, "gvhmr")) (*inference)[n++] = "gvhmr";
    else return -1;
    if (ms->set.correction) (*post)[(*npost)++] = "correct";
    (*post)[(*npost)++] = !strcmp(m, "flowhmr") ? "flow_export" : "export";
    return n;
}

static void correction_json(const MsSettings* s, JsonWriter* w) {
    jw_obj_begin(w);
    jw_kbool(w, "auto_floor", s->auto_floor);
    jw_kfloat(w, "floor", s->floor);
    jw_kstr(w, "preset", s->preset);
    jw_kfloat(w, "pelvis_offset", s->pelvis_offset);
    jw_kstr(w, "mode", s->multi_level ? "multi_level" : "flat");
    jw_kbool(w, "foot_lock", s->foot_lock);
    jw_kbool(w, "hand_lock", s->hand_lock);
    jw_obj_end(w);
}

// "@people options <root> {...}": gui.run_full (exmr_options / flow_options into the group) and
// save_correction_options (the shared floor); with every_take, the correction too into each take (Apply Correction)
static void options_job(MocapSession* ms, bool every_take) {
    MsPeople* p = ms->people;
    const MsSettings* s = &ms->set;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    if (!every_take && !strcmp(s->model, "exmr")) {
        jw_key(&w, "exmr_options");
        jw_obj_begin(&w);
        jw_kbool(&w, "static_camera", !s->exmr_moving);
        jw_kstr(&w, "smoothing", s->exmr_smooth ? "global" : "none");
        jw_obj_end(&w);
    }
    if (!every_take && !strcmp(s->model, "flowhmr")) { // project_workspace_ui.selected_flow_options
        jw_key(&w, "flow_options");
        jw_obj_begin(&w);
        jw_kint(&w, "camera_interval", s->flow_interval);
        jw_kbool(&w, "fast_sam", s->flow_fast_sam);
        jw_kbool(&w, "sam_batch4", s->flow_batch4);
        jw_kbool(&w, "sam_gpu_crop", s->flow_gpu_crop);
        jw_kbool(&w, "sam_hand_stride4", s->flow_hand_stride4);
        jw_kbool(&w, "hamer", s->flow_hamer);
        jw_obj_end(&w);
    }
    if (s->correction || every_take) {
        jw_key(&w, "floor");
        correction_json(s, &w);
    }
    if (every_take) {
        jw_key(&w, "correction");
        correction_json(s, &w);
    }
    jw_obj_end(&w);
    MsJob* j = push(ms, "@people", false);
    arg(j, "options"), arg(j, "%s", p->root), arg(j, "%s", w.buf ? w.buf : "{}");
    jw_free(&w);
}

static void start_run(MsPeople* p, MspMode mode, const char* kind) {
    p->mode = mode;
    p->finished = MSP_NONE;
    snprintf(p->kind, sizeof p->kind, "%s", kind);
    p->nrun = 0, p->rig_tried = p->scene_done = p->broken = false, p->pending_person = 0, p->nplaced = 0;
    remove_requests(p);
}

bool msp_build_reconstruct(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!msp_active(ms)) return false;
    const char* inference[4];
    const char* post[3];
    int npost;
    if (model_stages(ms, &inference, &post, &npost) < 0) {
        snprintf(ms->status, sizeof ms->status, TR("Modelo de movimento não suportado: %s"), ms->set.model);
        return false;
    }
    int checked = 0;
    for (int i = 0; i < p->count; i++) checked += p->people[i].checked;
    if (!checked) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Marque pelo menos uma pessoa na lista Pessoas."));
        return false;
    }
    if (checked + 1 > MS_MAX_JOBS) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Pessoas demais marcadas de uma vez."));
        return false;
    }
    const char* kind = ms_result_kind(&ms->set);
    snprintf(ms->kind, sizeof ms->kind, "%s", kind);
    start_run(p, MSP_RECONSTRUCT, kind);
    // people_ui.input_person_jobs: the trim in the group's frames
    double end = ms->end > ms->start ? ms->end : p->end;
    p->first_frame = (int)lround((ms->start - p->start) * p->fps);
    p->end_frame = (int)lround((end - p->start) * p->fps);
    if (p->first_frame < 0) p->first_frame = 0;
    if (p->end_frame > p->frames && p->frames > 0) p->end_frame = p->frames;
    ms->njobs = ms->head = 0;
    options_job(ms, false);
    const MsSettings* s = &ms->set;
    for (int i = 0; i < p->count; i++) {
        const MspPerson* q = &p->people[i];
        if (!q->checked) continue;
        MsJob* j = push(ms, "person", false);
        arg(j, "--project"), arg(j, "%s", p->root);
        arg(j, "--person-id"), arg(j, "%d", q->id);
        arg(j, "--first-frame"), arg(j, "%d", p->first_frame);
        arg(j, "--end-frame"), arg(j, "%d", p->end_frame);
        arg(j, "--result"), arg(j, "%s", kind);
        arg(j, "--correction-preset"), arg(j, "%s", s->preset);
        arg(j, "--correction-mode"), arg(j, "%s", s->multi_level ? "multi_level" : "flat");
        arg(j, "--foot-lock"), arg(j, "%d", s->foot_lock ? 1 : 0);
        arg(j, "--hand-lock"), arg(j, "%d", s->hand_lock ? 1 : 0);
        arg(j, "--pelvis-offset"), arg(j, "%g", (double)s->pelvis_offset);
        if (!s->auto_floor) arg(j, "--floor"), arg(j, "%g", (double)s->floor);
    }
    return true;
}

bool msp_reconstruct(MocapSession* ms) {
    if (!can_start(ms)) return false;
    if (!msp_build_reconstruct(ms)) return false;
    msp_edits_into_queue(ms);
    if (!ms_start_queue(ms)) {
        ms->people->mode = MSP_NONE;
        return false;
    }
    return true;
}

static void add_run_take(MsPeople* p, const char* project, int person) {
    for (int i = 0; i < p->nrun; i++)
        if (!strcmp(p->run[i], project)) return;
    if (p->nrun >= MSP_MAX_RUN) return;
    snprintf(p->run[p->nrun], sizeof p->run[0], "%s", project);
    p->run_person[p->nrun++] = person;
}

bool msp_apply_correction(MocapSession* ms) {
    if (ms_busy(ms) || !msp_active(ms)) return false;
    MsPeople* p = ms->people;
    start_run(p, MSP_CORRECT, "corrected_initial");
    snprintf(ms->kind, sizeof ms->kind, "corrected_initial");
    // people_ui.apply_scene_correction: every take whose base motion exists, against the one shared floor
    for (int i = 0; i < p->count; i++)
        for (int t = 0; t < p->people[i].ntakes; t++) {
            char path[MSP_PATH + 32];
            snprintf(path, sizeof path, "%s/hmr4d_results.pt", p->people[i].takes[t].project);
            if (exists(path)) add_run_take(p, p->people[i].takes[t].project, p->people[i].id);
        }
    if (!p->nrun || 1 + 2 * p->nrun > MS_MAX_JOBS) {
        p->mode = MSP_NONE;
        snprintf(ms->status, sizeof ms->status, "%s",
                 p->nrun ? TR("Takes demais para corrigir de uma vez.") : TR("Reconstrua uma pessoa antes de aplicar a correção."));
        return false;
    }
    ms->njobs = ms->head = 0;
    options_job(ms, true);
    bool flow = !strcmp(model_of(ms), "flowhmr");
    for (int i = 0; i < p->nrun; i++) {
        MsJob* j = push(ms, "correct", false);
        arg(j, "--project"), arg(j, "%s", p->run[i]), arg(j, "--result"), arg(j, "corrected_initial");
        j = push(ms, flow ? "flow_export" : "export", false);
        arg(j, "--project"), arg(j, "%s", p->run[i]), arg(j, "--result"), arg(j, "corrected_initial");
    }
    msp_edits_into_queue(ms);
    if (!ms_start_queue(ms)) {
        p->mode = MSP_NONE;
        return false;
    }
    return true;
}

// --- queue_groups.grouped_jobs -------------------------------------------------------------------------------------------
int msp_group(const char (*stages)[48], const int* project_of, int n, int nprojects, MspGroupJob* out, int cap) {
    // buckets in order of the first appearance of a stage
    enum { MAXB = 8 };
    char names[MAXB][48];
    int nb = 0, count[MAXB] = { 0 };
    static int items[MAXB][MSP_MAX_RUN * 4];
    for (int i = 0; i < n; i++) {
        int b = 0;
        while (b < nb && strcmp(names[b], stages[i])) b++;
        if (b == nb) {
            if (nb == MAXB) return -1;
            snprintf(names[nb++], 48, "%s", stages[i]);
        }
        if (count[b] < MSP_MAX_RUN * 4) items[b][count[b]++] = project_of[i];
    }
    int distinct = 0;
    {
        bool seen[MSP_MAX_RUN * 4] = { 0 };
        for (int i = 0; i < n; i++)
            if (project_of[i] >= 0 && project_of[i] < MSP_MAX_RUN * 4 && !seen[project_of[i]]) seen[project_of[i]] = true, distinct++;
    }
    (void)nprojects;
    int joined_at[MAXB];
    const char* joined_batch[MAXB];
    bool removed[MAXB] = { 0 };
    for (int b = 0; b < MAXB; b++) joined_at[b] = 0, joined_batch[b] = NULL;
    static const char* const groups[2][4] = { { "exmr_preprocess", "exmr_features", "exmr", NULL }, { "flow_features", "flowhmr", NULL, NULL } };
    static const char* const group_batch[2] = { "exmr_batch", "flow_batch" };
    for (int g = 0; g < 2; g++) {
        if (g == 1 && distinct != 1) continue; // FlowHMR joins its two phases for one actor only
        int idx[3], k = 0;
        bool all = true;
        for (; groups[g][k]; k++) {
            int b = 0;
            while (b < nb && strcmp(names[b], groups[g][k])) b++;
            if (b == nb) all = false;
            idx[k] = b;
        }
        if (!all) continue;
        bool same = true;
        for (int s = 1; s < k && same; s++)
            same = count[idx[s]] == count[idx[0]] && !memcmp(items[idx[s]], items[idx[0]], sizeof(int) * (size_t)count[idx[0]]);
        if (!same) continue;
        joined_at[idx[0]] = 1, joined_batch[idx[0]] = group_batch[g];
        for (int s = 1; s < k; s++) removed[idx[s]] = true;
    }
    int nout = 0;
#define EMIT(st, ph)                                                \
    do {                                                            \
        if (nout >= cap) return -1;                                 \
        memset(&out[nout], 0, sizeof out[nout]);                    \
        snprintf(out[nout].stage, sizeof out[nout].stage, "%s", st); \
        snprintf(out[nout].phase, sizeof out[nout].phase, "%s", ph); \
        nout++;                                                     \
    } while (0)
    for (int b = 0; b < nb; b++) {
        if (removed[b]) continue;
        if (joined_at[b]) {
            for (int s = 0; s < count[b]; s += MSP_MAX_RUN) {
                EMIT(joined_batch[b], "all");
                for (int i = s; i < count[b] && i < s + MSP_MAX_RUN; i++) out[nout - 1].items[out[nout - 1].nitems++] = items[b][i];
            }
            continue;
        }
        static const struct {
            const char* stage;
            const char* batch;
            const char* phases[3];
        } spec[] = { { "flow_features", "flow_batch", { "flow_features" } }, { "flowhmr", "flow_batch", { "flowhmr" } },
                     { "exmr_preprocess", "exmr_batch", { "exmr_preprocess" } }, { "exmr_features", "exmr_batch", { "body", "hand" } },
                     { "exmr", "exmr_batch", { "exmr" } }, { "gvhmr", "gvhmr_batch", { "all" } } };
        int sp = -1;
        for (int i = 0; i < (int)(sizeof spec / sizeof spec[0]); i++)
            if (!strcmp(spec[i].stage, names[b])) sp = i;
        if (sp < 0 || count[b] < 2) {
            for (int i = 0; i < count[b]; i++) {
                EMIT(names[b], "");
                out[nout - 1].items[out[nout - 1].nitems++] = items[b][i];
            }
            continue;
        }
        for (int ph = 0; ph < 3 && spec[sp].phases[ph]; ph++)
            for (int s = 0; s < count[b]; s += MSP_MAX_RUN) {
                EMIT(spec[sp].batch, spec[sp].phases[ph]);
                for (int i = s; i < count[b] && i < s + MSP_MAX_RUN; i++) out[nout - 1].items[out[nout - 1].nitems++] = items[b][i];
            }
    }
#undef EMIT
    return nout;
}

char* msp_request_json(const char* root, const char* phase, const char* const* projects, int n, const char* result) {
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "version", 1);
    jw_kstr(&w, "root", root);
    jw_kstr(&w, "phase", phase);
    jw_key(&w, "jobs");
    jw_arr_begin(&w);
    for (int i = 0; i < n; i++) {
        jw_obj_begin(&w);
        jw_kstr(&w, "project", projects[i]);
        jw_kstr(&w, "result", result);
        jw_kbool(&w, "force", false);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    if (w.fail) {
        jw_free(&w);
        return NULL;
    }
    return w.buf; // the writer's buffer, now the caller's
}

static bool write_request(MocapSession* ms, const MspGroupJob* g, char* out, size_t cap) {
    MsPeople* p = ms->people;
    const char* projects[MSP_MAX_RUN];
    for (int i = 0; i < g->nitems; i++) projects[i] = p->run[g->items[i]];
    char* text = msp_request_json(p->root, g->phase, projects, g->nitems, p->kind);
    if (!text) return false;
    static int serial;
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/cache/worker_jobs", ms->eng.home);
    tl_make_dirs(dir);
    snprintf(out, cap, "%s/tlender_people_%lld_%d.json", dir, (long long)(tl_time_seconds() * 1000.0), ++serial);
    FILE* f = tl_fopen(out, "wb");
    bool ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
    if (f) fclose(f);
    free(text);
    if (ok && p->nrequests < (int)(sizeof p->requests / sizeof p->requests[0])) snprintf(p->requests[p->nrequests++], MSP_PATH, "%s", out);
    return ok;
}

// After the last `person`: the grouped model stages of every take, then what was queued, then correct / export
static bool queue_takes(MocapSession* ms) {
    MsPeople* p = ms->people;
    const char* inference[4];
    const char* post[3];
    int npost, ninf = model_stages(ms, &inference, &post, &npost);
    if (ninf < 0 || !p->nrun) return true;
    int n = 0;
    static char stages[MSP_MAX_RUN * 4][48];
    static int project_of[MSP_MAX_RUN * 4];
    for (int t = 0; t < p->nrun; t++)
        for (int s = 0; s < ninf; s++) snprintf(stages[n], 48, "%s", inference[s]), project_of[n++] = t;
    static MspGroupJob groups[64];
    int ng = msp_group((const char(*)[48])stages, project_of, n, p->nrun, groups, 64);
    // the rest of the queue (normally nothing) keeps its place between the inference and the post stages
    int rest = ms->njobs - ms->head;
    MsJob* saved = rest > 0 ? (MsJob*)malloc(sizeof(MsJob) * (size_t)rest) : NULL;
    if (rest > 0 && saved) memcpy(saved, &ms->jobs[ms->head], sizeof(MsJob) * (size_t)rest);
    if (ng < 0 || ng + rest + npost * p->nrun > MS_MAX_JOBS) {
        free(saved);
        snprintf(ms->status, sizeof ms->status, "%s", TR("Takes demais de uma vez: marque menos pessoas ou corte o vídeo."));
        return false;
    }
    ms->njobs = ms->head = 0;
    for (int g = 0; g < ng; g++) {
        MsJob* j;
        if (groups[g].phase[0]) { // a batch: the request is written now (gui.next_job writes it when the job starts)
            char req[MSP_PATH];
            if (!write_request(ms, &groups[g], req, sizeof req)) {
                free(saved);
                snprintf(ms->status, sizeof ms->status, "%s", TR("Não deu para gravar o pedido do lote."));
                return false;
            }
            j = push(ms, groups[g].stage, false);
            arg(j, "--request"), arg(j, "%s", req), arg(j, "--project"), arg(j, "%s", p->run[groups[g].items[0]]);
        } else {
            j = push(ms, groups[g].stage, false);
            arg(j, "--project"), arg(j, "%s", p->run[groups[g].items[0]]), arg(j, "--result"), arg(j, "%s", p->kind);
        }
    }
    for (int i = 0; i < rest && saved; i++)
        if (ms->njobs < MS_MAX_JOBS) ms->jobs[ms->njobs++] = saved[i];
    free(saved);
    for (int t = 0; t < p->nrun; t++)
        for (int s = 0; s < npost; s++) {
            MsJob* j = push(ms, post[s], false);
            arg(j, "--project"), arg(j, "%s", p->run[t]), arg(j, "--result"), arg(j, "%s", p->kind);
        }
    return true;
}

static bool person_jobs_left(const MocapSession* ms) {
    for (int i = ms->head; i < ms->njobs; i++)
        if (!strcmp(ms->jobs[i].stage, "person")) return true;
    return false;
}

// The takes of a person in the run's range, from people.json (when its person_prepared did not fit the event)
static void takes_from_file(MocapSession* ms, int id) {
    MsPeople* p = ms->people;
    char err[256];
    char root[MSP_PATH];
    snprintf(root, sizeof root, "%s", p->root);
    if (!msp_load(ms, root, err, sizeof err)) return;
    const MspPerson* q = msp_person(ms, id);
    if (!q) return;
    for (int t = 0; t < q->ntakes; t++)
        if (q->takes[t].end > p->first_frame && q->takes[t].first < p->end_frame) add_run_take(p, q->takes[t].project, id);
}

void msp_on_event(MocapSession* ms, const MocapEvent* ev) {
    MsPeople* p = ms->people;
    if (!p || p->mode == MSP_NONE) return;
    if (ev->kind == MEV_OTHER && !strcmp(ev->type, "people_found")) {
        JsonDoc d;
        char jerr[64];
        if (json_parse(ev->json, strlen(ev->json), &d, jerr, sizeof jerr)) {
            const char* root = json_get_str(&d.root, "project", "");
            if (root[0]) snprintf(p->root, sizeof p->root, "%s", root);
            json_free(&d);
        }
    } else if (ev->kind == MEV_OTHER && !strcmp(ev->type, "person_prepared")) {
        JsonDoc d;
        char jerr[64];
        if (json_parse(ev->json, strlen(ev->json), &d, jerr, sizeof jerr)) {
            int id = json_get_int(&d.root, "person_id", 0);
            const JsonValue* list = json_get(&d.root, "projects");
            for (size_t i = 0; i < json_len(list); i++) add_run_take(p, json_str(json_at(list, i), ""), id);
            json_free(&d);
        } else { // cut at the event's size: the takes come from people.json when the job ends
            const char* at = strstr(ev->json, "\"person_id\":");
            p->pending_person = at ? atoi(at + 12) : -1;
        }
    } else if (ev->kind == MEV_COMPLETE && !strcmp(ev->stage, "person")) {
        if (p->pending_person) {
            if (p->pending_person > 0) takes_from_file(ms, p->pending_person);
            p->pending_person = 0;
        }
        if (!person_jobs_left(ms) && !queue_takes(ms)) ms->njobs = ms->head, p->broken = true; // the run fails at its end
    }
}

// The same take folder (".../person_0001/takes/<first>_<end>"): the helper resolves paths, the event keeps backslashes
static bool same_take(const char* a, const char* b) {
    const char* x = a + strlen(a);
    const char* y = b + strlen(b);
    int parts = 0;
    while (x > a && y > b) {
        char cx = x[-1] == '\\' ? '/' : x[-1], cy = y[-1] == '\\' ? '/' : y[-1];
        if (cx != cy) return false;
        if (cx == '/' && ++parts == 3) return true;
        x--, y--;
    }
    return parts >= 2;
}

// person_tracking.prepare_person names a take by its frames: takes/<first:09d>_<end:09d>[_scene_v1]
static void take_range(const char* project, int* first, int* end) {
    const char* at = strstr(project, "takes");
    if (at && strlen(at) >= 25 && (at[5] == '/' || at[5] == '\\') && at[15] == '_') *first = atoi(at + 6), *end = atoi(at + 16);
}

static void read_placed(MocapSession* ms) {
    MsPeople* p = ms->people;
    p->nplaced = 0;
    char path[MSP_PATH + 64], err[256];
    snprintf(path, sizeof path, "%s/tlender_people_scene.json", p->root);
    JsonDoc d;
    bool ok = read_json(path, &d, err, sizeof err);
    for (int t = 0; t < p->nrun; t++) {
        MspPlaced* pl = &p->placed[p->nplaced];
        memset(pl, 0, sizeof *pl);
        snprintf(pl->project, sizeof pl->project, "%s", p->run[t]);
        pl->person = p->run_person[t];
        const MspPerson* q = msp_person(ms, pl->person);
        snprintf(pl->name, sizeof pl->name, "%s", q ? q->name : "Person");
        snprintf(pl->color, sizeof pl->color, "%s", q ? q->color : "#b5b5b5");
        take_range(p->run[t], &pl->first, &pl->end);
        snprintf(pl->error, sizeof pl->error, "%s", ok ? TR("fora da cena comum") : err);
        const JsonValue* rows = ok ? json_get(&d.root, "takes") : NULL;
        for (size_t i = 0; i < json_len(rows); i++) {
            const JsonValue* r = json_at(rows, i);
            if (!same_take(p->run[t], json_get_str(r, "project", ""))) continue;
            pl->first = json_get_int(r, "first", pl->first), pl->end = json_get_int(r, "end", pl->end);
            const JsonValue* m = json_get(r, "transform");
            if (json_len(m) == 4) {
                for (int rr = 0; rr < 4; rr++)
                    for (int c = 0; c < 4; c++) pl->transform[rr * 4 + c] = (float)json_num(json_at(json_at(m, (size_t)rr), (size_t)c), rr == c);
                pl->placed = true, pl->error[0] = 0;
            } else snprintf(pl->error, sizeof pl->error, "%s", json_get_str(r, "error", ""));
            break;
        }
        if (!pl->placed)
            for (int k = 0; k < 16; k++) pl->transform[k] = (k % 5) == 0 ? 1.0f : 0.0f;
        p->nplaced++;
    }
    if (ok) json_free(&d);
}

int msp_queue_end(MocapSession* ms) {
    MsPeople* p = ms->people;
    char err[512];
    if (p->mode == MSP_FIND) {
        char root[MSP_PATH];
        snprintf(root, sizeof root, "%s", p->root[0] ? p->root : ms->project);
        if (!root[0] || !msp_load(ms, root, err, sizeof err)) {
            snprintf(ms->status, sizeof ms->status, TR("Não deu para ler as pessoas achadas: %s"), root[0] ? err : "-");
            return -1;
        }
        return 0;
    }
    if (p->broken) return -1; // ms->status says why
    if (!p->nrun) {
        snprintf(ms->status, sizeof ms->status, "%s", TR("Nenhuma pessoa marcada aparece no corte."));
        return -1;
    }
    if (!p->rig_tried) { // the export makes the rig; when it did not, `rig` does (gui: Prepare Preview)
        p->rig_tried = true;
        int pushed = 0;
        ms->njobs = ms->head = 0;
        for (int t = 0; t < p->nrun; t++) {
            char path[MSP_PATH + 96];
            snprintf(path, sizeof path, "%s/%s_mixamo.json", p->run[t], p->kind);
            if (exists(path)) continue;
            MsJob* j = push(ms, "rig", false);
            if (!j) break;
            arg(j, "--project"), arg(j, "%s", p->run[t]), arg(j, "--result"), arg(j, "%s", p->kind);
            pushed++;
        }
        if (pushed) return 1;
    }
    if (!p->scene_done) { // where the takes stand (scene_camera.py + scene_export.context)
        p->scene_done = true;
        ms->njobs = ms->head = 0;
        MsJob* j = push(ms, "@people", false);
        arg(j, "scene"), arg(j, "%s", p->root), arg(j, "%s", p->kind);
        return 1;
    }
    char root[MSP_PATH];
    snprintf(root, sizeof root, "%s", p->root);
    if (!msp_load(ms, root, err, sizeof err)) {
        snprintf(ms->status, sizeof ms->status, "%s", err);
        return -1;
    }
    // takes without a rig stay out (their stage said why in the console)
    int keep = 0;
    for (int t = 0; t < p->nrun; t++) {
        char path[MSP_PATH + 96];
        snprintf(path, sizeof path, "%s/%s_mixamo.json", p->run[t], p->kind);
        if (!exists(path)) continue;
        if (keep != t) memcpy(p->run[keep], p->run[t], sizeof p->run[0]), p->run_person[keep] = p->run_person[t];
        keep++;
    }
    p->nrun = keep;
    if (!keep) {
        snprintf(ms->status, sizeof ms->status, TR("O resultado %s não ficou pronto."), p->kind);
        return -1;
    }
    read_placed(ms);
    snprintf(ms->project, sizeof ms->project, "%s", p->run[0]);
    return 0;
}

bool msp_start_helper(MocapSession* ms, MsJob* j) {
    char python[1100], script[1100], err[512];
    snprintf(python, sizeof python, "%s/runtime/python.exe", ms->eng.home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_people.py", ms->eng.home);
    const char* argv[MS_MAX_ARGS + 8];
    int n = 0;
    argv[n++] = python, argv[n++] = "-I", argv[n++] = "-X", argv[n++] = "utf8", argv[n++] = "-u", argv[n++] = "-B", argv[n++] = script;
    for (int i = 0; i < j->nargs; i++) argv[n++] = j->args[i];
    ms->job = mocap_engine_start_argv(argv, n, ms->eng.home, err, sizeof err);
    if (!ms->job) {
        snprintf(ms->status, sizeof ms->status, "%s", err);
        return false;
    }
    snprintf(ms->stage, sizeof ms->stage, "people_%s", j->nargs ? j->args[0] : "");
    ms->head++;
    ms->current = ms->total = 0;
    return true;
}

void msp_run_ended(MocapSession* ms, bool ok) {
    MsPeople* p = ms->people;
    if (!p) return;
    remove_requests(p);
    if (p->mode == MSP_NONE) return;
    p->finished = ok ? p->mode : MSP_NONE;
    if (ok && p->mode == MSP_FIND) {
        int n = p->count;
        snprintf(ms->status, sizeof ms->status,
                 n == 1 ? TR("1 pessoa achada. Marque quem reconstruir.") : TR("%d pessoas achadas. Marque quem reconstruir."), n);
    } else if (ok) {
        int people = 0;
        for (int i = 0; i < p->count; i++)
            for (int t = 0; t < p->nplaced; t++)
                if (p->placed[t].person == p->people[i].id) {
                    people++;
                    break;
                }
        snprintf(ms->status, sizeof ms->status, TR("Pronto: %d take(s) de %d pessoa(s)."), p->nplaced, people);
    }
    p->mode = MSP_NONE;
}

// --- Edits ---------------------------------------------------------------------------------------------------------------
// The patch grows while a helper is not running: {"people": [{"id": 1, ...}, ...], "active": n}; each field of a person
// once (the latest value)
static void queue_edit(MocapSession* ms, int id) {
    MsPeople* p = ms->people;
    MspPerson* q = msp_person(ms, id);
    if (!p || !q) return;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "people");
    jw_arr_begin(&w);
    // the whole state of every person: small, and a later edit never undoes an earlier one
    for (int i = 0; i < p->count; i++) {
        jw_obj_begin(&w);
        jw_kint(&w, "id", p->people[i].id);
        jw_kstr(&w, "name", p->people[i].name);
        jw_kbool(&w, "checked", p->people[i].checked);
        jw_kstr(&w, "color", p->people[i].color);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_kint(&w, "active", p->active);
    jw_obj_end(&w);
    if (w.buf && !w.fail && strlen(w.buf) < sizeof p->edit_patch) snprintf(p->edit_patch, sizeof p->edit_patch, "%s", w.buf);
    jw_free(&w);
    msp_poll_edits(ms);
}

void msp_set_checked(MocapSession* ms, int id, bool on) {
    MspPerson* q = msp_person(ms, id);
    if (!q || ms_busy(ms)) return;
    q->checked = on;
    queue_edit(ms, id);
}

void msp_rename(MocapSession* ms, int id, const char* name) {
    MspPerson* q = msp_person(ms, id);
    if (!q || !name || ms_busy(ms)) return;
    while (*name == ' ') name++;
    if (!name[0] || !strcmp(q->name, name)) return;
    snprintf(q->name, sizeof q->name, "%s", name);
    size_t l = strlen(q->name);
    while (l > 0 && q->name[l - 1] == ' ') q->name[--l] = 0;
    queue_edit(ms, id);
}

void msp_set_color(MocapSession* ms, int id, const char* hex) {
    MspPerson* q = msp_person(ms, id);
    if (!q || !hex || strlen(hex) != 7 || hex[0] != '#' || ms_busy(ms)) return;
    snprintf(q->color, sizeof q->color, "%s", hex);
    queue_edit(ms, id);
}

static bool edit_done(MocapSession* ms, bool wait) {
    MsPeople* p = ms->people;
    MocapJob* j = (MocapJob*)p->edit_job;
    if (!j) return true;
    int code = 0;
    double t0 = tl_time_seconds();
    while (!mocap_job_done(j, &code)) {
        if (!wait) return false;
        if (tl_time_seconds() - t0 > 20) {
            mocap_job_cancel(j);
            break;
        }
        tl_sleep_seconds(0.01);
    }
    MocapEvent ev;
    while (mocap_job_next(j, &ev))
        if (ev.kind == MEV_FAILED) snprintf(ms->status, sizeof ms->status, TR("Não deu para salvar a lista de pessoas: %s"), ev.message);
    mocap_job_free(j);
    p->edit_job = NULL;
    return true;
}

void msp_poll_edits(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p || !ms->engine_ok || !p->root[0]) return;
    if (!edit_done(ms, false) || !p->edit_patch[0] || ms_busy(ms)) return;
    char python[1100], script[1100], err[512];
    snprintf(python, sizeof python, "%s/runtime/python.exe", ms->eng.home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_people.py", ms->eng.home);
    const char* argv[] = { python, "-I", "-X", "utf8", "-u", "-B", script, "edit", p->root, p->edit_patch };
    p->edit_job = mocap_engine_start_argv(argv, 10, ms->eng.home, err, sizeof err);
    if (!p->edit_job) snprintf(ms->status, sizeof ms->status, TR("Não deu para salvar a lista de pessoas: %s"), err);
    p->edit_patch[0] = 0;
}

void msp_edits_into_queue(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p || !p->edit_patch[0] || !p->root[0]) return;
    if (strlen(p->edit_patch) + 1 > sizeof ms->jobs[0].args[0] || ms->njobs + 1 > MS_MAX_JOBS || ms->head) { // too long for a job
        msp_flush_edits(ms);
        return;
    }
    memmove(&ms->jobs[1], &ms->jobs[0], sizeof ms->jobs[0] * (size_t)ms->njobs);
    ms->njobs++;
    MsJob* j = &ms->jobs[0];
    memset(j, 0, sizeof *j);
    snprintf(j->stage, sizeof j->stage, "@people");
    arg(j, "edit"), arg(j, "%s", p->root), arg(j, "%s", p->edit_patch);
    p->edit_patch[0] = 0;
}

bool msp_edits_idle(MocapSession* ms) { return !ms->people || edit_done(ms, false); }

void msp_flush_edits(MocapSession* ms) {
    MsPeople* p = ms->people;
    if (!p) return;
    edit_done(ms, true);
    if (p->edit_patch[0] && ms->engine_ok && !ms_busy(ms)) {
        msp_poll_edits(ms);
        edit_done(ms, true);
    }
}
