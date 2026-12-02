// The Mocap tab's progress (mocap_progress.h): RGB MoCap's TaskProgress, the estimates from earlier projects.
#include "mocap_progress.h"
#include "mocap_engine.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "platform_files.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A worker process starts Python and imports its libraries before the stage's own clock runs: project.json's
// `elapsed` leaves that out (measured on the user's PC: track 52.8 s inside, 55.7 s from the process start; a batch
// spends ~14 s importing PyTorch before its first item)
#define MPR_PROCESS_SECONDS 4.0

void mpr_init(MocapProgress* p) { memset(p, 0, sizeof *p); }

void mpr_reset(MocapProgress* p, double now, const char* model) {
    p->active = true;
    p->started = now;
    p->completed = 0;
    p->in_step = false;
    p->nqueued = 0;
    p->shown = 0;
    p->cached = false;
    snprintf(p->model, sizeof p->model, "%s", model ? model : "");
}

void mpr_finish(MocapProgress* p) {
    p->active = false;
    p->in_step = false;
    p->nqueued = 0;
}

// --- Estimates -------------------------------------------------------------------------------------------------------
// Measured on the user's PC (RTX 3060, the ExMR of Todos.mp4: 90 and 120 frames at 30 a second, from the process start):
// what a step costs when no earlier project says, seconds = a + b * frames
typedef struct MprDefault {
    const char* stage;
    double a, b;
} MprDefault;
static const MprDefault DEFAULTS[] = {
    { "@rotate", 2, 0.03 },        { "prepare", 6, 0.06 },        { "track", 30, 0.2 },          { "exmr_preprocess", 30, 0.75 },
    { "exmr_features", 20, 0.55 }, { "exmr", 4, 0.06 },           { "correct", 6, 0.04 },        { "export", 6, 0.03 },
    { "flow_export", 6, 0.03 },    { "rig", 8, 0.12 },            { "@fit", 5, 0.01 },           { "people", 25, 0.15 },
    { "sam31_people", 40, 0.3 },   { "person", 3, 0 },            { "@people_scene", 3, 0 },     { "flow_camera", 20, 0.3 },
    { "flow_features", 30, 0.8 },  { "flowhmr", 15, 0.2 },        { "gvhmr", 40, 0.6 },          { "features", 30, 0.5 },          { "face_track", 10, 0.05 },
};

static const MprDefault* default_of(const char* stage) {
    for (size_t i = 0; i < sizeof DEFAULTS / sizeof DEFAULTS[0]; i++)
        if (!strcmp(DEFAULTS[i].stage, stage)) return &DEFAULTS[i];
    return NULL;
}

static MprFit* fit_of(MocapProgress* p, const char* model, const char* stage, bool add) {
    for (int i = 0; i < p->nfits; i++)
        if (!strcmp(p->fits[i].stage, stage) && !strcmp(p->fits[i].model, model)) return &p->fits[i];
    if (!add) return NULL;
    if (p->nfits >= MPR_HISTORY) memmove(p->fits, p->fits + 1, sizeof p->fits[0] * (MPR_HISTORY - 1)), p->nfits--; // the oldest goes
    MprFit* f = &p->fits[p->nfits++];
    memset(f, 0, sizeof *f);
    snprintf(f->model, sizeof f->model, "%s", model);
    snprintf(f->stage, sizeof f->stage, "%s", stage);
    return f;
}

void mpr_learn(MocapProgress* p, const char* model, const char* stage, int frames, double seconds) {
    if (!(seconds >= 1.0 && seconds <= 7 * 86400.0) || frames < 0) return; // RGB MoCap's sane range (task_descriptor)
    MprFit* f = fit_of(p, model ? model : "", stage, true);
    double x = frames, y = seconds;
    f->n += 1, f->sx += x, f->sy += y, f->sxx += x * x, f->sxy += x * y;
}

double mpr_estimate(const MocapProgress* p, const char* model, const char* stage, int frames, int items) {
    if (items < 1) items = 1;
    const MprDefault* d = default_of(stage);
    MprFit* f = fit_of((MocapProgress*)p, model ? model : "", stage, false);
    double x = frames > 0 ? frames : 0, est = -1;
    if (f && f->n >= 1) {
        double den = f->n * f->sxx - f->sx * f->sx, a = -1, b = -1;
        if (f->n >= 2 && den > 1e-9 * (f->sxx + 1)) { // two lengths at least: the line through them
            b = (f->n * f->sxy - f->sx * f->sy) / den;
            a = (f->sy - b * f->sx) / f->n;
        }
        if (!(a >= 0 && b >= 0)) { // one length (or a line that makes no sense): the default's fixed part, the rest per frame
            double mx = f->sx / f->n, my = f->sy / f->n;
            a = d ? fmin(d->a, my * 0.8) : 0;
            b = mx > 0 ? (my - a) / mx : 0;
            if (mx <= 0) a = my, b = 0;
        }
        est = a + b * x;
    } else if (d) est = d->a + d->b * x;
    return est >= 0 ? est * items : -1;
}

