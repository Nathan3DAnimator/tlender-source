// The mocap engine: RGB MoCap's code inside Tlender, run as one process per stage (mocap_engine.h).
#include "mocap_engine.h"
#include "i18n.h"
#include "io_json.h"
#include "platform.h"
#include "platform_files.h"
#include "updater.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PREFIX "@@MOCAP@@"
#define LOG_TAIL 4096

static bool file_in(const char* dir, const char* rel) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    int64_t sz, mt;
    return tl_file_info(p, &sz, &mt);
}

bool mocap_engine_is_install(const char* dir) {
    return dir && dir[0] && file_in(dir, "worker_boot.py") && file_in(dir, "mocap/worker.py") && file_in(dir, "runtime/python.exe");
}

bool mocap_engine_code_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_MOCAP_ENGINE_CODE");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        if (file_in(out, "_tlender/tlender_home.py")) return true;
    }
    char exe[1024];
    if (update_exe_dir(exe, sizeof exe)) {
        snprintf(out, cap, "%s/mocap_engine", exe);
        if (file_in(out, "_tlender/tlender_home.py")) return true;
    }
    if (cap) out[0] = 0;
    return false;
}

void mocap_engine_default_home(const char* source, char* out, size_t cap) {
    char s[1024];
    snprintf(s, sizeof s, "%s", source ? source : "");
    size_t l = strlen(s);
    while (l > 0 && (s[l - 1] == '/' || s[l - 1] == '\\')) s[--l] = 0;
    while (l > 0 && s[l - 1] != '/' && s[l - 1] != '\\') l--;
    if (l == 0) {
        snprintf(out, cap, "Tlender-Motor");
        return;
    }
    s[l] = 0; // keeps the separator
    snprintf(out, cap, "%sTlender-Motor", s);
}

// One argument for a Windows command line (CommandLineToArgvW / the C runtime's rules): quoted, backslashes doubled
// before a quote, quotes escaped.
static bool append_arg(char* cmd, size_t cap, size_t* l, const char* a) {
    if (*l + 2 >= cap) return false;
    if (*l) cmd[(*l)++] = ' ';
    cmd[(*l)++] = '"';
    for (const char* p = a;; p++) {
        size_t bs = 0;
        while (*p == '\\') bs++, p++;
        size_t need = *p == 0 ? bs * 2 : *p == '"' ? bs * 2 + 2 : bs + 1;
        if (*l + need + 2 >= cap) return false;
        if (*p == 0) {
            for (size_t i = 0; i < bs * 2; i++) cmd[(*l)++] = '\\';
            break;
        }
        if (*p == '"') {
            for (size_t i = 0; i < bs * 2 + 1; i++) cmd[(*l)++] = '\\';
            cmd[(*l)++] = '"';
        } else {
            for (size_t i = 0; i < bs; i++) cmd[(*l)++] = '\\';
            cmd[(*l)++] = *p;
        }
    }
    cmd[(*l)++] = '"';
    cmd[*l] = 0;
    return true;
}

// --- Jobs ---------------------------------------------------------------------------------------------------------------
struct MocapJob {
    TlProcess* p;
    char* buf; // output not split into lines yet
    size_t len, cap;
    char tail[LOG_TAIL];
    bool ended;
    int code;
};

static void tail_add_line(char* tail, const char* line) {
    size_t l = strlen(tail), n = strlen(line);
    if (n + 1 >= LOG_TAIL) line += n - (LOG_TAIL - 2), n = LOG_TAIL - 2;
    if (l + n + 1 >= LOG_TAIL) {
        size_t drop = l + n + 2 - LOG_TAIL;
        const char* nl = strchr(tail + drop, '\n');
        drop = nl ? (size_t)(nl - tail) + 1 : l;
        memmove(tail, tail + drop, l - drop + 1);
        l -= drop;
    }
    memcpy(tail + l, line, n);
    tail[l + n] = '\n';
    tail[l + n + 1] = 0;
}

static void copy_str(char* dst, size_t cap, const char* s) { snprintf(dst, cap, "%s", s ? s : ""); }

