// Preferences > AI > Mocap: the installation, the engine folder, the model manager and the installer (mocap_manager.h).
#include "mocap_manager.h"
#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static void copy_str(char* dst, size_t cap, const char* s) { snprintf(dst, cap, "%s", s ? s : ""); }

static bool exists(const char* path) {
    int64_t sz, mt;
    return tl_file_info(path, &sz, &mt);
}

// --- The installation ----------------------------------------------------------------------------------------------------
#ifdef _WIN32
// Fixed drives ("C:" ... "Z:"), in order
static int fixed_drives(char letters[26]) {
    DWORD mask = GetLogicalDrives();
    int n = 0;
    for (int i = 2; i < 26; i++) { // from C:
        if (!(mask & (1u << i))) continue;
        wchar_t root[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
        if (GetDriveTypeW(root) == DRIVE_FIXED) letters[n++] = (char)('A' + i);
    }
    return n;
}
#endif

static bool try_source(const char* dir, char* out, size_t cap) {
    if (!dir || !dir[0] || !mocap_engine_is_install(dir)) return false;
    copy_str(out, cap, dir);
    size_t l = strlen(out);
    while (l > 3 && (out[l - 1] == '/' || out[l - 1] == '\\')) out[--l] = 0;
    return true;
}

bool mocap_manager_find_source(const char* hint, char* out, size_t cap) {
    if (cap) out[0] = 0;
    if (try_source(hint, out, cap)) return true;
    const char* list = getenv("TLENDER_MOCAP_SEARCH");
    if (list && list[0]) {
        char buf[4096];
        copy_str(buf, sizeof buf, list);
        for (char* tok = strtok(buf, ";"); tok; tok = strtok(NULL, ";"))
            if (try_source(tok, out, cap)) return true;
        return false;
    }
#ifdef _WIN32
    char letters[26];
    int n = fixed_drives(letters);
    const char* rel[] = { "toyxyz_RGBMocap", "Mocap\\toyxyz_RGBMocap", "RGBMocap", "Mocap\\RGBMocap" };
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 4; k++) {
            char dir[64];
            snprintf(dir, sizeof dir, "%c:\\%s", letters[i], rel[k]);
            if (try_source(dir, out, cap)) return true;
        }
#endif
    return false;
}

int64_t mocap_manager_free_bytes(const char* path) {
#ifdef _WIN32
    char dir[1024];
    platform_existing_folder(path, dir, sizeof dir);
    if (!dir[0]) return -1;
    if (strlen(dir) == 2 && dir[1] == ':') strcat(dir, "\\");
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, dir, -1, w, 1024)) return -1;
    ULARGE_INTEGER avail;
    if (!GetDiskFreeSpaceExW(w, &avail, NULL, NULL)) return -1;
    return (int64_t)avail.QuadPart;
#else
    (void)path;
    return -1;
#endif
}

int64_t mocap_manager_install_bytes(void) {
    char code[1024], path[1200];
    if (!mocap_engine_code_dir(code, sizeof code)) return 0;
    snprintf(path, sizeof path, "%s/installer/runtime-lock.json", code);
    const uint8_t* data;
    uint64_t size;
    TlFileMap* f = tl_map_file(path, &data, &size);
    if (!f) return 0;
    JsonDoc d;
    char err[128];
    int64_t bytes = 0;
    if (json_parse((const char*)data, (size_t)size, &d, err, sizeof err)) {
        bytes = (int64_t)json_get_num(&d.root, "fresh_free_bytes_required", 0);
        json_free(&d);
    }
    tl_unmap_file(f);
    return bytes;
}

void mocap_manager_default_install_dir(char* out, size_t cap) {
    char best = 'C';
#ifdef _WIN32
    char letters[26];
    int n = fixed_drives(letters);
    int64_t most = -1;
    for (int i = 0; i < n; i++) {
        char root[4] = { letters[i], ':', '\\', 0 };
        int64_t f = mocap_manager_free_bytes(root);
        if (f > most) most = f, best = letters[i];
    }
#endif
    // never a folder that exists (an installation of the user's): the usual name, else RGBMocap, RGBMocap-2...
    snprintf(out, cap, "%c:\\Mocap\\toyxyz_RGBMocap", best);
    for (int i = 1; exists(out) && i < 100; i++) {
        if (i == 1) snprintf(out, cap, "%c:\\Mocap\\RGBMocap", best);
        else snprintf(out, cap, "%c:\\Mocap\\RGBMocap-%d", best, i);
    }
}