typedef struct LearnWalk {
    MocapProgress* p;
    char dir[1200];
    int depth, files, found;
} LearnWalk;

static void learn_file(LearnWalk* w, const char* path) {
    uint64_t size = 0;
    int64_t mt;
    bool is_dir;
    if (!tl_file_stat(path, &size, &mt, &is_dir) || is_dir || size > 4u * 1024 * 1024) return;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return;
    char* t = malloc((size_t)size + 1);
    size_t n = t ? fread(t, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!t) return;
    t[n] = 0;
    JsonDoc d;
    char err[64];
    if (json_parse(t, n, &d, err, sizeof err)) {
        const JsonValue* st = json_get(&d.root, "stages");
        int frames = json_get_int(&d.root, "frames", -1);
        const char* model = json_get_str(json_get(&d.root, "pipeline"), "model", "");
        if (st && st->type == JSON_OBJECT && frames > 0 && model[0])
            for (uint32_t i = 0; i < st->count; i++) {
                const JsonValue* s = &st->members[i].value;
                double el = json_get_num(s, "elapsed", -1);
                const char* status = json_get_str(s, "status", "complete");
                if (el >= 1 && !strcmp(status, "complete")) {
                    mpr_learn(w->p, model, st->members[i].key, frames, el + MPR_PROCESS_SECONDS);
                    w->found++;
                }
            }
        json_free(&d);
    }
    free(t);
}

static void learn_entry(void* user, const TlDirEntry* e) {
    LearnWalk* w = user;
    if (++w->files > 20000) return;
    if (!e->is_dir) {
        if (!strcmp(e->name, "project.json")) {
            char p[1400];
            snprintf(p, sizeof p, "%s/%s", w->dir, e->name);
            learn_file(w, p);
        }
        return;
    }
    // the project tree: <stem>_project/<model>/[clips/<range>/][people/<gen>/person_XXXX/[takes/<range>/]]; the frame
    // folders and caches hold thousands of files and no project
    if (w->depth >= 8 || e->name[0] == '.' || strstr(e->name, "frames") || !strcmp(e->name, "cache") || !strcmp(e->name, "preview")) return;
    LearnWalk sub = *w;
    snprintf(sub.dir, sizeof sub.dir, "%s/%s", w->dir, e->name);
    sub.depth = w->depth + 1;
    tl_dir_walk(sub.dir, learn_entry, &sub);
    w->files = sub.files, w->found = sub.found;
}

int mpr_learn_projects(MocapProgress* p, const char* dir) {
    if (p->learned || !dir || !dir[0]) return 0;
    p->learned = true;
    LearnWalk w;
    memset(&w, 0, sizeof w);
    w.p = p;
    snprintf(w.dir, sizeof w.dir, "%s", dir);
    tl_dir_walk(dir, learn_entry, &w);
    return w.found;
}

// --- Steps -----------------------------------------------------------------------------------------------------------
void mpr_begin(MocapProgress* p, double now, const MprStep* step) {
    p->in_step = true;
    p->step = *step;
    if (p->step.items < 1) p->step.items = 1;
    p->step_started = now;
    p->estimate = mpr_estimate(p, p->model, step->stage, step->frames, p->step.items);
    p->current = p->total = 0;
    p->phase[0] = p->message[0] = 0;
    p->nsamples = 0;
    p->rate = 0;
    p->item = 1, p->items = p->step.items;
    p->cached = false;
}

void mpr_end(MocapProgress* p, double now, bool ok) {
    if (!p->in_step) return;
    double el = now - p->step_started;
    if (ok && !p->cached && el >= 1.0) mpr_learn(p, p->model, p->step.stage, p->step.frames, el / (p->step.items > 0 ? p->step.items : 1));
    if (ok && mpr_stage_counts(p->step.stage)) p->completed++;
    p->in_step = false;
}

void mpr_set_queued(MocapProgress* p, const MprStep* steps, int n) {
    if (n > MPR_MAX_STEPS) n = MPR_MAX_STEPS;
    p->nqueued = 0;
    for (int i = 0; i < n; i++)
        if (mpr_stage_counts(steps[i].stage)) p->queued[p->nqueued++] = steps[i];
}

// A string field of an event's JSON ("phase": "...") without parsing it all (the event may be cut at its size)
static void json_field(const char* json, const char* key, char* out, size_t cap) {
    out[0] = 0;
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\": \"", key);
    const char* at = strstr(json, pat);
    if (!at) return;
    at += strlen(pat);
    size_t l = 0;
    for (; at[0] && at[0] != '"' && l + 1 < cap; at++) {
        if (at[0] == '\\' && at[1]) at++;
        out[l++] = at[0];
    }
    out[l] = 0;
}

