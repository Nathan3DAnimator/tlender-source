// The MCP server in the app (app_mcp.h): the host hooks of mcp.h bound to the program, the start and stop by the
// preferences and the log of the AI's actions.
#include "app_mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "blend_export.h"
#include "blend_import.h"
#include "i18n.h"
#include "io_formats.h"
#include "mcp.h"
#include "mcp_net.h"
#include "op_registry.h"
#include "platform.h"
#include "playblast.h"
#include "script.h"
#include "ui.h"

#ifndef __ANDROID__
#include <GLFW/glfw3.h>
#endif

#ifndef TLENDER_VERSION
#define TLENDER_VERSION "dev"
#endif

#define LOG_MAX 200
static struct {
    McpHost host;
    bool started;
    int port;
    bool lan;
    char error[200];
    int requests;
    char log[LOG_MAX][420];
    int log_count, log_next;
    char bridge[1024];
    bool bridge_looked;
} M;

// --- The log --------------------------------------------------------------------------------------------------------

static void log_add(App* app, const char* line) {
    snprintf(M.log[M.log_next], sizeof M.log[0], "%s", line);
    M.log_next = (M.log_next + 1) % LOG_MAX;
    if (M.log_count < LOG_MAX) M.log_count++;
    if (app && app->prefs.mcp_log_file) {
        char dir[1024], path[1100];
        if (tl_config_dir(dir, sizeof dir)) {
            snprintf(path, sizeof path, "%s/mcp_log.txt", dir);
            FILE* f = tl_fopen(path, "ab");
            if (f) {
                time_t t = time(NULL);
                struct tm tmv = *localtime(&t);
                fprintf(f, "%04d-%02d-%02d %s\n", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, line);
                fclose(f);
            }
        }
    }
}

int app_mcp_log_count(void) { return M.log_count; }
const char* app_mcp_log_line(int i) {
    if (i < 0 || i >= M.log_count) return "";
    return M.log[(M.log_next - 1 - i + LOG_MAX * 2) % LOG_MAX];
}
void app_mcp_log_clear(void) { M.log_count = M.log_next = 0; }

static void hook_log(void* a, const char* client, const char* tool, const char* args, bool ok, const char* summary) {
    time_t t = time(NULL);
    struct tm tmv = *localtime(&t);
    char line[420];
    snprintf(line, sizeof line, "%02d:%02d:%02d %s %s %s %.120s -> %.160s", tmv.tm_hour, tmv.tm_min, tmv.tm_sec, client, tool,
             ok ? "ok" : TR("falhou"), args ? args : "", summary ? summary : "");
    log_add(a, line);
    M.requests++;
}

// --- The hooks ---------------------------------------------------------------------------------------------------------

static void hook_op_context(void* a, OpContext* c) { ui_op_context(a, c); }

static bool hook_edits_ok(void* a, char* why, size_t cap) {
    App* app = a;
    if (app->mode != MODE_OBJECT) {
        snprintf(why, cap, "Tlender is not in Object Mode (the person is editing): ask them, or run_operator TOGGLE_EDIT / the mode's key");
        return false;
    }
    if (app->view.modal != MODAL_NONE) {
        snprintf(why, cap, "the person is dragging something in the 3D view: try again in a moment");
        return false;
    }
    if (app_playblast_running(app)) {
        snprintf(why, cap, "a playblast is running");
        return false;
    }
    return true;
}

static bool hook_only_mode_blocks(void* a) {
    App* app = a;
    return app->view.modal == MODAL_NONE && !app_playblast_running(app);
}

// A mesh slot object_op's join left without users: as app_merge.c's Join.
static void hook_free_mesh(void* a, int mesh) {
    App* app = a;
    Mesh* m = &app->scene.meshes[mesh];
    renderer_release_mesh(&app->renderer, &app->vk, m); // destroyed once frames in flight finish
    mesh_free(m);
}

static void hook_undo_push(void* a, const char* label) { undo_push(a, label); }

static int hook_undo(void* a, int steps, bool redo, char* msg, size_t cap) {
    App* app = a;
    int n = 0;
    for (int i = 0; i < steps; i++) {
        int before = app->undo_pos;
        if (redo) app_redo(app);
        else app_undo(app);
        if (app->undo_pos == before) break;
        n++;
    }
    const char* lab = undo_label(app, 0);
    snprintf(msg, cap, "now at \"%s\"", lab ? lab : "");
    return n;
}