// --- The catalog ---------------------------------------------------------------------------------------------------------
static const char* const GROUP_ORDER[] = { "exmr", "flowhmr", "gvhmr", "mamma", "prompthmr", "gemx", "pear" };
#define GROUP_ORDER_N ((int)(sizeof GROUP_ORDER / sizeof GROUP_ORDER[0]))

static const char* group_runtime(const char* key) {
    if (!strcmp(key, "exmr")) return "runtime_exmr";
    if (!strcmp(key, "flowhmr")) return "runtime_flow";
    if (!strcmp(key, "mamma")) return "runtime_mamma";
    if (!strcmp(key, "prompthmr")) return "runtime_prompthmr";
    if (!strcmp(key, "gemx")) return "runtime_gemx";
    if (!strcmp(key, "pear")) return "runtime_pear";
    return "runtime";
}

static bool str_in_array(const JsonValue* arr, const char* s) {
    size_t n = json_len(arr);
    for (size_t i = 0; i < n; i++)
        if (!strcmp(json_str(json_at(arr, i), ""), s)) return true;
    return false;
}

int mocap_catalog_find(const MocapCatalog* c, const char* key) {
    for (int i = 0; i < c->model_count; i++)
        if (!strcmp(c->models[i].key, key)) return i;
    return -1;
}

static void group_add(MocapCatalog* c, MocapCatGroup* g, int mi) {
    for (int i = 0; i < g->count; i++)
        if (g->models[i] == mi) return;
    if (g->count >= MOCAP_CAT_GROUP_MODELS) return;
    g->models[g->count++] = mi;
    const MocapCatModel* m = &c->models[mi];
    if (m->ready) g->ready++, g->bytes_ready += m->bytes;
    else g->bytes_missing += m->minimum_bytes;
}

// The files a tool's stages use, when the info has no "workflows" (an older _tlender): stages through stage_requirements
static void group_from_tool(MocapCatalog* c, MocapCatGroup* g, const JsonValue* tool, const JsonValue* reqs) {
    const char* lists[] = { "stages", "reconstruction", "refinement" };
    for (int l = 0; l < 3; l++) {
        const JsonValue* st = json_get(tool, lists[l]);
        for (size_t i = 0; i < json_len(st); i++) {
            const JsonValue* keys = json_get(reqs, json_str(json_at(st, i), ""));
            for (size_t k = 0; k < json_len(keys); k++) {
                int mi = mocap_catalog_find(c, json_str(json_at(keys, k), ""));
                if (mi >= 0) group_add(c, g, mi);
            }
        }
    }
}