static int json_int_field(const char* json, const char* key, int def) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\": ", key);
    const char* at = strstr(json, pat);
    return at ? atoi(at + strlen(pat)) : def;
}

static void restart_rate(MocapProgress* p) {
    p->nsamples = 0;
    p->rate = 0;
}

void mpr_event(MocapProgress* p, const MocapEvent* ev, double now) {
    if (!p->active || !p->in_step) return;
    if (ev->kind == MEV_PROGRESS) {
        double cur = ev->current, tot = ev->total;
        if (!isfinite(cur) || !isfinite(tot) || tot < 0) return;
        cur = tot > 0 ? fmax(0, fmin(cur, tot)) : 0;
        char phase[128];
        json_field(ev->json, "phase", phase, sizeof phase);
        if (!phase[0]) snprintf(phase, sizeof phase, "%s", ev->message);
        char key[160];
        snprintf(key, sizeof key, "%s|%.0f", phase, tot);
        if (strcmp(key, p->phase) || cur < p->current) snprintf(p->phase, sizeof p->phase, "%s", key), restart_rate(p);
        if (ev->message[0]) snprintf(p->message, sizeof p->message, "%s", ev->message);
        p->current = cur, p->total = tot;
        // positive observations only: the model's loading is not part of the measured rate (task_progress.py)
        if (tot > 0 && cur > 0 && (!p->nsamples || cur > p->sample_c[p->nsamples - 1])) {
            if (p->nsamples == 12) memmove(p->sample_t, p->sample_t + 1, sizeof(double) * 11), memmove(p->sample_c, p->sample_c + 1, sizeof(double) * 11), p->nsamples--;
            p->sample_t[p->nsamples] = now, p->sample_c[p->nsamples] = cur, p->nsamples++;
            double dt = now - p->sample_t[0], units = cur - p->sample_c[0];
            if (dt >= 1 && units > 0) p->rate = units / dt;
        }
    } else if (ev->kind == MEV_OTHER && !strcmp(ev->type, "batch_item_start")) {
        int index = json_int_field(ev->json, "index", 1), count = json_int_field(ev->json, "count", 1);
        if (ev->stage[0] && strcmp(ev->stage, p->step.stage)) { // the batch moved to its next stage: the next step
            MprStep next = p->step;
            snprintf(next.stage, sizeof next.stage, "%s", ev->stage);
            next.items = count > 0 ? count : 1;
            if (p->nqueued && !strcmp(p->queued[0].stage, ev->stage)) {
                next = p->queued[0];
                memmove(p->queued, p->queued + 1, sizeof p->queued[0] * (size_t)--p->nqueued);
            }
            mpr_end(p, now, true);
            mpr_begin(p, now, &next);
        }
        p->item = index > 0 ? index : 1, p->items = count > 0 ? count : 1;
        p->current = p->total = 0;
        p->message[0] = 0;
        restart_rate(p);
    } else if (ev->kind == MEV_COMPLETE) {
        if ((!ev->stage[0] || !strcmp(ev->stage, p->step.stage)) && strstr(ev->json, "\"cached\": true")) p->cached = true;
    }
}

