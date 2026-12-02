// Pipeline, the app's side (pipeline.h): File > Link / Append, reloading as a busy task between frames (a library can
// be a heavy character), the files watched every second and the modes a linked object allows.
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "crashlog.h"
#include "i18n.h"
#include "pipeline.h"
#include "platform.h"
#include "renderer.h"
#include "tasks.h"

static void release_mesh(void* user, Mesh* m) {
    App* app = user;
    renderer_release_mesh(&app->renderer, &app->vk, m); // destroyed once the frames in flight finish
}

static PipeEnv env_of(App* app) {
    PipeEnv e = { .scene_path = app->filepath, .release_mesh = release_mesh, .user = app };
    return e;
}

static const char* base_name(const char* path) {
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    const char* n = a > b ? a : b;
    return n ? n + 1 : path;
}

typedef enum JobKind { JOB_LINK, JOB_APPEND, JOB_RELOAD, JOB_RELOCATE, JOB_REVERT } JobKind;
typedef struct PipeJob {
    JobKind kind;
    char path[TL_PIPE_PATH_LEN];
    PipeLinkOptions opt;
    int lib, object;
    uint32_t cats;
    bool ok;
    int count;
    char err[256];
} PipeJob;

static void job_busy(App* app, void* user) {
    PipeJob* j = user;
    PipeEnv e = env_of(app);
    Scene* s = &app->scene;
    switch (j->kind) {
    case JOB_LINK: j->ok = pipeline_link(s, &e, j->path, &j->opt, j->err, sizeof j->err) >= 0; break;
    case JOB_APPEND: j->count = pipeline_append(s, &e, j->path, j->err, sizeof j->err); j->ok = j->count >= 0; break;
    case JOB_RELOAD:
        j->ok = j->lib < 0 ? pipeline_reload_all(s, &e, j->err, sizeof j->err) : pipeline_reload(s, &e, j->lib, j->err, sizeof j->err);
        break;
    case JOB_RELOCATE: j->ok = pipeline_relocate(s, &e, j->lib, j->path, j->err, sizeof j->err); break;
    case JOB_REVERT: j->ok = pipeline_revert(s, &e, j->object, j->cats, j->err, sizeof j->err); break;
    }
}

static bool job_prepare(App* app) {
    if (app->view.modal != MODAL_NONE) return false;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // pending Edit Mode changes go in first
    app->playing = false;
    return app->mode == MODE_OBJECT;
}

static void job_finish(App* app, PipeJob* j) {
    if (!j->ok) {
        app_set_status(app, TR("Pipeline: %s"), j->err[0] ? j->err : TR("erro"));
        return;
    }
    app->modified = true;
    switch (j->kind) {
    case JOB_LINK:
        undo_push(app, N_("Ligar arquivo"));
        app_set_status(app, TR("Ligado: %s"), base_name(j->path));
        tl_log_action("pipeline: ligar %s", j->path);
        break;
    case JOB_APPEND:
        undo_push(app, N_("Anexar arquivo"));
        app_set_status(app, TR("Anexado: %s (%d objetos)"), base_name(j->path), j->count);
        break;
    case JOB_RELOAD:
    case JOB_RELOCATE:
        undo_push(app, N_("Recarregar biblioteca"));
        app_set_status(app, "%s", TR("Biblioteca recarregada (sobrescritas mantidas)"));
        break;
    case JOB_REVERT:
        undo_push(app, N_("Reverter sobrescrita"));
        app_set_status(app, "%s", TR("Sobrescrita devolvida à biblioteca"));
        break;
    }
}

// Runs the job now with a progress panel, or (inside a frame: a menu, a button) between this frame and the next.
static PipeJob s_job;
static bool s_job_queued;

static void job_deferred(App* app, void* user) {
    PipeJob* j = user;
    s_job_queued = false;
    if (!job_prepare(app)) return;
    const char* name = j->kind == JOB_LINK ? N_("Ligando") : j->kind == JOB_APPEND ? N_("Anexando") : N_("Recarregando");
    app_busy_run(app, name, j->path[0] ? base_name(j->path) : "", 0, job_busy, j);
    job_finish(app, j);
}

static bool job_run(App* app, const PipeJob* j) {
    if (s_job_queued) return false;
    s_job = *j;
    if (app_in_frame()) {
        s_job_queued = app_defer(app, job_deferred, &s_job);
        return s_job_queued;
    }
    job_deferred(app, &s_job);
    return s_job.ok;
}

bool app_pipeline_link(App* app, const char* path, const PipeLinkOptions* opt) {
    PipeJob j;
    memset(&j, 0, sizeof j);
    j.kind = JOB_LINK;
    snprintf(j.path, sizeof j.path, "%s", path);
    j.opt = *opt;
    return job_run(app, &j);
}

bool app_pipeline_append(App* app, const char* path) {
    PipeJob j;
    memset(&j, 0, sizeof j);
    j.kind = JOB_APPEND;
    snprintf(j.path, sizeof j.path, "%s", path);
    return job_run(app, &j);
}

