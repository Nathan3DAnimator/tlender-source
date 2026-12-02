// File > Import / Export: the app side of the formats in io_formats.h (.blend, and the interchange formats through
// their IoFormat functions).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "scene_set.h"
#include "blend_export.h"
#include "blend_import.h"
#include "io_formats.h"
#include "platform.h"
#include "tasks.h"

static const char* base_name(const char* path) {
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    const char* n = a > b ? a : b;
    return n ? n + 1 : path;
}

// An import as a busy task (app_busy.c): the importers report their steps (task_step) and, when it runs between frames
// (the import windows defer it), the window redraws with the progress.
typedef struct ImportCall {
    const char* path;
    const BlendImportOptions* blend_opt;
    BlendImport* blend_out;
    const IoFormat* format;
    const IoImportOptions* opt;
    IoReport* rep;
    char* err;
    size_t err_cap;
    bool ok;
} ImportCall;

static void import_busy(App* app, void* user) {
    ImportCall* c = user;
    if (c->format) c->ok = c->format->import_file(&app->scene, c->path, c->opt, c->rep, c->err, c->err_cap);
    else c->ok = blend_import_file(&app->scene, c->path, c->blend_opt, c->blend_out, c->err, c->err_cap);
}

static bool import_run(App* app, ImportCall* c) {
    app_busy_run(app, N_("Importando"), base_name(c->path), TASK_CANCELLABLE, import_busy, c);
    return c->ok;
}