static void hook_changed(void* a) {
    App* app = a;
    app->modified = true;
    app_update_title(app);
}

static const char* hook_file_path(void* a) { return ((App*)a)->filepath; }
static bool hook_file_modified(void* a) { return ((App*)a)->modified; }
static const char* hook_mode_name(void* a) {
    static const char* const n[] = { "OBJECT", "EDIT", "POSE", "WEIGHT_PAINT", "SCULPT", "SCULPT_CURVES", "TEXTURE_PAINT", "VERTEX_PAINT" };
    int m = ((App*)a)->mode;
    return m >= 0 && m < (int)(sizeof n / sizeof n[0]) ? n[m] : "?";
}

static bool hook_capture_start(void* a, int max_size, bool camera, char* err, size_t cap) {
    App* app = a;
#ifndef __ANDROID__
    bool hidden = !app->window || glfwGetWindowAttrib(app->window, GLFW_ICONIFIED);
#else
    bool hidden = !app->window;
#endif
    if (hidden) {
        snprintf(err, cap, "the Tlender window is minimized");
        return false;
    }
    return app_viewshot_start(app, max_size, camera, err, cap);
}

static int hook_capture_poll(void* a, uint8_t** rgba, int* w, int* h, char* err, size_t cap) {
    return app_viewshot_poll(a, rgba, w, h, err, cap);
}

static bool hook_import(void* a, const char* path, char* report, size_t cap) {
    App* app = a;
    const IoFormat* f = io_format_for_path(path);
    if (!f || !f->can_import) {
        snprintf(report, cap, "no importer for this extension (search_api kind=format)");
        return false;
    }
    if (f->id == IO_FMT_BLEND) {
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        return app_import_blend(app, path, &opt, report, cap);
    }
    IoImportOptions imp;
    io_format_defaults(f, &imp, NULL);
    return app_import_format(app, f->id, path, &imp, NULL, report, cap);
}

static bool hook_export(void* a, const char* path, bool selected, char* report, size_t cap) {
    App* app = a;
    const IoFormat* f = io_format_for_path(path);
    if (!f || !f->can_export) {
        snprintf(report, cap, "no exporter for this extension (search_api kind=format)");
        return false;
    }
    if (f->id == IO_FMT_BLEND) {
        BlendExportOptions opt;
        blend_export_options_default(&opt);
        opt.selected_only = selected;
        BlendExportReport rep;
        bool ok = app_export_blend(app, path, &opt, &rep);
        snprintf(report, cap, ok ? "exported %d objects" : "the export failed", rep.objects);
        return ok;
    }
    IoExportOptions exp;
    io_format_defaults(f, NULL, &exp);
    exp.selected_only = selected;
    return app_export_format(app, f->id, path, &exp, NULL, report, cap);
}

static bool hook_save(void* a, const char* path, char* msg, size_t cap) {
    App* app = a;
    if (!path || !path[0]) {
        if (!app->filepath[0]) {
            snprintf(msg, cap, "the file was never saved: give a path (it is saved as a copy there)");
            return false;
        }
        bool ok = app_save(app, false);
        snprintf(msg, cap, ok ? "saved %s" : "could not save %s", app->filepath);
        return ok;
    }
    OpContext c;
    ui_op_context(app, &c);
    char line[1200], err[240] = "";
    snprintf(line, sizeof line, "file.save path=\"%s\"", path);
    bool ok = op_call_line(&c, line, err, sizeof err) >= 0;
    snprintf(msg, cap, "%s", ok ? c.message : err);
    return ok;
}

static bool hook_python(void* a, const char* code, char* out, size_t cap) {
    App* app = a;
    OpContext c;
    ui_op_context(app, &c);
    ScriptResult r;
    memset(&r, 0, sizeof r);
    bool ok = script_run(&c, code, "<mcp>", &r) && r.ok;
    snprintf(out, cap, "%s%s%s", r.output ? r.output : "", r.output && r.error[0] ? "\n" : "", r.error);
    script_result_free(&r);
    return ok;
}

