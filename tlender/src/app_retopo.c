// Retopology in the app (app_retopo.h).
#include "app_retopo.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "modifier.h"
#include "modifier_types.h"
#include "platform.h"
#include "renderer.h"
#include "tasks.h"

struct RetopoJob {
    TlThread* thread;
    volatile int32_t done;
    int task;
    Mesh in, out;
    AutoRetopoParams p;
    AutoRetopoGuide* guides;
    vec3* guide_pts;
    AutoRetopoStats stats;
    int result;
    mat4 world;
    char target[TL_NAME_LEN];
    double start;
};

RetopoState* app_retopo(App* app) {
    if (!app->retopo) {
        app->retopo = calloc(1, sizeof *app->retopo);
        if (!app->retopo) return NULL;
        retopo_state_init(app->retopo);
    }
    return app->retopo;
}

void app_retopo_free(App* app) {
    RetopoState* r = app->retopo;
    if (!r) return;
    if (r->job) { // wait for the background job (its task asked to stop)
        task_request_cancel(r->job->task);
        tl_thread_join(r->job->thread);
        mesh_free(&r->job->in);
        mesh_free(&r->job->out);
        free(r->job->guides);
        free(r->job->guide_pts);
        task_end(r->job->task);
        free(r->job);
    }
    retopo_state_free(r);
    free(r);
    app->retopo = NULL;
}

// ---------------------------------------------------------------------------
// Target, retopo mesh and context
// ---------------------------------------------------------------------------

static int find_mesh_object(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0 && object_has_mesh(&s->objects[i])) return i;
    return -1;
}

int app_retopo_target(App* app) { return find_mesh_object(&app->scene, app->scene.retopo.target); }

int app_retopo_mesh_object(App* app) {
    int i = find_mesh_object(&app->scene, app->scene.retopo.mesh);
    return i >= 0 && app->scene.objects[i].type == OBJ_MESH ? i : -1;
}

bool app_retopo_set_target(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || !object_has_mesh(&s->objects[object])) {
        s->retopo.target[0] = '\0';
        return false;
    }
    snprintf(s->retopo.target, sizeof s->retopo.target, "%s", s->objects[object].name);
    if (strcmp(s->retopo.mesh, s->retopo.target) == 0) s->retopo.mesh[0] = '\0'; // one object is not both
    return true;
}

void app_retopo_set_mesh(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) {
        s->retopo.mesh[0] = '\0';
        return;
    }
    snprintf(s->retopo.mesh, sizeof s->retopo.mesh, "%s", s->objects[object].name);
    if (strcmp(s->retopo.mesh, s->retopo.target) == 0) s->retopo.target[0] = '\0';
}

bool app_retopo_active(App* app) { return app->workspace == WS_RETOPO && app_retopo_target(app) >= 0; }

bool app_retopo_running(App* app) { return app->retopo && app->retopo->job; }

// What the manual tools draw on (world space), rebuilt when it changes: the target, or (Scene.retopo.all_visible, the
// default, as RetopoFlow's sources) every visible mesh object but the edited one and the retopo mesh.
static const RetopoSurface* surface(App* app) {
    RetopoState* r = app_retopo(app);
    int t = app_retopo_target(app);
    if (!r || t < 0) return NULL;
    Scene* s = &app->scene;
    int rm = app_retopo_mesh_object(app);
    const Mesh* ms[64];
    mat4 ws[64];
    int n = 0;
    if (s->retopo.all_visible) {
        for (int i = 0; i < s->object_count && n < 64; i++) {
            Object* o = &s->objects[i];
            if (!o->visible || !object_has_mesh(o) || o->display_type != DISPLAY_SOLID) continue;
            if (app->mode == MODE_EDIT && i == app->edit_object) continue;
            if (i == rm && i != t) continue; // the retopo mesh is drawn, not drawn on
            const Mesh* m = object_eval_mesh(s, o);
            if (!m || !m->face_count) continue;
            ms[n] = m;
            ws[n++] = object_matrix(o);
        }
    }
    if (!n) {
        const Mesh* m = object_eval_mesh(s, &s->objects[t]);
        if (!m || !m->face_count) return NULL;
        ms[0] = m;
        ws[0] = object_matrix(&s->objects[t]);
        n = 1;
    }
    uint64_t key = n == 1 ? retopo_surface_key(ms[0], ws[0]) : 1469598103934665603ull;
    if (n > 1)
        for (int k = 0; k < n; k++) key = (key ^ retopo_surface_key(ms[k], ws[k])) * 1099511628211ull;
    if (r->surf.key != key || !r->surf.node_count) {
        double t0 = tl_time_seconds();
        if (!retopo_surface_build_many(&r->surf, ms, ws, n)) {
            app_set_status(app, "%s", TR("Memória insuficiente para a superfície do alvo"));
            r->surf_object = -1;
            return NULL;
        }
        r->surf.key = key;
        r->surf_object = t;
        double dt = tl_time_seconds() - t0;
        if (dt > 0.2) app_set_status(app, TR("Superfície do alvo pronta: %u triângulos em %.2f s"), r->surf.tri_count, dt);
    }
    return &r->surf;
}

