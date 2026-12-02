// "Export..." of the Mocap tab and the tab's job runner (mocap_export.h, plan RG4).
#include "mocap_export.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "platform_files.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mex_defaults(MocapExportOptions* o) {
    memset(o, 0, sizeof *o); // FBX generic, T-pose, no reference frame (the dialog's defaults)
}

bool mex_ue5_available(const char* home) {
    char p[1300];
    snprintf(p, sizeof p, "%s/third_party/ue5_mannequin/reference.json", home);
    uint64_t sz;
    int64_t mt;
    bool dir;
    return home && home[0] && tl_file_stat(p, &sz, &mt, &dir) && !dir;
}

const char* mex_stage(const MocapExportOptions* o) { return o->bvh ? "copy_bvh" : "save_fbx"; }
const char* mex_extension(const MocapExportOptions* o) { return o->bvh ? "bvh" : "fbx"; }

static char* read_text(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (b) b[n] = 0, *len = (size_t)n;
    return b;
}

bool mex_source(const char* project, const char* kind, char* out, size_t cap, char* err, size_t ecap) {
    char p[1300];
    snprintf(p, sizeof p, "%s/%s_mixamo.json", project, kind);
    size_t n;
    char* t = read_text(p, &n);
    JsonDoc d;
    char jerr[128];
    if (!t || !json_parse(t, n, &d, jerr, sizeof jerr)) {
        free(t);
        snprintf(err, ecap, TR("O resultado %s não está pronto para exportar (falta %s)."), kind, p);
        return false;
    }
    free(t);
    const char* bvh = json_get_str(&d.root, "bvh_file", "");
    bool ok = bvh[0] && !strpbrk(bvh, "/\\");
    if (ok) snprintf(out, cap, "%s\\%s", project, bvh);
    else snprintf(err, ecap, TR("O resultado %s não está pronto para exportar (falta %s)."), kind, "bvh_file");
    json_free(&d);
    return ok;
}

static void hex_id(char out[33]) {
    static uint64_t s;
    if (!s) s = (uint64_t)(tl_time_seconds() * 1e9) ^ (uint64_t)(uintptr_t)&s ^ 0xD1B54A32D192ED03ull;
    for (int i = 0; i < 32; i += 16) {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        snprintf(out + i, 17, "%016llx", (unsigned long long)s);
    }
    out[32] = 0;
}

// The absolute path with Windows separators (Python's Path.resolve() of the project, the origin group)
static void win_path(const char* in, char* out, size_t cap) {
    snprintf(out, cap, "%s", in);
    for (char* p = out; *p; p++)
        if (*p == '/') *p = '\\';
}

bool mex_write_request(const char* project, const char* kind, const char* target, const MocapExportOptions* o, char* request,
                       size_t rcap, char* err, size_t ecap) {
    char source[1300], proj[1100], tgt[1100];
    if (!mex_source(project, kind, source, sizeof source, err, ecap)) return false;
    const char* dot = strrchr(target, '.');
    char ext[8] = "";
    for (int i = 0; dot && i < 7 && dot[1 + i]; i++) ext[i] = (char)(dot[1 + i] >= 'A' && dot[1 + i] <= 'Z' ? dot[1 + i] + 32 : dot[1 + i]), ext[i + 1] = 0;
    if (!dot || strcmp(ext, mex_extension(o))) {
        snprintf(err, ecap, TR("Escolha um arquivo .%s."), mex_extension(o));
        return false;
    }
    win_path(project, proj, sizeof proj);
    win_path(target, tgt, sizeof tgt);
    win_path(source, source, sizeof source);
    char id[33];
    hex_id(id);
    snprintf(request, rcap, "%s\\.fbx-export-%s.json", proj, id);
    bool ue5 = !o->bvh && o->ue5;
    JsonWriter w;
    jw_init(&w);
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_key(&w, "project"), jw_str(&w, proj);
    jw_key(&w, "kind"), jw_str(&w, kind);
    jw_key(&w, "source"), jw_str(&w, source);
    jw_key(&w, "target"), jw_str(&w, tgt);
    jw_key(&w, "rig_name"), jw_str(&w, o->rig_name[0] ? o->rig_name : "SourceAnimation");
    jw_key(&w, "prepend_tpose"), jw_bool(&w, o->prepend_tpose && !ue5);
    jw_key(&w, "export_face"), jw_bool(&w, o->export_face);
    jw_key(&w, "face_format"), jw_str(&w, o->face_csv ? "livelink_csv" : "txt");
    jw_key(&w, "smooth_face"), jw_bool(&w, o->smooth_face);
    jw_key(&w, "bvh_profile"), jw_str(&w, o->bvh && o->biped ? "biped" : "generic");
    if (!o->bvh) {
        jw_key(&w, "fbx_profile"), jw_str(&w, ue5 ? "ue5_mannequin" : "generic");
        if (ue5) {
            jw_key(&w, "ue5_target"), jw_str(&w, o->ue5_quinn ? "quinn" : "manny");
            jw_key(&w, "ue5_in_place"), jw_bool(&w, o->ue5_in_place);
            jw_key(&w, "ue5_include_mesh"), jw_bool(&w, o->ue5_mesh);
        } else {
            jw_key(&w, "fbx_compatibility"), jw_bool(&w, false);
            jw_key(&w, "fbx_rest_pose"), jw_str(&w, o->rest_a ? "a" : "t");
        }
    }
    jw_key(&w, "place_at_origin"), jw_bool(&w, o->place_at_origin && !ue5);
    jw_key(&w, "symmetric_rest"), jw_bool(&w, o->symmetric_rest && !ue5);
    jw_key(&w, "origin_group"), jw_str(&w, proj);
    jw_key(&w, "animate_camera"), jw_bool(&w, true);
    jw_key(&w, "background_refine"), jw_bool(&w, false);
    jw_key(&w, "camera_translation_scale"), jw_float(&w, 1.0);
    jw_obj_end(&w);
    jw_arr_end(&w);
    bool ok = !w.fail && w.buf;
    if (ok) {
        FILE* f = tl_fopen(request, "wb");
        ok = f && fwrite(w.buf, 1, w.len, f) == w.len;
        if (f) ok = fclose(f) == 0 && ok;
    }
    jw_free(&w);
    if (!ok) snprintf(err, ecap, TR("Não deu para gravar %s."), request);
    return ok;
}