// --- Start and stop -------------------------------------------------------------------------------------------------

#ifndef __ANDROID__
static void wake(void) { glfwPostEmptyEvent(); } // the loop waits while the window is minimized
#endif

static void host_bind(App* app) {
    McpHost* h = &M.host;
    memset(h, 0, sizeof *h);
    h->scene = &app->scene;
    h->app = app;
    h->version = TLENDER_VERSION;
    h->op_context = hook_op_context;
    h->edits_ok = hook_edits_ok;
    h->only_mode_blocks = hook_only_mode_blocks;
    h->undo_push = hook_undo_push;
    h->free_mesh = hook_free_mesh;
    h->undo = hook_undo;
    h->changed = hook_changed;
    h->file_path = hook_file_path;
    h->file_modified = hook_file_modified;
    h->mode_name = hook_mode_name;
    h->capture_start = hook_capture_start;
    h->capture_poll = hook_capture_poll;
    h->import_file = hook_import;
    h->export_file = hook_export;
    h->save_file = hook_save;
    h->run_python = hook_python;
    h->log = hook_log;
}

static void host_settings(App* app) {
    McpHost* h = &M.host;
    h->access = app->prefs.mcp_access == MCP_ACCESS_EDIT ? MCP_ACCESS_EDIT : MCP_ACCESS_READ;
    h->python = h->access == MCP_ACCESS_EDIT && app->prefs.mcp_python;
    snprintf(h->token, sizeof h->token, "%s", app->prefs.mcp_token);
}

void app_mcp_apply(App* app) {
    Prefs* p = &app->prefs;
    if (!M.host.app) host_bind(app);
    if (p->mcp_enabled && !p->mcp_token[0]) { // the first start: a token of its own
        mcp_token_new(p->mcp_token, sizeof p->mcp_token);
        app_prefs_changed(app);
    }
    host_settings(app);
    bool want = p->mcp_enabled;
    if (M.started && (!want || M.port != p->mcp_port || M.lan != p->mcp_lan)) {
        mcp_cancel_pending();
        mcp_net_stop();
        M.started = false;
        log_add(app, TR("Servidor MCP desligado"));
    }
    if (want && !M.started) {
        char err[200] = "";
        if (mcp_net_start(p->mcp_port, p->mcp_lan, err, sizeof err)) {
            M.started = true;
            M.port = p->mcp_port;
            M.lan = p->mcp_lan;
            M.error[0] = '\0';
            char line[200];
            snprintf(line, sizeof line, TR("Servidor MCP ligado em %s:%d"), p->mcp_lan ? "0.0.0.0" : "127.0.0.1", mcp_net_port());
            log_add(app, line);
        } else snprintf(M.error, sizeof M.error, "%s", err);
    }
}

void app_mcp_init(App* app) {
#ifndef __ANDROID__
    mcp_net_set_wake(wake);
#endif
    host_bind(app);
    if (getenv("TLENDER_NO_MCP")) return; // the UI tests: never listening
    app_mcp_apply(app);
}

void app_mcp_tick(App* app) {
    if (!M.started) return;
    if (M.host.app != app) host_bind(app);
    host_settings(app); // the access follows the checkboxes at once
    mcp_serve_tick(&M.host);
}

void app_mcp_shutdown(App* app) {
    (void)app;
    mcp_cancel_pending();
    mcp_net_stop();
    M.started = false;
}

bool app_mcp_running(void) { return M.started && mcp_net_running(); }
int app_mcp_port(void) { return mcp_net_port(); }
const char* app_mcp_error(void) { return M.error; }
int app_mcp_requests(void) { return M.requests; } // tool calls (the log's lines of the AI)

const char* app_mcp_bridge_path(void) {
    if (M.bridge_looked) return M.bridge;
    M.bridge_looked = true;
    M.bridge[0] = '\0';
    char dir[900];
    if (!mcp_exe_dir(dir, sizeof dir)) return M.bridge;
    char path[1024];
    snprintf(path, sizeof path, "%s/tlender_mcp.exe", dir);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return M.bridge;
    fclose(f);
    for (char* q = path; *q; q++)
        if (*q == '/') *q = '\\';
    snprintf(M.bridge, sizeof M.bridge, "%s", path);
    return M.bridge;
}