void mocap_engine_parse_line(const char* line, MocapEvent* ev) {
    memset(ev, 0, sizeof *ev);
    const char* at = strstr(line, PREFIX);
    if (!at) {
        ev->kind = MEV_LOG;
        copy_str(ev->message, sizeof ev->message, line);
        return;
    }
    const char* js = at + strlen(PREFIX);
    copy_str(ev->json, sizeof ev->json, js);
    JsonDoc d;
    char err[128];
    if (!json_parse(js, strlen(js), &d, err, sizeof err)) {
        ev->kind = MEV_LOG;
        copy_str(ev->message, sizeof ev->message, line);
        return;
    }
    const JsonValue* r = &d.root;
    copy_str(ev->type, sizeof ev->type, json_get_str(r, "type", ""));
    copy_str(ev->stage, sizeof ev->stage, json_get_str(r, "stage", ""));
    const char* msg = json_get_str(r, "message", NULL);
    if (!msg) msg = json_get_str(r, "phase", NULL);
    if (!msg) msg = json_get_str(r, "error", "");
    copy_str(ev->message, sizeof ev->message, msg);
    copy_str(ev->output, sizeof ev->output, json_get_str(r, "output", ""));
    ev->current = json_get_num(r, "current", 0);
    ev->total = json_get_num(r, "total", 0);
    const char* t = ev->type;
    ev->kind = !strcmp(t, "progress") ? MEV_PROGRESS
             : !strcmp(t, "info") ? MEV_INFO
             : !strcmp(t, "complete") ? MEV_COMPLETE
             : (!strcmp(t, "failed") || !strcmp(t, "error")) ? MEV_FAILED
             : !strcmp(t, "blocked") ? MEV_BLOCKED
             : MEV_OTHER;
    json_free(&d);
}

static bool home_python(const MocapEngine* e, char* out, size_t cap) {
    snprintf(out, cap, "%s/runtime/python.exe", e->home);
    int64_t sz, mt;
    return tl_file_info(out, &sz, &mt);
}

static MocapJob* job_start(const char* cmd, const char* cwd, char* err, size_t cap) {
    TlProcess* p = tl_process_start(cmd, cwd, err, cap);
    if (!p) return NULL;
    MocapJob* j = (MocapJob*)calloc(1, sizeof *j);
    if (!j) {
        tl_process_kill(p);
        tl_process_free(p);
        snprintf(err, cap, "%s", TR("Sem memória."));
        return NULL;
    }
    j->p = p;
    return j;
}

MocapJob* mocap_engine_start(const MocapEngine* e, const char* stage, const char* const* args, int nargs, char* err, size_t cap) {
    return mocap_engine_start_env(e, NULL, 0, stage, args, nargs, err, cap);
}

MocapJob* mocap_engine_start_env(const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int nargs,
                                 char* err, size_t cap) {
    if (cap) err[0] = 0;
    char python[1100], script[1100], cmd[16384];
    if (!home_python(e, python, sizeof python)) {
        snprintf(err, cap, TR("A pasta do motor de mocap não está montada: %s"), e->home);
        return NULL;
    }
    snprintf(script, sizeof script, "%s/_tlender/tlender_run.py", e->home);
    size_t l = 0;
    cmd[0] = 0;
    bool ok = append_arg(cmd, sizeof cmd, &l, python);
    const char* flags[] = { "-I", "-X", "utf8", "-u", "-B" };
    for (int i = 0; ok && i < 5; i++) ok = append_arg(cmd, sizeof cmd, &l, flags[i]);
    ok = ok && append_arg(cmd, sizeof cmd, &l, script);
    for (int i = 0; ok && i < nenv; i++) ok = append_arg(cmd, sizeof cmd, &l, "--env") && append_arg(cmd, sizeof cmd, &l, env[i]);
    ok = ok && append_arg(cmd, sizeof cmd, &l, stage);
    for (int i = 0; ok && i < nargs; i++) ok = append_arg(cmd, sizeof cmd, &l, args[i] ? args[i] : "");
    if (!ok) {
        snprintf(err, cap, "%s", TR("Comando longo demais para o motor de mocap."));
        return NULL;
    }
    return job_start(cmd, e->home, err, cap);
}