bool app_import_blend(App* app, const char* path, const BlendImportOptions* opt, char* report, size_t report_cap) {
    if (report && report_cap) report[0] = '\0';
    if (app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // pending Edit Mode changes go in first
    app->playing = false;
    BlendImport imp;
    memset(&imp, 0, sizeof imp);
    char err[256] = "";
    ImportCall call = { .path = path, .blend_opt = opt, .blend_out = &imp, .err = err, .err_cap = sizeof err };
    if (!import_run(app, &call)) {
        app_set_status(app, TR("Erro ao importar: %s"), err);
        if (report && report_cap) snprintf(report, report_cap, "%s", err);
        blend_import_free(&imp);
        return false;
    }
    char ignored[512] = "";
    blend_import_report(&imp, ignored, sizeof ignored);
    if (report && report_cap) {
        int n = snprintf(report, report_cap, TR("%d objetos, %d malhas, %d materiais, %d câmeras, %d luzes (%.1f ms)"),
                         imp.objects, imp.meshes, imp.materials_created, imp.cameras, imp.lights,
                         (imp.t_read + imp.t_build) * 1000.0);
        if (ignored[0] && n > 0 && (size_t)n < report_cap) snprintf(report + n, report_cap - (size_t)n, "\n%s", ignored);
    }
    blend_import_free(&imp);
    undo_push(app, N_("Importar .blend"));
    app->kernel_prefetch = true; // its materials' GPU kernels start compiling now
    const char* name = strrchr(path, '\\');
    if (!name) name = strrchr(path, '/');
    app_set_status(app, TR("Importado: %s"), name ? name + 1 : path);
    return true;
}

// The .blend's scenes as new scenes of this file (scene_set.h): read as a file of its own (every Scene, its view
// layers, its Linked Copies) into a scene apart, then parked in this file's set. The scene shown stays.
typedef struct ScenesCall {
    const char* path;
    BlendImportOptions opt;
    Scene* loaded;
    BlendImport* imp;
    char* err;
    size_t err_cap;
    bool ok;
} ScenesCall;

static void scenes_busy(App* app, void* user) {
    (void)app;
    ScenesCall* c = user;
    c->ok = blend_import_file(c->loaded, c->path, &c->opt, c->imp, c->err, c->err_cap);
}

bool app_import_blend_scenes(App* app, const char* path, const BlendImportOptions* opt, char* report, size_t report_cap) {
    if (report && report_cap) report[0] = '\0';
    if (app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    Scene* loaded = malloc(sizeof *loaded);
    if (!loaded) return false;
    scene_init_empty(loaded);
    BlendImport imp;
    memset(&imp, 0, sizeof imp);
    char err[256] = "";
    ScenesCall call = { .path = path, .opt = *opt, .loaded = loaded, .imp = &imp, .err = err, .err_cap = sizeof err };
    call.opt.append = false; // a file of its own: its scenes and view layers
    call.opt.scene_index = -1;
    call.opt.select_imported = false;
    app_busy_run(app, N_("Importando"), base_name(path), TASK_CANCELLABLE, scenes_busy, &call);
    if (!call.ok) {
        app_set_status(app, TR("Erro ao importar: %s"), err);
        if (report && report_cap) snprintf(report, report_cap, "%s", err);
        blend_import_free(&imp);
        scene_clear(loaded);
        free(loaded);
        return false;
    }
    char name[64];
    snprintf(name, sizeof name, "%s", imp.scene_name[0] ? imp.scene_name : "Scene");
    blend_import_free(&imp);
    int n = scene_set_adopt(&app->scene, loaded, name);
    if (report && report_cap) snprintf(report, report_cap, TR("%d cena(s) do arquivo entraram como cenas novas (seletor de cena, no topo)"), n);
    app->modified = true;
    app_update_title(app);
    app_set_status(app, TR("%d cena(s) importada(s) de %s"), n, base_name(path));
    return n > 0;
}

// An export as a busy task: the exporters report their steps (task_step), so a big scene shows its progress (M6d).
typedef struct ExportCall {
    const char* path;
    const BlendExportOptions* blend_opt;
    BlendExportReport* blend_rep;
    const IoFormat* format;
    const IoExportOptions* opt;
    IoReport* rep;
    char* err;
    size_t err_cap;
    bool ok;
} ExportCall;

static void export_busy(App* app, void* user) {
    ExportCall* c = user;
    if (c->format) c->ok = c->format->export_file(&app->scene, c->path, c->opt, c->rep, c->err, c->err_cap);
    else c->ok = blend_export_file(&app->scene, c->path, c->blend_opt, c->blend_rep, c->err, c->err_cap);
    task_step(1.0f);
}

static bool export_run(App* app, ExportCall* c) {
    app_busy_run(app, N_("Exportando"), base_name(c->path), 0, export_busy, c);
    return c->ok;
}

bool app_export_blend(App* app, const char* path, const BlendExportOptions* opt, BlendExportReport* rep) {
    if (app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    BlendExportReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    char err[256] = "";
    ExportCall call = { .path = path, .blend_opt = opt, .blend_rep = rep, .err = err, .err_cap = sizeof err };
    if (!export_run(app, &call)) {
        app_set_status(app, TR("Erro ao exportar: %s"), err);
        snprintf(rep->warnings, sizeof rep->warnings, "%s", err);
        return false;
    }
    int t = blend_export_target_find(opt->target_version);
    app_set_status(app, TR("Exportado para o %s: %s"), t >= 0 ? blend_export_target(t)->label : "Blender", path);
    return true;
}

bool app_import_format(App* app, int format, const char* path, const IoImportOptions* opt, IoReport* rep,
                       char* report, size_t report_cap) {
    if (report && report_cap) report[0] = '\0';
    const IoFormat* f = io_format((IoFormatId)format);
    if (!f || !f->import_file || app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // pending Edit Mode changes go in first
    app->playing = false;
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    char err[256] = "";
    double t0 = tl_time_seconds();
    ImportCall call = { .path = path, .format = f, .opt = opt, .rep = rep, .err = err, .err_cap = sizeof err };
    int first_new = app->scene.object_count;
    if (!import_run(app, &call)) {
        app_set_status(app, TR("Erro ao importar: %s"), err);
        if (report && report_cap) snprintf(report, report_cap, "%s", err);
        return false;
    }
    if (rep->seconds <= 0.0) rep->seconds = tl_time_seconds() - t0;
    if (report && report_cap) {
        io_report_summary(rep, report, report_cap);
        size_t n = strlen(report);
        if (rep->warnings[0] && n + 1 < report_cap) snprintf(report + n, report_cap - n, "\n%s", rep->warnings);
    }
    undo_push(app, N_("Importar arquivo"));
    app_set_status(app, TR("Importado: %s"), base_name(path));
    ui_retarget_window_offer(app, first_new); // a clip of motion (RG7): the Retarget window opens with it as the source
    return true;
}

bool app_export_format(App* app, int format, const char* path, const IoExportOptions* opt, IoReport* rep,
                       char* report, size_t report_cap) {
    if (report && report_cap) report[0] = '\0';
    const IoFormat* f = io_format((IoFormatId)format);
    if (!f || !f->export_file || app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    char err[256] = "";
    double t0 = tl_time_seconds();
    ExportCall call = { .path = path, .format = f, .opt = opt, .rep = rep, .err = err, .err_cap = sizeof err };
    if (!export_run(app, &call)) {
        app_set_status(app, TR("Erro ao exportar: %s"), err);
        if (report && report_cap) snprintf(report, report_cap, "%s", err);
        return false;
    }
    if (rep->seconds <= 0.0) rep->seconds = tl_time_seconds() - t0;
    if (report && report_cap) {
        io_report_summary(rep, report, report_cap);
        size_t n = strlen(report);
        if (rep->warnings[0] && n + 1 < report_cap) snprintf(report + n, report_cap - n, "\n%s", rep->warnings);
    }
    app_set_status(app, TR("Exportado: %s"), path);
    return true;
}