// The edited retopo mesh (Edit Mode of a mesh that isn't the target), its object.
static Mesh* retopo_mesh(App* app, Object** obj) {
    Mesh* m = app_edit_mesh(app);
    if (!m || app->edit_object == app_retopo_target(app)) return NULL;
    if (obj) *obj = app_mode_object(app);
    return m;
}

static void make_env(App* app, RetopoEnv* e) {
    memset(e, 0, sizeof *e);
    e->view = &app->view;
    e->ui_scale = app->ui_scale;
    Object* o = NULL;
    e->m = retopo_mesh(app, &o);
    e->obj = o ? object_matrix(o) : mat4_identity();
    e->surf = surface(app);
    e->project = app->scene.retopo.project;
    e->mirror_x = app->scene.retopo.mirror_x;
}

static bool make_ctx(App* app, RetopoCtx* c) {
    RetopoEnv e;
    make_env(app, &e);
    return retopo_env_ctx(&e, c);
}

float app_retopo_world_per_px(App* app, vec3 p) { return retopo_view_world_per_px(&app->view, p); }

void app_retopo_set_tool(App* app, int tool) {
    RetopoState* r = app_retopo(app);
    if (!r) return;
    r->tool = r->tool == tool ? RT_TOOL_NONE : tool;
    retopo_state_reset_press(r);
    if (r->tool != RT_TOOL_NONE && r->tool != RT_TOOL_GUIDES && !retopo_mesh(app, NULL))
        app_set_status(app, "%s", TR("Crie ou selecione a malha de retopo (Nova malha de retopo) e entre no Modo Edição"));
    if (r->tool != RT_TOOL_NONE && app_retopo_target(app) < 0)
        app_set_status(app, "%s", TR("Escolha o objeto alvo (o high poly) no painel Retopologia"));
}

// ---------------------------------------------------------------------------
// The target follows the selection
// ---------------------------------------------------------------------------

// A mesh drawn over the target rather than drawn on: the remembered retopo mesh, an empty mesh, or one named by the
// workspace ("..._retopo", "..._auto").
static bool looks_like_retopo(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0) return false;
    if (strcmp(o->name, s->retopo.mesh) == 0) return true;
    if (!s->meshes[o->mesh].face_count) return true;
    size_t n = strlen(o->name);
    return (n > 7 && strcmp(o->name + n - 7, "_retopo") == 0) || (n > 5 && strcmp(o->name + n - 5, "_auto") == 0);
}

static uint64_t selection_key(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    h = (h ^ (uint64_t)(uint32_t)s->active) * 1099511628211ull;
    h = (h ^ (uint64_t)(uint32_t)s->object_count) * 1099511628211ull;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected) h = (h ^ (uint64_t)(i + 1)) * 1099511628211ull;
    return h;
}