void mex_cleanup(const char* request, const char* target) {
    if (!request || !request[0]) return;
    // <folder>/.<name>.rgbmocap-<request stem>.partial
    const char* rb = request;
    for (const char* p = request; *p; p++)
        if (*p == '/' || *p == '\\') rb = p + 1;
    char stem[200];
    snprintf(stem, sizeof stem, "%s", rb);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    if (target && target[0]) {
        const char* tb = target;
        for (const char* p = target; *p; p++)
            if (*p == '/' || *p == '\\') tb = p + 1;
        char partial[1400];
        snprintf(partial, sizeof partial, "%.*s.%s.rgbmocap-%s.partial", (int)(tb - target), target, tb, stem);
        tl_remove_file(partial);
    }
    tl_remove_file(request);
}

// --- The job runner -----------------------------------------------------------------------------------------------------
static void console_add(MocapTask* t, const char* line) {
    size_t l = strlen(t->console), n = strlen(line);
    if (n + 2 >= sizeof t->console) return;
    if (l + n + 2 >= sizeof t->console) {
        size_t drop = l + n + 2 - sizeof t->console;
        const char* nl = strchr(t->console + drop, '\n');
        drop = nl ? (size_t)(nl - t->console) + 1 : l;
        memmove(t->console, t->console + drop, l - drop + 1);
        l -= drop;
    }
    memcpy(t->console + l, line, n);
    t->console[l + n] = '\n';
    t->console[l + n + 1] = 0;
}

bool mtask_busy(const MocapTask* t) { return t->state == MT_RUNNING; }

bool mtask_start(MocapTask* t, const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int n) {
    if (mtask_busy(t)) return false;
    char err[512] = "";
    t->console[0] = t->output[0] = 0;
    t->current = t->total = 0;
    snprintf(t->stage, sizeof t->stage, "%s", stage);
    t->job = mocap_engine_start_env(e, env, nenv, stage, args, n, err, sizeof err);
    if (!t->job) {
        t->state = MT_FAILED;
        snprintf(t->status, sizeof t->status, "%s", err);
        t->serial++;
        return false;
    }
    t->state = MT_RUNNING;
    t->status[0] = 0;
    char line[96];
    snprintf(line, sizeof line, "> %s", stage);
    console_add(t, line);
    return true;
}

void mtask_cancel(MocapTask* t) {
    if (!mtask_busy(t)) return;
    if (t->job) mocap_job_cancel(t->job), mocap_job_free(t->job), t->job = NULL;
    t->state = MT_CANCELLED;
    snprintf(t->status, sizeof t->status, "%s", TR("Cancelado."));
    t->serial++;
}

bool mtask_poll(MocapTask* t) {
    if (!mtask_busy(t) || !t->job) return false;
    int code = 0;
    bool done = mocap_job_done(t->job, &code), changed = false, failed = false;
    MocapEvent ev;
    while (mocap_job_next(t->job, &ev)) {
        changed = true;
        switch (ev.kind) {
        case MEV_PROGRESS:
            t->current = ev.current, t->total = ev.total;
            if (ev.message[0]) snprintf(t->status, sizeof t->status, "%s", ev.message);
            break;
        case MEV_COMPLETE: snprintf(t->output, sizeof t->output, "%s", ev.output); break;
        case MEV_FAILED:
        case MEV_BLOCKED:
            failed = true;
            snprintf(t->status, sizeof t->status, "%s", ev.message);
            console_add(t, ev.message);
            break;
        case MEV_INFO:
        case MEV_LOG: console_add(t, ev.message); break;
        default: break;
        }
    }
    if (done) {
        if (code != 0 || failed) {
            if (!failed) {
                const char* tail = mocap_job_log_tail(t->job);
                size_t l = strlen(tail);
                while (l > 0 && (tail[l - 1] == '\n' || tail[l - 1] == '\r')) l--;
                size_t s = l;
                while (s > 0 && tail[s - 1] != '\n') s--;
                snprintf(t->status, sizeof t->status, TR("%s falhou (%d): %.*s"), t->stage, code, (int)(l - s), tail + s);
            }
            t->state = MT_FAILED;
        } else {
            t->state = MT_DONE;
            snprintf(t->status, sizeof t->status, "%s", TR("Pronto."));
        }
        mocap_job_free(t->job);
        t->job = NULL;
        t->serial++;
        changed = true;
    }
    return changed;
}

MtState mtask_run(MocapTask* t, const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int n,
                  double timeout_s) {
    if (!mtask_start(t, e, env, nenv, stage, args, n)) return t->state;
    double t0 = tl_time_seconds();
    while (mtask_busy(t)) {
        if (!mtask_poll(t)) tl_sleep_seconds(0.05);
        if (timeout_s > 0 && tl_time_seconds() - t0 > timeout_s) mtask_cancel(t);
    }
    return t->state;
}