MocapJob* mocap_engine_start_argv(const char* const* argv, int n, const char* cwd, char* err, size_t cap) {
    if (cap) err[0] = 0;
    char cmd[16384];
    size_t l = 0;
    cmd[0] = 0;
    for (int i = 0; i < n; i++)
        if (!append_arg(cmd, sizeof cmd, &l, argv[i] ? argv[i] : "")) {
            snprintf(err, cap, "%s", TR("Comando longo demais para o motor de mocap."));
            return NULL;
        }
    return job_start(cmd, cwd, err, cap);
}

static void job_pump(MocapJob* j) {
    char chunk[8192];
    size_t n;
    while ((n = tl_process_read(j->p, chunk, sizeof chunk)) > 0) {
        if (j->len + n + 1 > j->cap) {
            size_t nc = j->cap ? j->cap * 2 : 16384;
            while (nc < j->len + n + 1) nc *= 2;
            char* nb = (char*)realloc(j->buf, nc);
            if (!nb) return;
            j->buf = nb, j->cap = nc;
        }
        memcpy(j->buf + j->len, chunk, n);
        j->len += n;
        j->buf[j->len] = 0;
    }
}

bool mocap_job_next(MocapJob* j, MocapEvent* ev) {
    if (!j) return false;
    job_pump(j);
    for (;;) {
        if (!j->len) return false;
        size_t e = 0;
        while (e < j->len && j->buf[e] != '\n' && j->buf[e] != '\r') e++;
        if (e == j->len && !j->ended) return false; // a line still coming (the process has not ended)
        char line[8192];
        size_t n = e < sizeof line - 1 ? e : sizeof line - 1;
        memcpy(line, j->buf, n);
        line[n] = 0;
        size_t skip = e < j->len ? e + 1 : e;
        memmove(j->buf, j->buf + skip, j->len - skip);
        j->len -= skip;
        j->buf[j->len] = 0;
        if (!line[0]) continue;
        mocap_engine_parse_line(line, ev);
        if (ev->kind == MEV_LOG) {
            // progress bars rewrite the line with \r: only whole lines go to the tail
            tail_add_line(j->tail, line);
        }
        return true;
    }
}

bool mocap_job_done(MocapJob* j, int* code) {
    if (!j) return true;
    if (!j->ended && tl_process_done(j->p, &j->code)) {
        job_pump(j);
        j->ended = true;
    }
    if (code) *code = j->code;
    return j->ended;
}

void mocap_job_cancel(MocapJob* j) {
    if (j && !j->ended) tl_process_kill(j->p);
}

void mocap_job_free(MocapJob* j) {
    if (!j) return;
    tl_process_free(j->p);
    free(j->buf);
    free(j);
}

const char* mocap_job_log_tail(const MocapJob* j) { return j ? j->tail : ""; }

static void last_tail_line(const char* tail, char* out, size_t cap) {
    size_t l = strlen(tail);
    while (l > 0 && (tail[l - 1] == '\n' || tail[l - 1] == ' ')) l--;
    size_t s = l;
    while (s > 0 && tail[s - 1] != '\n') s--;
    size_t n = l - s < cap - 1 ? l - s : cap - 1;
    memcpy(out, tail + s, n);
    out[n] = 0;
}

// Runs a job to its end; false when cancelled or it failed (err), *output from "complete".
static bool job_finish(MocapJob* j, MocapEventFn on_event, void* user, char* output, size_t output_cap, char* err, size_t err_cap,
                       char* last_json, size_t last_json_cap) {
    char failed[512] = "";
    bool cancelled = false, completed = false;
    int code = 0;
    MocapEvent ev;
    for (;;) {
        bool done = mocap_job_done(j, &code);
        while (mocap_job_next(j, &ev)) {
            if (ev.kind == MEV_COMPLETE) {
                completed = true;
                if (output && output_cap) copy_str(output, output_cap, ev.output);
            }
            if (ev.kind == MEV_FAILED || ev.kind == MEV_BLOCKED) copy_str(failed, sizeof failed, ev.message);
            if (last_json && ev.kind != MEV_LOG && ev.json[0]) copy_str(last_json, last_json_cap, ev.json);
            if (on_event && !on_event(user, &ev)) {
                cancelled = true;
                mocap_job_cancel(j);
                break;
            }
        }
        if (cancelled || done) break;
        tl_sleep_seconds(0.05);
    }
    if (cancelled) {
        snprintf(err, err_cap, "%s", TR("Cancelado."));
        return false;
    }
    if (code != 0 || failed[0]) {
        char line[512];
        last_tail_line(mocap_job_log_tail(j), line, sizeof line);
        snprintf(err, err_cap, "%s", failed[0] ? failed : line[0] ? line : TR("o processo terminou com erro"));
        return false;
    }
    (void)completed;
    return true;
}