bool app_pipeline_reload(App* app, int lib) {
    PipeJob j;
    memset(&j, 0, sizeof j);
    j.kind = JOB_RELOAD;
    j.lib = lib;
    const PipelineData* p = app->scene.pipe;
    if (p && lib >= 0 && lib < p->lib_count) snprintf(j.path, sizeof j.path, "%s", pipe_lib_file_name(&p->libs[lib]));
    return job_run(app, &j);
}

bool app_pipeline_relocate(App* app, int lib, const char* path) {
    PipeJob j;
    memset(&j, 0, sizeof j);
    j.kind = JOB_RELOCATE;
    j.lib = lib;
    snprintf(j.path, sizeof j.path, "%s", path);
    return job_run(app, &j);
}

bool app_pipeline_revert(App* app, int object, uint32_t cats) {
    PipeJob j;
    memset(&j, 0, sizeof j);
    j.kind = JOB_REVERT;
    j.object = object;
    j.cats = cats;
    return job_run(app, &j);
}

void app_pipeline_unlink(App* app, int lib, bool make_local) {
    if (!job_prepare(app)) return;
    PipeEnv e = env_of(app);
    pipeline_unlink(&app->scene, &e, lib, make_local);
    app->modified = true;
    undo_push(app, make_local ? N_("Tornar local") : N_("Remover link"));
    app_set_status(app, "%s", make_local ? TR("Os objetos da biblioteca agora são locais") : TR("Link removido"));
}

void app_pipeline_set_department(App* app, int role) {
    pipeline_set_department(&app->scene, role);
    app->modified = true;
    undo_push(app, N_("Departamento do arquivo"));
}

// Every second: the libraries' files (one stat each). A library saved again goes out of date, or reloads by itself.
void app_pipeline_tick(App* app) {
    static double last;
    PipelineData* p = app->scene.pipe;
    if (!p || !p->lib_count) return;
    double now = tl_time_seconds();
    if (now - last < 1.0) return;
    last = now;
    int changed = pipeline_check_files(&app->scene, app->filepath);
    if (!changed) return;
    int outdated = -1, n = 0;
    for (int i = 0; i < p->lib_count; i++)
        if (p->libs[i].status == PIPE_STATUS_OUTDATED) {
            if (outdated < 0) outdated = i;
            n++;
        }
    if (outdated < 0) return;
    if (p->auto_reload && app->mode == MODE_OBJECT && !app->playing && app->view.modal == MODAL_NONE && !app->busy) {
        app_pipeline_reload(app, n > 1 ? -1 : outdated);
        return;
    }
    app_set_status(app, TR("Pipeline: %s mudou (Arquivo > Pipeline > Recarregar)"), pipe_lib_file_name(&p->libs[outdated]));
}

bool app_pipeline_mode_allowed(App* app, int object, int mode) {
    Scene* s = &app->scene;
    int it = pipeline_object_item(s, object);
    if (it < 0 || mode == MODE_OBJECT) return true;
    const Object* o = &s->objects[object];
    uint32_t need = 0; // any of
    const char* what = "";
    switch (mode) {
    case MODE_EDIT:
        if (o->type == OBJ_ARMATURE) {
            app_set_status(app, "%s", TR("Os ossos vêm do arquivo de rig: edite lá (ou Tornar local)"));
            return false;
        }
        need = PIPE_BIT(PIPE_CAT_GEOMETRY) | PIPE_BIT(PIPE_CAT_UV);
        what = N_("Geometria");
        break;
    case MODE_POSE: need = PIPE_BIT(PIPE_CAT_POSE); what = N_("Pose"); break;
    case MODE_WEIGHT_PAINT: need = PIPE_BIT(PIPE_CAT_WEIGHTS); what = N_("Pesos"); break;
    case MODE_SCULPT:
    case MODE_SCULPT_CURVES: need = PIPE_BIT(PIPE_CAT_GEOMETRY); what = N_("Geometria"); break;
    case MODE_TEXTURE_PAINT: need = PIPE_BIT(PIPE_CAT_MATERIALS) | PIPE_BIT(PIPE_CAT_UV); what = N_("Materiais"); break;
    case MODE_VERTEX_PAINT: need = PIPE_BIT(PIPE_CAT_MATERIALS); what = N_("Materiais"); break;
    default: return true;
    }
    if (pipeline_allowed(s) & need) {
        if (mode == MODE_EDIT && !(pipeline_allowed(s) & PIPE_BIT(PIPE_CAT_GEOMETRY)))
            app_set_status(app, "%s", TR("Objeto ligado: só as UVs editadas são mantidas"));
        return true;
    }
    const PipelineData* p = s->pipe;
    const PipeItem* pi = &p->items[it];
    app_set_status(app, TR("%s vem de %s: o departamento %s não muda %s"), o->name,
                   pi->lib >= 0 && pi->lib < p->lib_count ? pipe_lib_file_name(&p->libs[pi->lib]) : "?",
                   TR(pipe_role_name(p->department)), TR(what));
    return false;
}
