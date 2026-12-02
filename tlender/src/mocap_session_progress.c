// The session's queue as the steps of the progress bar (mocap_progress.h): which jobs are which steps, what the people
// workflow will still queue, the step after the export ("Ajustar à imagem").
#include "mocap_session.h"
#include "mocap_progress.h"
#include "mocap_people.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MocapProgress* ms_progress(MocapSession* ms) {
    if (!ms->progress) {
        ms->progress = calloc(1, sizeof(MocapProgress));
        if (ms->progress) mpr_init(ms->progress);
    }
    return ms->progress;
}

void ms_progress_free(MocapSession* ms) {
    free(ms->progress);
    ms->progress = NULL;
}

// The frames a take of this run has (the trim at 30 a second, RGB MoCap's working rate; the people's range)
static int run_frames(const MocapSession* ms) {
    const MsPeople* p = ms->people;
    if (p && (p->mode == MSP_RECONSTRUCT || p->mode == MSP_CORRECT) && p->end_frame > p->first_frame) return p->end_frame - p->first_frame;
    if (p && p->mode == MSP_CORRECT && p->frames > 0) return p->frames;
    double len = ms->end > ms->start ? ms->end - ms->start : 0;
    return len > 0 ? (int)lround(len * 30.0) : 0;
}

static const char* arg_after(const MsJob* j, const char* key) {
    for (int i = 0; i + 1 < j->nargs; i++)
        if (!strcmp(j->args[i], key)) return j->args[i + 1];
    return NULL;
}

// A batch request's phase and how many takes it holds (queue_groups.write_request)
static int request_items(const char* path, char* phase, size_t cap) {
    phase[0] = 0;
    FILE* f = path ? tl_fopen(path, "rb") : NULL;
    if (!f) return 1;
    char buf[1 << 16];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    JsonDoc d;
    char err[64];
    int items = 1;
    if (json_parse(buf, n, &d, err, sizeof err)) {
        snprintf(phase, cap, "%s", json_get_str(&d.root, "phase", ""));
        items = (int)json_len(json_get(&d.root, "jobs"));
        json_free(&d);
    }
    return items > 0 ? items : 1;
}

static int add(MprStep* out, int n, int cap, const char* stage, int frames, int items) {
    if (n >= cap) return n;
    MprStep* s = &out[n];
    memset(s, 0, sizeof *s);
    snprintf(s->stage, sizeof s->stage, "%s", stage);
    s->frames = frames, s->items = items > 0 ? items : 1;
    return n + 1;
}

// The steps one job of the queue is
static int job_steps(const MocapSession* ms, const MsJob* j, MprStep* out, int n, int cap) {
    int frames = run_frames(ms);
    if (!strcmp(j->stage, "@people")) {
        char st[48];
        snprintf(st, sizeof st, "@people_%s", j->nargs ? j->args[0] : "");
        return add(out, n, cap, st, frames, 1);
    }
    size_t l = strlen(j->stage);
    if (l > 6 && !strcmp(j->stage + l - 6, "_batch")) {
        char phase[32];
        int items = request_items(arg_after(j, "--request"), phase, sizeof phase);
        const char* st[4];
        int ns = mpr_batch_stages(j->stage, phase, &st);
        for (int i = 0; i < ns; i++) n = add(out, n, cap, st[i], frames, items);
        return n;
    }
    return add(out, n, cap, j->stage, frames, 1);
}

// What the people workflow queues later: after the last `person`, the model's stages of every take and correct /
// export of each (mocap_people.c queue_takes), then the shared scene
static int people_planned(const MocapSession* ms, MprStep* out, int n, int cap) {
    const MsPeople* p = ms->people;
    if (!p || p->mode == MSP_NONE || p->mode == MSP_FIND) return n;
    int frames = run_frames(ms);
    bool takes_queued = p->mode == MSP_CORRECT;
    for (int i = 0; i < ms->njobs && !takes_queued; i++)
        if (strcmp(ms->jobs[i].stage, "person") && strcmp(ms->jobs[i].stage, "@people")) takes_queued = true;
    if (!takes_queued) {
        int people = 0;
        for (int i = 0; i < p->count; i++) people += p->people[i].checked;
        if (people < 1) people = 1;
        const char* m = ms->set.model;
        if (!strcmp(m, "exmr")) {
            n = add(out, n, cap, "exmr_preprocess", frames, people), n = add(out, n, cap, "exmr_features", frames, people);
            n = add(out, n, cap, "exmr", frames, people);
        } else if (!strcmp(m, "flowhmr")) {
            for (int t = 0; t < people; t++) n = add(out, n, cap, "flow_camera", frames, 1);
            n = add(out, n, cap, "flow_features", frames, people), n = add(out, n, cap, "flowhmr", frames, people);
        } else if (people > 1) n = add(out, n, cap, "features", frames, people), n = add(out, n, cap, "gvhmr", frames, people);
        else n = add(out, n, cap, "gvhmr", frames, 1);
        for (int t = 0; t < people; t++) {
            if (ms->set.correction) n = add(out, n, cap, "correct", frames, 1);
            n = add(out, n, cap, !strcmp(m, "flowhmr") ? "flow_export" : "export", frames, 1);
        }
    }
    if (!p->scene_done) n = add(out, n, cap, "@people_scene", frames, 1);
    return n;
}