bool mocap_engine_run(const MocapEngine* e, const char* stage, const char* const* args, int nargs, MocapEventFn on_event,
                      void* user, char* output, size_t output_cap, char* err, size_t err_cap) {
    if (output && output_cap) output[0] = 0;
    MocapJob* j = mocap_engine_start(e, stage, args, nargs, err, err_cap);
    if (!j) return false;
    bool ok = job_finish(j, on_event, user, output, output_cap, err, err_cap, NULL, 0);
    mocap_job_free(j);
    return ok;
}

// --- Opening the engine --------------------------------------------------------------------------------------------------
// Runs a helper script that prints one JSON line at the end (tlender_home.py / tlender_run.py --check) and parses it.
static bool run_json(const char* cmd, const char* cwd, JsonDoc* doc, char* err, size_t cap) {
    MocapJob* j = job_start(cmd, cwd, err, cap);
    if (!j) return false;
    char last[2048] = "";
    int code = 0;
    MocapEvent ev;
    for (;;) {
        bool done = mocap_job_done(j, &code);
        while (mocap_job_next(j, &ev))
            if (ev.kind == MEV_LOG && ev.message[0] == '{') copy_str(last, sizeof last, ev.message);
        if (done) break;
        tl_sleep_seconds(0.05);
    }
    char line[512];
    last_tail_line(mocap_job_log_tail(j), line, sizeof line);
    mocap_job_free(j);
    char jerr[128];
    if (!last[0] || !json_parse(last, strlen(last), doc, jerr, sizeof jerr)) {
        snprintf(err, cap, TR("O motor de mocap não respondeu (%d): %s"), code, line);
        return false;
    }
    return true;
}

static bool home_script(const MocapEngine* e, const char* python, bool check, JsonDoc* doc, char* err, size_t cap) {
    char script[1100], cmd[8192];
    snprintf(script, sizeof script, "%s/_tlender/tlender_home.py", e->code);
    size_t l = 0;
    cmd[0] = 0;
    bool ok = append_arg(cmd, sizeof cmd, &l, python) && append_arg(cmd, sizeof cmd, &l, "-I") && append_arg(cmd, sizeof cmd, &l, "-B") &&
              append_arg(cmd, sizeof cmd, &l, script) && append_arg(cmd, sizeof cmd, &l, "--code") && append_arg(cmd, sizeof cmd, &l, e->code) &&
              append_arg(cmd, sizeof cmd, &l, "--source") && append_arg(cmd, sizeof cmd, &l, e->source) &&
              append_arg(cmd, sizeof cmd, &l, "--home") && append_arg(cmd, sizeof cmd, &l, e->home);
    if (ok && check) ok = append_arg(cmd, sizeof cmd, &l, "--check");
    if (!ok) {
        snprintf(err, cap, "%s", TR("Comando longo demais para o motor de mocap."));
        return false;
    }
    return run_json(cmd, NULL, doc, err, cap);
}