void mpr_status(MocapProgress* p, double now, MprStatus* o) {
    memset(o, 0, sizeof *o);
    o->remaining = -1;
    o->step_fraction = -1;
    o->active = p->active;
    if (!p->active) return;
    o->elapsed = now - p->started;
    o->steps = p->completed + (p->in_step && mpr_stage_counts(p->step.stage) ? 1 : 0) + p->nqueued;
    o->step = p->completed + 1;
    if (o->steps < o->step) o->steps = o->step;
    // between two jobs (one ended, the next not started yet) the next step is the one shown: the bar keeps its place
    const char* next = p->in_step ? p->step.stage : p->nqueued ? p->queued[0].stage : NULL;
    snprintf(o->label, sizeof o->label, "%s", next ? mpr_stage_label(next) : TR("Preparando"));
    snprintf(o->message, sizeof o->message, "%s", p->in_step ? p->message : "");
    o->item = p->in_step ? p->item : 1, o->items = p->in_step ? p->items : 1;
    double ran = now - p->step_started;
    bool measured = p->in_step && p->total > 0 && p->current > 0;
    float f = measured ? (float)(p->current / p->total) : -1.0f;
    if (p->in_step && p->items > 1) f = ((float)(p->item - 1) + (f > 0 ? f : 0)) / (float)p->items;
    o->step_fraction = f;
    // the step's time left: the rate the worker's counts show (fresh: a stall must not keep promising), else the estimate
    double left = p->in_step ? -1 : 0;
    if (!p->in_step) {
    } else if (p->items <= 1 && p->rate > 0 && p->total > p->current && p->nsamples && now - p->sample_t[p->nsamples - 1] <= 10)
        left = (p->total - p->current) / p->rate;
    else if (p->estimate >= 0) {
        left = p->estimate - ran;
        if (left < 1) left = measured && p->current >= p->total ? 1 : -1; // finishing, or slower than ever before
    }
    if (p->in_step && left < 0 && measured && p->current >= p->total) left = 1;
    double queued = 0;
    bool known = left >= 0;
    for (int i = 0; i < p->nqueued && known; i++) {
        double e = mpr_estimate(p, p->model, p->queued[i].stage, p->queued[i].frames, p->queued[i].items);
        if (e < 0) known = false;
        queued += e;
    }
    if (known) o->remaining = left + queued, o->remaining_total = true;
    else if (left >= 0) o->remaining = left;
    // the whole queue: the time it ran over the time it will take; without that, the steps done
    float all;
    if (known && o->elapsed + o->remaining > 0) all = (float)(o->elapsed / (o->elapsed + o->remaining));
    else all = ((float)p->completed + (f > 0 ? f : 0)) / (float)(o->steps > 0 ? o->steps : 1);
    if (all > 0.99f) all = 0.99f;
    if (all < p->shown) all = p->shown;
    p->shown = all;
    o->fraction = all;
}

// --- Words ----------------------------------------------------------------------------------------------------------
bool mpr_stage_counts(const char* s) {
    return s && s[0] && strcmp(s, "@people_options") && strcmp(s, "@people") && strcmp(s, "@people_edit") && strcmp(s, "@setjson");
}

const char* mpr_stage_label(const char* s) {
    static const struct {
        const char *stage, *label;
    } L[] = {
        { "@rotate", N_("Girar o vídeo") },
        { "prepare", N_("Preparar o vídeo") },
        { "track", N_("Rastrear a pessoa") },
        { "people", N_("Achar pessoas") },
        { "sam31_people", N_("Achar pessoas (SAM 3.1)") },
        { "person", N_("Preparar a pessoa") },
        { "exmr_preprocess", N_("ExMR: pontos 2D do corpo") },
        { "exmr_features", N_("ExMR: recursos do corpo e das mãos") },
        { "exmr", N_("ExMR: reconstruir em 3D") },
        { "flow_camera", N_("FlowHMR: câmera") },
        { "flow_features", N_("FlowHMR: recursos") },
        { "flowhmr", N_("FlowHMR: reconstruir em 3D") },
        { "features", N_("GVHMR: recursos") },
        { "gvhmr", N_("GVHMR: reconstruir em 3D") },
        { "correct", N_("Corrigir contatos") },
        { "export", N_("Montar o esqueleto") },
        { "flow_export", N_("Montar o esqueleto") },
        { "rig", N_("Montar o esqueleto") },
        { "@fit", N_("Ajustar à imagem") },
        { "@people_scene", N_("Montar a cena comum") },
        { "@people_options", N_("Preparar as pessoas") },
        { "@people_edit", N_("Salvar a lista de pessoas") },
        { "@setjson", N_("Salvar a correção") },
        { "face_track", N_("Rastrear o rosto") },
    };
    for (size_t i = 0; i < sizeof L / sizeof L[0]; i++)
        if (!strcmp(L[i].stage, s)) return TR(L[i].label);
    return s;
}

int mpr_batch_stages(const char* stage, const char* phase, const char* (*out)[4]) {
    bool all = !phase || !phase[0] || !strcmp(phase, "all");
    int n = 0;
    if (!strcmp(stage, "exmr_batch")) {
        if (all || !strcmp(phase, "exmr_preprocess")) (*out)[n++] = "exmr_preprocess";
        if (all || !strcmp(phase, "body") || !strcmp(phase, "hand")) (*out)[n++] = "exmr_features";
        if (all || !strcmp(phase, "exmr")) (*out)[n++] = "exmr";
    } else if (!strcmp(stage, "flow_batch")) {
        if (all || !strcmp(phase, "flow_features")) (*out)[n++] = "flow_features";
        if (all || !strcmp(phase, "flowhmr")) (*out)[n++] = "flowhmr";
    } else if (!strcmp(stage, "gvhmr_batch")) { // its phases pose and features are the stage `features`
        if (all || !strcmp(phase, "pose") || !strcmp(phase, "features")) (*out)[n++] = "features";
        if (all || !strcmp(phase, "gvhmr")) (*out)[n++] = "gvhmr";
    }
    else (*out)[n++] = stage;
    return n;
}