// In the workspace, when the selection changes (or on entering it): the selected retopo mesh enters Edit Mode on it
// (the target stays), any other selected mesh becomes the target. Tab out of Edit Mode keeps the selection, so it
// stays out.
static void follow_selection(App* app) {
    RetopoState* r = app_retopo(app);
    Scene* s = &app->scene;
    if (!r) return;
    if (app->workspace != WS_RETOPO) {
        r->seen_active = -2; // entering the workspace looks again
        return;
    }
    // Edit Mode on a mesh that isn't the target: it is the retopo mesh
    if (app->mode == MODE_EDIT && app->edit_object >= 0 && app->edit_object < s->object_count &&
        app->edit_object != app_retopo_target(app) && s->objects[app->edit_object].type == OBJ_MESH &&
        strcmp(s->retopo.mesh, s->objects[app->edit_object].name) != 0)
        app_retopo_set_mesh(app, app->edit_object);
    uint64_t key = selection_key(s);
    bool changed = r->seen_active == -2 || key != r->seen_selection;
    r->seen_active = s->active;
    r->seen_selection = key;
    if (!changed || app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE || r->pressed) return;
    int a = s->active;
    if (a < 0 || a >= s->object_count || !s->objects[a].selected || !object_has_mesh(&s->objects[a])) return;
    if (looks_like_retopo(s, a) && a != app_retopo_target(app)) {
        app_retopo_set_mesh(app, a);
        if (app_retopo_target(app) >= 0 && app_set_mode(app, MODE_EDIT))
            app_set_status(app, TR("Editando a malha de retopo \"%s\" sobre o alvo \"%s\""), s->objects[a].name,
                           s->retopo.target);
        r->seen_selection = selection_key(s);
        return;
    }
    if (a != app_retopo_target(app) && app_retopo_set_target(app, a))
        app_set_status(app, TR("Alvo da retopo: %s"), s->objects[a].name);
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

static void new_mesh(App* app) {
    Scene* s = &app->scene;
    int t = app_retopo_target(app);
    if (t < 0 && s->active >= 0 && s->active < s->object_count && object_has_mesh(&s->objects[s->active])) {
        app_retopo_set_target(app, s->active);
        t = s->active;
    }
    if (t < 0) {
        app_set_status(app, "%s", TR("Selecione o objeto alvo (o high poly) primeiro"));
        return;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (!scene_reserve_objects(s, s->object_count + 1)) return;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return;
    s->meshes[mi].refcount = 1;
    mesh_rebuild(&s->meshes[mi]);
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%s_retopo", s->objects[t].name);
    mat4 tw = object_matrix(&s->objects[t]);
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return;
    o->mesh = mi;
    object_set_world_matrix(o, tw);
    o->color[0] = 0.55f, o->color[1] = 0.7f, o->color[2] = 0.95f;
    int idx = s->object_count - 1;
    if (s->retopo.mirror_x) {
        int md = mods_add(s, idx, MOD_MIRROR);
        if (md >= 0) modifier_set_param(&s->mods.items[md], "use_clip", "1");
    }
    scene_select_only(s, idx);
    app_retopo_set_mesh(app, idx);
    undo_push(app, N_("Nova malha de retopo"));
    app_set_mode(app, MODE_EDIT);
    if (app->retopo && app->retopo->tool == RT_TOOL_NONE) app->retopo->tool = RT_TOOL_DRAW;
    app_set_status(app, TR("Malha de retopo \"%s\" criada: desenhe sobre \"%s\""), o->name, s->retopo.target);
}

static void toggle_mirror(App* app) {
    Scene* s = &app->scene;
    s->retopo.mirror_x = !s->retopo.mirror_x;
    Object* o;
    if (retopo_mesh(app, &o) || (app->mode == MODE_OBJECT && s->active >= 0)) {
        int idx = retopo_mesh(app, NULL) ? app->edit_object : s->active;
        if (idx != app_retopo_target(app) && idx >= 0 && s->objects[idx].type == OBJ_MESH) {
            int md = mods_find(s, idx, MOD_MIRROR);
            if (s->retopo.mirror_x && md < 0) {
                md = mods_add(s, idx, MOD_MIRROR);
                if (md >= 0) modifier_set_param(&s->mods.items[md], "use_clip", "1");
            } else if (!s->retopo.mirror_x && md >= 0) {
                mods_remove(s, md);
            }
            undo_push(app, s->retopo.mirror_x ? N_("Espelho X da retopo ligado") : N_("Espelho X da retopo desligado"));
        }
    }
    app_set_status(app, "%s", s->retopo.mirror_x ? TR("Espelho X ligado (modificador Mirror com recorte)")
                                                  : TR("Espelho X desligado"));
}

static int job_thread(void* arg) {
    RetopoJob* j = arg;
    j->result = autoretopo_run(&j->in, &j->p, &j->out, &j->stats, j->task);
    tl_atomic_store(&j->done, 1);
    return 0;
}

static void start_auto(App* app) {
    RetopoState* r = app_retopo(app);
    Scene* s = &app->scene;
    int t = app_retopo_target(app);
    if (!r || t < 0) {
        app_set_status(app, "%s", TR("Escolha o objeto alvo (o high poly) no painel Retopologia"));
        return;
    }
    if (r->job) return;
    const Mesh* m = object_eval_mesh(s, &s->objects[t]);
    if (!m || !m->face_count) return;
    RetopoJob* j = calloc(1, sizeof *j);
    if (!j) return;
    mesh_copy(&j->in, m);
    j->in.used = true;
    const SceneRetopo* sr = &s->retopo;
    autoretopo_params_default(&j->p);
    j->p.target_faces = sr->auto_faces;
    j->p.adaptive = sr->auto_adaptive;
    j->p.pure_quads = sr->auto_pure_quads;
    j->p.sharp_angle = sr->auto_sharp_angle;
    j->p.detect_sharp = sr->auto_detect_sharp;
    j->p.keep_boundary = sr->auto_keep_boundary;
    j->p.use_seams = sr->auto_use_seams;
    j->p.use_materials = sr->auto_use_materials;
    j->p.symmetry = sr->auto_symmetry;
    j->p.curvature_align = sr->auto_curvature;
    j->p.guide_strength = sr->auto_guide_strength;
    j->p.smooth_iterations = sr->auto_smooth;
    if (sr->guide_count) {
        j->guide_pts = malloc(sizeof *j->guide_pts * sr->pts_count);
        j->guides = malloc(sizeof *j->guides * sr->guide_count);
        if (j->guide_pts && j->guides) {
            memcpy(j->guide_pts, sr->guide_pts, sizeof *j->guide_pts * sr->pts_count);
            for (uint32_t g = 0; g < sr->guide_count; g++) {
                j->guides[g].p = j->guide_pts + sr->guide_start[g];
                j->guides[g].n = (int)(sr->guide_start[g + 1] - sr->guide_start[g]);
            }
            j->p.guides = j->guides;
            j->p.guide_count = (int)sr->guide_count;
        }
    }
    j->world = object_matrix(&s->objects[t]);
    snprintf(j->target, sizeof j->target, "%s", s->objects[t].name);
    j->task = task_begin(N_("Retopologia automática"), TASK_CANCELLABLE);
    task_set_detail(j->task, j->target);
    j->start = tl_time_seconds();
    j->thread = tl_thread_start(job_thread, j);
    if (!j->thread) {
        task_end(j->task);
        mesh_free(&j->in);
        free(j->guides);
        free(j->guide_pts);
        free(j);
        app_set_status(app, "%s", TR("Não foi possível iniciar a retopologia automática"));
        return;
    }
    r->job = j;
    app_set_status(app, TR("Retopologia automática de \"%s\" em segundo plano (%d faces)..."), j->target, j->p.target_faces);
}

// The finished job: its mesh becomes a new object over the target, with the report.
static void finish_auto(App* app) {
    RetopoState* r = app->retopo;
    RetopoJob* j = r->job;
    tl_thread_join(j->thread);
    task_end(j->task);
    Scene* s = &app->scene;
    if (j->result == 1 && j->out.face_count) {
        int mi = scene_reserve_objects(s, s->object_count + 1) ? scene_alloc_mesh(s) : -1;
        if (mi >= 0) {
            if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
            Mesh* dst = &s->meshes[mi];
            *dst = j->out;
            memset(&j->out, 0, sizeof j->out);
            dst->used = true;
            dst->refcount = 1;
            dst->gpu_dirty = true;
            dst->overlay_dirty = true;
            mesh_set_smooth(dst, true);
            char name[TL_NAME_LEN];
            snprintf(name, sizeof name, "%s_auto", j->target);
            Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
            if (o) {
                o->mesh = mi;
                object_set_world_matrix(o, j->world);
                int idx = s->object_count - 1;
                scene_select_only(s, idx);
                app_retopo_set_mesh(app, idx); // selecting it later edits it (it is not a new target)
                r->seen_selection = selection_key(s);
                r->seen_active = s->active;
                // the report against the target
                RetopoSurface ts;
                memset(&ts, 0, sizeof ts);
                if (retopo_surface_build(&ts, &j->in, mat4_identity())) {
                    retopo_quality(dst, mat4_identity(), &ts, &r->report);
                    r->report_stats = j->stats;
                    r->have_report = true;
                    snprintf(r->report_name, sizeof r->report_name, "%s", o->name);
                    retopo_surface_free(&ts);
                }
                undo_push(app, N_("Retopologia automática"));
                app_set_status(app, TR("Retopologia automática: %u faces (%.1f%% quads, %u vértices irregulares) em %.2f s"),
                               dst->face_count, r->report.quad_pct, r->report.irregular, j->stats.t_total);
            }
        }
    } else if (j->result < 0) {
        app_set_status(app, "%s", TR("Retopologia automática cancelada"));
    } else {
        app_set_status(app, "%s", TR("A retopologia automática falhou (malha sem faces ou memória insuficiente)"));
    }
    mesh_free(&j->in);
    mesh_free(&j->out);
    free(j->guides);
    free(j->guide_pts);
    free(j);
    r->job = NULL;
}

void app_retopo_tick(App* app) {
    if (app->retopo && app->retopo->job && tl_atomic_load(&app->retopo->job->done)) finish_auto(app);
    if (app->retopo || app->workspace == WS_RETOPO) follow_selection(app);
}

void app_retopo_op(App* app, int op) {
    RetopoState* r = app_retopo(app);
    if (!r) return;
    Scene* s = &app->scene;
    RetopoCtx c;
    switch (op) {
    case RT_OP_NEW_MESH: new_mesh(app); return;
    case RT_OP_MIRROR: toggle_mirror(app); return;
    case RT_OP_AUTO: start_auto(app); return;
    case RT_OP_CLEAR_GUIDES:
        scene_retopo_clear_guides(&s->retopo);
        app_set_status(app, "%s", TR("Guias removidas"));
        return;
    case RT_OP_UNDO_GUIDE: scene_retopo_remove_last_guide(&s->retopo); return;
    case RT_OP_EDIT_RETOPO: {
        int rm = app_retopo_mesh_object(app);
        if (rm < 0 || app_retopo_target(app) < 0) return;
        if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
        scene_select_only(s, rm);
        if (app_set_mode(app, MODE_EDIT)) r->seen_selection = selection_key(s);
        return;
    }
    case RT_OP_TARGET_ACTIVE:
        if (s->active >= 0 && app_retopo_set_target(app, s->active))
            app_set_status(app, TR("Alvo da retopo: %s"), s->objects[s->active].name);
        return;
    default: break;
    }
    if (!make_ctx(app, &c)) {
        app_set_status(app, "%s", TR("Entre no Modo Edição da malha de retopo, com um alvo escolhido"));
        return;
    }
    if (op == RT_OP_PATCH) {
        uint32_t n = retopo_patch(&c);
        if (!n) {
            app_set_status(app, "%s", TR("Selecione um loop de borda fechado para preencher"));
            return;
        }
        undo_push(app, N_("Remendo (preencher com quads)"));
        app_set_status(app, TR("Remendo: %u face(s)"), n);
    } else if (op == RT_OP_PROJECT) {
        RetopoCtx cp = c;
        if (!cp.surf) cp.surf = surface(app);
        uint32_t* sel = malloc(sizeof *sel * (c.m->vert_count + 1));
        uint32_t ns = 0;
        for (uint32_t v = 0; sel && v < c.m->vert_count; v++)
            if (c.m->vsel[v]) sel[ns++] = v;
        uint32_t n = ns ? retopo_project_verts(&cp, sel, ns) : retopo_project_verts(&cp, NULL, 0);
        free(sel);
        undo_push(app, N_("Projetar na superfície"));
        app_set_status(app, TR("%u vértice(s) projetado(s) no alvo"), n);
    } else if (op == RT_OP_RELAX) {
        float* w = calloc(c.m->vert_count + 1, sizeof *w);
        if (!w) return;
        uint32_t ns = 0;
        for (uint32_t v = 0; v < c.m->vert_count; v++) ns += (w[v] = c.m->vsel[v] ? 1.0f : 0.0f) > 0.0f;
        if (!ns)
            for (uint32_t v = 0; v < c.m->vert_count; v++) w[v] = 1.0f;
        if (!c.surf) c.surf = surface(app);
        retopo_relax(&c, w, 6, 0.6f, true);
        free(w);
        undo_push(app, N_("Relaxar a retopo"));
        app_set_status(app, "%s", TR("Relaxado sobre a superfície"));
    }
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

static void show_event(App* app, const RetopoState* r, const RetopoEvent* ev) {
    Scene* s = &app->scene;
    if (ev->guide) {
        int t = app_retopo_target(app);
        mat4 inv;
        if (t >= 0 && r->stroke_n >= 2 && mat4_inverse(object_matrix(&s->objects[t]), &inv)) {
            vec3* p = malloc(sizeof *p * (size_t)r->stroke_n);
            if (p) {
                for (int i = 0; i < r->stroke_n; i++) p[i] = mat4_mul_point(inv, r->stroke[i]);
                scene_retopo_add_guide(&s->retopo, p, (uint32_t)r->stroke_n);
                free(p);
            }
        }
    }
    if (ev->undo) undo_push(app, ev->undo);
    switch (ev->msg) {
    case RT_MSG_CONTOUR_COUNT: app_set_status(app, TR("Vértices do contorno: %d"), ev->msg_n); break;
    case RT_MSG_CONTOUR_LINKED: app_set_status(app, TR("Contorno ligado ao anterior: %u quads"), (unsigned)ev->msg_n); break;
    case RT_MSG_CONTOUR_RING: app_set_status(app, TR("Contorno: anel de %d vértices"), ev->msg_n); break;
    case RT_MSG_CONTOUR_MISS:
        app_set_status(app, "%s", TR("O traço não corta o alvo: arraste através de uma parte (braço, perna, dedo)"));
        break;
    case RT_MSG_GUIDE:
        app_set_status(app, TR("Guia %u adicionada: a retopologia automática segue o seu fluxo"), s->retopo.guide_count);
        break;
    case RT_MSG_PRESS_CANCELLED: app_set_status(app, "%s", TR("Traço cancelado: a malha mudou")); break;
    default: break;
    }
}

bool app_retopo_input(App* app, float mx, float my, bool hover, bool keys_ok) {
    RetopoState* r = app->retopo;
    if (!r) return false;
    if (app->workspace != WS_RETOPO || r->tool == RT_TOOL_NONE || app->view.modal != MODAL_NONE) {
        if (r->pressed) retopo_state_reset_press(r);
        return false;
    }
    ImGuiIO* io = igGetIO_Nil();
    RetopoEnv e;
    make_env(app, &e);
    RetopoInput in = { 0 };
    in.mx = mx;
    in.my = my;
    in.hover = hover;
    in.keys_ok = keys_ok;
    in.clicked = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    in.down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    in.shift = io->KeyShift;
    in.ctrl = io->KeyCtrl;
    in.nav = io->KeyAlt && app->prefs.emulate_3button; // Alt + left: navigation
    in.escape = igIsKeyPressed_Bool(ImGuiKey_Escape, false);
    in.wheel = io->MouseWheel;
    RetopoEvent ev;
    bool took = retopo_tool_input(r, &e, &in, &ev);
    show_event(app, r, &ev);
    return took;
}

void app_retopo_after_transform(App* app) {
    if (app->workspace != WS_RETOPO || !app->scene.retopo.project) return;
    RetopoCtx c;
    if (!make_ctx(app, &c) || !c.surf) return;
    uint32_t n = 0;
    uint32_t* sel = malloc(sizeof *sel * (c.m->vert_count + 1));
    if (!sel) return;
    for (uint32_t v = 0; v < c.m->vert_count; v++)
        if (c.m->vsel[v]) sel[n++] = v;
    if (n) retopo_project_verts(&c, sel, n);
    free(sel);
}

void app_retopo_overlay(App* app, EditOverlay* e) {
    e->retopo = false;
    if (app->workspace != WS_RETOPO || !app->scene.retopo.overlay || !retopo_mesh(app, NULL)) return;
    e->retopo = true;
    e->retopo_offset = app->scene.retopo.offset;
    e->retopo_alpha = app->scene.retopo.alpha;
}