bool mocap_engine_open(MocapEngine* e, const char* source, const char* home, char* err, size_t cap) {
    if (cap) err[0] = 0;
    memset(e, 0, sizeof *e);
    copy_str(e->source, sizeof e->source, source);
    if (!mocap_engine_is_install(e->source)) {
        snprintf(err, cap, "%s", TR("Indique a instalação do RGB MoCap em Preferências > IA (a pasta com runtime\\python.exe e worker_boot.py)."));
        return false;
    }
    if (home && home[0]) copy_str(e->home, sizeof e->home, home);
    else mocap_engine_default_home(e->source, e->home, sizeof e->home);
    if (!mocap_engine_code_dir(e->code, sizeof e->code)) {
        snprintf(err, cap, "%s", TR("Falta a pasta mocap_engine ao lado do Tlender (reinstale o pacote)."));
        return false;
    }
    char python[1100];
    snprintf(python, sizeof python, "%s/runtime/python.exe", e->source);
    JsonDoc d;
    if (!home_script(e, python, true, &d, err, cap)) return false;
    bool ok = json_get_bool(&d.root, "ok", false), fresh = json_get_bool(&d.root, "up_to_date", false);
    if (!ok) snprintf(err, cap, "%s", json_get_str(&d.root, "error", TR("erro ao montar o motor de mocap")));
    json_free(&d);
    if (!ok) return false;
    if (fresh) return true;
    if (!home_script(e, python, false, &d, err, cap)) return false;
    ok = json_get_bool(&d.root, "ok", false);
    if (!ok) snprintf(err, cap, TR("Não deu para montar a pasta do motor de mocap: %s"), json_get_str(&d.root, "error", "?"));
    json_free(&d);
    return ok;
}

bool mocap_engine_check(const MocapEngine* e, char* err, size_t cap) {
    if (cap) err[0] = 0;
    char python[1100], script[1100], cmd[4096];
    if (!home_python(e, python, sizeof python)) {
        snprintf(err, cap, TR("A pasta do motor de mocap não está montada: %s"), e->home);
        return false;
    }
    snprintf(script, sizeof script, "%s/_tlender/tlender_run.py", e->home);
    size_t l = 0;
    cmd[0] = 0;
    append_arg(cmd, sizeof cmd, &l, python);
    append_arg(cmd, sizeof cmd, &l, "-I");
    append_arg(cmd, sizeof cmd, &l, "-B");
    append_arg(cmd, sizeof cmd, &l, script);
    append_arg(cmd, sizeof cmd, &l, "--check");
    JsonDoc d;
    if (!run_json(cmd, e->home, &d, err, cap)) return false;
    bool ok = json_get_bool(&d.root, "ok", false);
    if (!ok) snprintf(err, cap, "%s", json_get_str(&d.root, "error", "?"));
    json_free(&d);
    return ok;
}

bool mocap_engine_info(const MocapEngine* e, JsonDoc* doc, char* err, size_t cap) {
    if (cap) err[0] = 0;
    memset(doc, 0, sizeof *doc);
    char python[1100], script[1100], file[1200], cmd[8192];
    if (!home_python(e, python, sizeof python)) {
        snprintf(err, cap, TR("A pasta do motor de mocap não está montada: %s"), e->home);
        return false;
    }
    snprintf(script, sizeof script, "%s/_tlender/tlender_run.py", e->home);
    snprintf(file, sizeof file, "%s/cache/tlender_info.json", e->home);
    tl_remove_file(file);
    size_t l = 0;
    cmd[0] = 0;
    const char* argv[] = { python, "-I", "-X", "utf8", "-B", script, "--info", file };
    for (int i = 0; i < 8; i++)
        if (!append_arg(cmd, sizeof cmd, &l, argv[i])) {
            snprintf(err, cap, "%s", TR("Comando longo demais para o motor de mocap."));
            return false;
        }
    JsonDoc r;
    if (!run_json(cmd, e->home, &r, err, cap)) return false;
    bool ok = json_get_bool(&r.root, "ok", false);
    if (!ok) snprintf(err, cap, "%s", json_get_str(&r.root, "error", "?"));
    json_free(&r);
    if (!ok) return false;
    const uint8_t* data;
    uint64_t size;
    TlFileMap* m = tl_map_file(file, &data, &size);
    if (!m) {
        snprintf(err, cap, TR("O motor de mocap não respondeu (%d): %s"), 0, file);
        return false;
    }
    char jerr[256];
    ok = json_parse((const char*)data, (size_t)size, doc, jerr, sizeof jerr);
    tl_unmap_file(m);
    if (!ok) snprintf(err, cap, "%s", jerr);
    return ok;
}