bool mocap_catalog_build(const JsonValue* info, MocapCatalog* c) {
    memset(c, 0, sizeof *c);
    const JsonValue* models = json_get(info, "models");
    size_t n = json_len(models);
    if (!n) return false;
    c->models = (MocapCatModel*)calloc(n, sizeof *c->models);
    if (!c->models) return false;
    const JsonValue* reqs = json_get(info, "stage_requirements");
    for (size_t i = 0; i < n; i++) {
        const JsonValue* v = json_at(models, i);
        MocapCatModel* m = &c->models[c->model_count++];
        copy_str(m->key, sizeof m->key, json_get_str(v, "key", ""));
        copy_str(m->name, sizeof m->name, json_get_str(v, "name", m->key));
        copy_str(m->relative, sizeof m->relative, json_get_str(v, "relative", ""));
        copy_str(m->url, sizeof m->url, json_get_str(v, "url", ""));
        copy_str(m->page, sizeof m->page, json_get_str(v, "page", m->url));
        copy_str(m->sha256, sizeof m->sha256, json_get_str(v, "sha256", ""));
        const char* ins = json_get_str(v, "instructions", "");
        m->instructions = (char*)malloc(strlen(ins) + 1);
        if (m->instructions) memcpy(m->instructions, ins, strlen(ins) + 1);
        m->ready = json_get_bool(v, "ready", false);
        m->manual = json_get_bool(v, "manual", false);
        m->downloadable = json_get_bool(v, "downloadable", false);
        m->importable = json_get_bool(v, "importable", m->manual);
        m->bytes = json_get_num(v, "bytes", 0);
        m->minimum_bytes = json_get_num(v, "minimum_bytes", 0);
        if (m->ready) c->ready++;
        // the stages that use it
        if (reqs && reqs->type == JSON_OBJECT)
            for (uint32_t s = 0; s < reqs->count; s++) {
                if (!str_in_array(&reqs->members[s].value, m->key)) continue;
                size_t l = strlen(m->stages);
                snprintf(m->stages + l, sizeof m->stages - l, "%s%s", l ? ", " : "", reqs->members[s].key);
            }
    }
    const JsonValue* workflows = json_get(info, "workflows");
    bool have_wf = workflows && workflows->type == JSON_OBJECT && !json_get(workflows, "_error");
    const JsonValue* tools = json_get(info, "tools");
    const JsonValue* runtimes = json_get(info, "runtimes");
    // the order: the known motion models, then any other the info lists
    const char* keys[MOCAP_CAT_GROUPS];
    int nk = 0;
    for (int i = 0; i < GROUP_ORDER_N; i++) keys[nk++] = GROUP_ORDER[i];
    if (have_wf)
        for (uint32_t i = 0; i < workflows->count && nk < MOCAP_CAT_GROUPS - 1; i++) {
            bool known = false;
            for (int k = 0; k < nk; k++) known |= !strcmp(keys[k], workflows->members[i].key);
            if (!known) keys[nk++] = workflows->members[i].key;
        }
    for (int k = 0; k < nk; k++) {
        const JsonValue* tool = NULL;
        for (size_t t = 0; t < json_len(tools); t++)
            if (!strcmp(json_get_str(json_at(tools, t), "key", ""), keys[k])) tool = json_at(tools, t);
        const JsonValue* wf = have_wf ? json_get(workflows, keys[k]) : NULL;
        if (!tool && !wf) continue;
        MocapCatGroup* g = &c->groups[c->group_count++];
        copy_str(g->key, sizeof g->key, keys[k]);
        const char* label = wf ? json_get_str(wf, "label", NULL) : NULL;
        if (!label && tool) label = json_get_str(tool, "label", keys[k]);
        copy_str(g->label, sizeof g->label, label ? label : keys[k]);
        if (wf) {
            const JsonValue* list = json_get(wf, "models");
            for (size_t i = 0; i < json_len(list); i++) {
                int mi = mocap_catalog_find(c, json_str(json_at(list, i), ""));
                if (mi >= 0) group_add(c, g, mi);
            }
        } else group_from_tool(c, g, tool, reqs);
        g->runtime = json_get_bool(runtimes, group_runtime(g->key), false);
    }
    // the files no motion model lists
    MocapCatGroup other = { 0 };
    for (int i = 0; i < c->model_count; i++) {
        bool used = false;
        for (int k = 0; k < c->group_count && !used; k++)
            for (int j = 0; j < c->groups[k].count; j++) used |= c->groups[k].models[j] == i;
        if (!used) group_add(c, &other, i);
    }
    if (other.count && c->group_count < MOCAP_CAT_GROUPS) {
        other.runtime = true;
        c->groups[c->group_count++] = other; // key "": the interface names it "Outros"
    }
    return true;
}

void mocap_catalog_free(MocapCatalog* c) {
    for (int i = 0; i < c->model_count; i++) free(c->models[i].instructions);
    free(c->models);
    memset(c, 0, sizeof *c);
}