// The queued steps: the jobs after the running one, what the people workflow adds, the fit after a single result
static void refresh_queue(MocapSession* ms, const MprStep* first, int nfirst) {
    MocapProgress* p = ms_progress(ms);
    if (!p) return;
    static MprStep steps[MPR_MAX_STEPS];
    int n = 0;
    for (int i = 0; i < nfirst; i++) n = add(steps, n, MPR_MAX_STEPS, first[i].stage, first[i].frames, first[i].items);
    for (int i = ms->head; i < ms->njobs; i++) n = job_steps(ms, &ms->jobs[i], steps, n, MPR_MAX_STEPS);
    bool people = ms->people && ms->people->mode != MSP_NONE;
    n = people_planned(ms, steps, n, MPR_MAX_STEPS);
    if (!people && ms->fit_state == 0) { // ms_fit_poll runs once the rig is there
        bool exports = false;
        for (int i = 0; i < n; i++) exports |= !strcmp(steps[i].stage, "export") || !strcmp(steps[i].stage, "flow_export") || !strcmp(steps[i].stage, "rig");
        if (exports || (p->in_step && (!strcmp(p->step.stage, "export") || !strcmp(p->step.stage, "flow_export"))))
            n = add(steps, n, MPR_MAX_STEPS, "@fit", run_frames(ms), 1);
    }
    mpr_set_queued(p, steps, n);
}

void ms_progress_start(MocapSession* ms) {
    MocapProgress* p = ms_progress(ms);
    if (!p) return;
    mpr_reset(p, tl_time_seconds(), ms->set.model);
    if (ms->engine_ok) {
        char dir[1100];
        snprintf(dir, sizeof dir, "%s/projects", ms->eng.home);
        mpr_learn_projects(p, dir);
    }
    const MsPeople* pe = ms->people;
    bool correct = ms->njobs > 0 && !strcmp(ms->jobs[0].stage, "correct");
    p->title = pe && pe->mode == MSP_FIND ? N_("Mocap: achando pessoas")
               : correct || (pe && pe->mode == MSP_CORRECT) ? N_("Mocap: aplicando a correção")
               : ms->njobs == 0 ? N_("Mocap: ajustando à imagem")
                                : N_("Mocap: reconstruindo em 3D");
    refresh_queue(ms, NULL, 0);
}

void ms_progress_job(MocapSession* ms, int first_job) {
    MocapProgress* p = ms_progress(ms);
    if (!p || !p->active) return;
    double now = tl_time_seconds();
    if (p->in_step) mpr_end(p, now, true);
    MprStep steps[16];
    int n = 0;
    for (int i = first_job; i < ms->head && i < ms->njobs; i++) n = job_steps(ms, &ms->jobs[i], steps, n, 16);
    if (n <= 0) return;
    // the step that runs, then the rest of the queue (the fit after an export needs to know the export runs)
    mpr_begin(p, now, &steps[0]);
    refresh_queue(ms, steps + 1, n - 1);
}

void ms_progress_event(MocapSession* ms, const struct MocapEvent* ev) {
    MocapProgress* p = ms->progress;
    if (p && p->active) mpr_event(p, ev, tl_time_seconds());
}

void ms_progress_job_end(MocapSession* ms, bool ok) {
    MocapProgress* p = ms->progress;
    if (p && p->active && p->in_step) mpr_end(p, tl_time_seconds(), ok);
}

// The step after the export (a thread of Tlender's): its progress comes from ms->current / total
void ms_progress_fit(MocapSession* ms) {
    MocapProgress* p = ms_progress(ms);
    if (!p) return;
    double now = tl_time_seconds();
    if (!p->active) { // "Ajustar à imagem" alone (ms_fit_only)
        mpr_reset(p, now, ms->set.model);
        p->title = N_("Mocap: ajustando à imagem");
    }
    if (!p->in_step || strcmp(p->step.stage, "@fit")) {
        if (p->in_step) mpr_end(p, now, true);
        MprStep s;
        memset(&s, 0, sizeof s);
        snprintf(s.stage, sizeof s.stage, "@fit");
        s.frames = run_frames(ms), s.items = 1;
        mpr_set_queued(p, NULL, 0);
        mpr_begin(p, now, &s);
    }
    p->current = ms->total > 0 ? ms->current : 0, p->total = ms->total;
}

void ms_progress_finish(MocapSession* ms, bool ok) {
    MocapProgress* p = ms->progress;
    if (!p) return;
    if (p->in_step) mpr_end(p, tl_time_seconds(), ok);
    mpr_finish(p);
}