// --- The refresh ---------------------------------------------------------------------------------------------------------
static int refresh_thread(void* arg) {
    MocapManager* m = (MocapManager*)arg;
    MocapRefresh* r = &m->next;
    double t0 = tl_time_seconds();
    char stamp[1200];
    MocapEngine e;
    memset(&e, 0, sizeof e);
    copy_str(e.source, sizeof e.source, m->source);
    if (m->home[0]) copy_str(e.home, sizeof e.home, m->home);
    else mocap_engine_default_home(m->source, e.home, sizeof e.home);
    r->engine = e;
    snprintf(stamp, sizeof stamp, "%s/.tlender_home.json", e.home);
    if (!mocap_engine_is_install(m->source))
        copy_str(r->open_err, sizeof r->open_err,
                 m->source[0] ? TR("Esta pasta não é uma instalação do RGB MoCap (falta runtime\\python.exe ou worker_boot.py).")
                              : TR("Nenhuma instalação do RGB MoCap encontrada."));
    else if (!m->mount && !exists(stamp))
        copy_str(r->open_err, sizeof r->open_err, TR("A pasta do motor ainda não foi montada."));
    else if (mocap_engine_open(&r->engine, m->source, m->home, r->open_err, sizeof r->open_err)) {
        r->opened = r->mounted = true;
        r->checked = mocap_engine_check(&r->engine, r->check_err, sizeof r->check_err);
        JsonDoc d;
        if (mocap_engine_info(&r->engine, &d, r->info_err, sizeof r->info_err)) {
            if (!mocap_catalog_build(&d.root, &r->cat)) copy_str(r->info_err, sizeof r->info_err, TR("A lista de modelos veio vazia."));
            json_free(&d);
        }
    }
    r->seconds = tl_time_seconds() - t0;
    tl_atomic_store(&m->busy, 0);
    return 0;
}

bool mocap_manager_refreshing(const MocapManager* m) { return tl_atomic_load((volatile int32_t*)&m->busy) != 0; }
bool mocap_manager_job_running(const MocapManager* m) { return m->job != NULL; }

bool mocap_manager_refresh(MocapManager* m, const char* source, const char* home, bool mount) {
    if (mocap_manager_refreshing(m)) return false;
    if (m->thread) tl_thread_join(m->thread), m->thread = NULL;
    copy_str(m->source, sizeof m->source, source);
    copy_str(m->home, sizeof m->home, home);
    m->mount = mount;
    mocap_catalog_free(&m->next.cat);
    memset(&m->next, 0, sizeof m->next);
    tl_atomic_store(&m->busy, 1);
    m->thread = tl_thread_start(refresh_thread, m);
    if (!m->thread) {
        tl_atomic_store(&m->busy, 0);
        return false;
    }
    return true;
}

// --- Jobs ----------------------------------------------------------------------------------------------------------------
static void log_add(MocapManager* m, const char* line) {
    size_t l = strlen(m->log), n = strlen(line);
    if (n >= sizeof m->log / 2) line += n - sizeof m->log / 2 + 1, n = strlen(line);
    if (l + n + 2 >= sizeof m->log) { // drops the oldest half (at a line start)
        const char* cut = strchr(m->log + l / 2, '\n');
        size_t drop = cut ? (size_t)(cut - m->log) + 1 : l;
        memmove(m->log, m->log + drop, l - drop + 1);
        l -= drop;
    }
    memcpy(m->log + l, line, n);
    m->log[l + n] = '\n';
    m->log[l + n + 1] = 0;
}

static void last_log_line(const char* log, char* out, size_t cap) {
    out[0] = 0;
    size_t l = strlen(log);
    while (l > 0 && (log[l - 1] == '\n' || log[l - 1] == '\r' || log[l - 1] == ' ')) l--;
    size_t s = l;
    while (s > 0 && log[s - 1] != '\n') s--;
    snprintf(out, cap, "%.*s", (int)(l - s), log + s);
}

static bool job_begin(MocapManager* m, MocapJobKind kind, const char* key, const char* label, MocapJob* j) {
    m->job = j;
    m->job_kind = kind;
    copy_str(m->job_key, sizeof m->job_key, key);
    copy_str(m->job_label, sizeof m->job_label, label);
    m->job_current = m->job_total = 0;
    m->job_message[0] = 0;
    m->job_error[0] = 0;
    m->job_success = false;
    m->job_t0 = tl_time_seconds();
    m->cancel_requested = false;
    m->log[0] = 0;
    return true;
}

static bool engine_ready(MocapManager* m, char* err, size_t cap) {
    if (m->job) {
        copy_str(err, cap, TR("Espere o trabalho atual terminar."));
        return false;
    }
    if (!m->now.opened) {
        copy_str(err, cap, m->now.open_err[0] ? m->now.open_err : TR("A pasta do motor ainda não foi montada."));
        return false;
    }
    return true;
}

static const char* model_name(const MocapManager* m, const char* key) {
    int i = mocap_catalog_find(&m->now.cat, key);
    return i >= 0 ? m->now.cat.models[i].name : key;
}

bool mocap_manager_download(MocapManager* m, const char* key, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (!engine_ready(m, err, cap)) return false;
    const char* args[] = { "--model", key };
    MocapJob* j = mocap_engine_start(&m->now.engine, "download", args, 2, err, cap);
    if (!j) return false;
    return job_begin(m, MJOB_DOWNLOAD, key, model_name(m, key), j);
}

bool mocap_manager_import(MocapManager* m, const char* key, const char* file, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (!engine_ready(m, err, cap)) return false;
    if (!file || !exists(file)) {
        snprintf(err, cap, TR("Arquivo não encontrado: %s"), file ? file : "");
        return false;
    }
    const char* args[] = { "--model", key, "--video", file };
    MocapJob* j = mocap_engine_start(&m->now.engine, "import_model", args, 4, err, cap);
    if (!j) return false;
    return job_begin(m, MJOB_IMPORT, key, model_name(m, key), j);
}

static void count_entry(void* user, const char* name) {
    (void)name;
    (*(int*)user)++;
}

bool mocap_manager_install(MocapManager* m, const char* dest, char* err, size_t cap) {
    if (cap) err[0] = 0;
    if (m->job) {
        copy_str(err, cap, TR("Espere o trabalho atual terminar."));
        return false;
    }
    char code[1024], script[1200];
    if (!mocap_engine_code_dir(code, sizeof code)) {
        copy_str(err, cap, TR("Falta a pasta mocap_engine ao lado do Tlender (reinstale o pacote)."));
        return false;
    }
    if (!dest || strlen(dest) < 4) {
        copy_str(err, cap, TR("Escolha uma pasta para instalar o motor."));
        return false;
    }
    // an empty or new folder, or an earlier attempt of this installer (it continues); never an RGB MoCap installation
    // made otherwise (the code inside Tlender would replace the user's) nor a folder with other things in it
    int entries = 0;
    char marker[1200], boot[1200];
    snprintf(marker, sizeof marker, "%s/.tlender_install.json", dest);
    snprintf(boot, sizeof boot, "%s/worker_boot.py", dest);
    tl_list_dir(dest, count_entry, &entries);
    if (entries > 0 && !exists(marker)) {
        copy_str(err, cap, exists(boot) ? TR("Esta pasta já é uma instalação do RGB MoCap: para reparar, rode o install.cmd dela.")
                                        : TR("A pasta precisa estar vazia (ou ser uma instalação começada por este botão, para continuar)."));
        return false;
    }
    snprintf(script, sizeof script, "%s/_tlender/tlender_install.ps1", code);
    if (!exists(script)) {
        snprintf(err, cap, TR("Arquivo não encontrado: %s"), script);
        return false;
    }
    const char* argv[] = { "powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script,
                           "-Code", code, "-Dest", dest };
    MocapJob* j = mocap_engine_start_argv(argv, 11, NULL, err, cap);
    if (!j) return false;
    return job_begin(m, MJOB_INSTALL, "", dest, j);
}

void mocap_manager_cancel(MocapManager* m) {
    if (!m->job) return;
    m->cancel_requested = true;
    mocap_job_cancel(m->job);
}

bool mocap_manager_parse_install_line(const char* line, char* message, size_t cap, double* current, double* total) {
    *current = *total = 0;
    if (cap) message[0] = 0;
    const char* at = strstr(line, "@@SETUP@@");
    if (at) {
        const char* js = at + 9;
        JsonDoc d;
        char err[64];
        if (!json_parse(js, strlen(js), &d, err, sizeof err)) return false;
        copy_str(message, cap, json_get_str(&d.root, "message", json_get_str(&d.root, "phase", "")));
        *current = json_get_num(&d.root, "current", 0);
        *total = json_get_num(&d.root, "total", 0);
        json_free(&d);
        return message[0] != 0;
    }
    // tools/pinned_download.py: "Downloading <name>: 12.5/381.4 MiB (3 s)"
    const char* dl = strstr(line, "Downloading ");
    const char* colon = dl ? strstr(dl, ": ") : NULL;
    double a, b;
    if (colon && sscanf(colon + 2, "%lf/%lf MiB", &a, &b) == 2) {
        copy_str(message, cap, line);
        char* paren = strstr(message, " (");
        if (paren) *paren = 0;
        *current = a * 1048576.0;
        *total = b * 1048576.0;
        return true;
    }
    return false;
}

static void job_event(MocapManager* m, const MocapEvent* ev) {
    if (m->job_kind == MJOB_INSTALL) {
        const char* line = ev->kind == MEV_LOG ? ev->message : ev->json;
        if (ev->kind == MEV_LOG) log_add(m, line);
        char msg[512];
        double cur, tot;
        if (mocap_manager_parse_install_line(line, msg, sizeof msg, &cur, &tot)) {
            copy_str(m->job_message, sizeof m->job_message, msg);
            m->job_current = cur, m->job_total = tot;
            if (strstr(line, "\"type\": \"complete\"") || strstr(line, "\"type\":\"complete\"")) m->job_success = true;
            if (strstr(line, "\"type\": \"error\"") || strstr(line, "\"type\":\"error\"")) copy_str(m->job_error, sizeof m->job_error, msg);
        } else if (ev->kind == MEV_LOG && line[0]) {
            copy_str(m->job_message, sizeof m->job_message, line);
            if (strstr(line, "Free disk:")) m->job_current = m->job_total = 0;
        }
        return;
    }
    switch (ev->kind) {
    case MEV_PROGRESS:
        m->job_current = ev->current, m->job_total = ev->total;
        if (ev->message[0] && strcmp(ev->message, "Processing")) copy_str(m->job_message, sizeof m->job_message, ev->message);
        break;
    case MEV_LOG:
        if (ev->message[0]) log_add(m, ev->message);
        break;
    case MEV_FAILED:
    case MEV_BLOCKED:
        copy_str(m->job_error, sizeof m->job_error, ev->message);
        log_add(m, ev->message);
        break;
    case MEV_OTHER:
        if (!strcmp(ev->type, "downloaded")) m->job_success = true;
        break;
    default:
        if (ev->message[0]) log_add(m, ev->message);
        break;
    }
}

static void job_end(MocapManager* m, int code) {
    m->last_kind = m->job_kind;
    copy_str(m->last_key, sizeof m->last_key, m->job_key);
    m->last_cancelled = m->cancel_requested;
    m->last_ok = !m->cancel_requested && code == 0 && (m->job_kind == MJOB_INSTALL || m->job_success);
    char line[512];
    if (m->last_cancelled) copy_str(m->last_message, sizeof m->last_message, TR("Cancelado."));
    else if (m->last_ok) {
        const char* fmt = m->job_kind == MJOB_DOWNLOAD ? TR("Baixado: %s") : m->job_kind == MJOB_IMPORT ? TR("Importado: %s")
                                                                                                         : TR("Motor instalado em %s");
        snprintf(m->last_message, sizeof m->last_message, fmt, m->job_label);
    } else {
        last_log_line(m->log, line, sizeof line);
        snprintf(m->last_message, sizeof m->last_message, TR("Falhou (%d): %s"), code, m->job_error[0] ? m->job_error : line);
    }
    mocap_job_free(m->job);
    m->job = NULL;
    m->job_kind = MJOB_NONE;
}

bool mocap_manager_poll(MocapManager* m) {
    bool ended = false;
    if (m->thread && !mocap_manager_refreshing(m)) {
        tl_thread_join(m->thread);
        m->thread = NULL;
        mocap_catalog_free(&m->now.cat);
        m->now = m->next;
        memset(&m->next, 0, sizeof m->next);
        m->refreshed = true;
        ended = true;
    }
    if (m->job) {
        int code = 0;
        bool done = mocap_job_done(m->job, &code);
        MocapEvent ev;
        while (mocap_job_next(m->job, &ev)) job_event(m, &ev);
        if (done) {
            MocapJobKind kind = m->job_kind;
            job_end(m, code);
            ended = true;
            // a file changed: the list again (the home is mounted already)
            if ((kind == MJOB_DOWNLOAD || kind == MJOB_IMPORT) && m->source[0]) mocap_manager_refresh(m, m->source, m->home, false);
        }
    }
    return ended;
}

void mocap_manager_free(MocapManager* m) {
    if (m->thread) tl_thread_join(m->thread), m->thread = NULL;
    if (m->job) {
        mocap_job_cancel(m->job);
        mocap_job_free(m->job);
        m->job = NULL;
    }
    mocap_catalog_free(&m->now.cat);
    mocap_catalog_free(&m->next.cat);
}
