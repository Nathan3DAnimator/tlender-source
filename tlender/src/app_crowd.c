// The app side of the crowd nodes (app_crowd.h).
#include "app_crowd.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "animgraph.h"
#include "app.h"
#include "crowd.h"
#include "i18n.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"
#include "platform.h"

static void frame_new_nodes(NodeTree* t, int first) {
    if (first >= t->node_count) return;
    float x0 = 1e9f, y0 = 1e9f;
    for (int i = first; i < t->node_count; i++) {
        x0 = fminf(x0, t->nodes[i].x);
        y0 = fminf(y0, t->nodes[i].y);
    }
    t->view_x = x0 - 40.0f;
    t->view_y = y0 - 40.0f;
}

void app_crowd_tick(App* app) {
    Scene* s = &app->scene;
    char base[1024]; // "//" of the disk caches: the .tlend's folder
    app_output_base_dir(app, base, sizeof base);
    crowd_set_base_dir(base);
    if (!s->crowd_tree || !s->crowd_tree->node_count || sim_interactive()) return;
    if (app->mode != MODE_OBJECT && app->mode != MODE_POSE) return; // editing a mesh: the crowd waits
    crowd_evaluate(s); // cheap when nothing changed (it only shows the frame it has)
}

void app_crowd_template(App* app, int index) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    NodeTree* t = crowdtree_ensure(s);
    const CrowdTemplate* tp = crowd_template_at(index);
    if (!t || !tp) return;
    int first = t->node_count;
    int n = crowd_template_apply(s, t, index, s->cursor);
    if (n <= 0) {
        app_set_status(app, "%s", TR("Não foi possível criar o template"));
        return;
    }
    frame_new_nodes(t, first);
    scene_evaluate(s, -1);
    app_anim_changed(app);
    undo_push(app, tp->name);
    app_set_status(app, TR("Template \"%s\": %d nodes"), TR(tp->name), n);
}

void app_crowd_clear(App* app) {
    Scene* s = &app->scene;
    if (!s->crowd_tree || !s->crowd_tree->node_count) return;
    nodetree_init(s->crowd_tree);
    undo_push(app, N_("Limpar a árvore de multidões"));
}

int app_crowd_index(const App* app, int node) {
    const NodeTree* t = app->scene.crowd_tree;
    if (!t || node < 0 || node >= t->node_count || t->nodes[node].type != CROWD_NODE_SIM) return -1;
    int k = 0;
    for (int i = 0; i < node; i++) k += t->nodes[i].type == CROWD_NODE_SIM;
    return k;
}

static void bake_job(App* app, void* user) {
    int i = (int)(intptr_t)user;
    char err[256] = "";
    if (crowd_bake(&app->scene, i, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake da multidão pronto"));
    else app_set_status(app, "%s: %s", TR("Bake da multidão"), err[0] ? err : TR("falhou"));
}

static void bake_deferred(App* app, void* user) {
    app_busy_run(app, N_("Bake da multidão"), "", TASK_CANCELLABLE, bake_job, user);
}

void app_crowd_bake(App* app, int node) {
    int i = app_crowd_index(app, node);
    if (i >= 0) app_defer(app, bake_deferred, (void*)(intptr_t)i);
}

static void bake_all_job(App* app, void* user) {
    (void)user;
    int n = crowd_count(&app->scene);
    for (int i = 0; i < n && !task_cancel_requested(task_busy_id()); i++) {
        char err[256] = "";
        task_step_push((float)i / (float)n, (float)(i + 1) / (float)n);
        crowd_bake(&app->scene, i, task_busy_id(), err, sizeof err);
        task_step_pop();
    }
    app_set_status(app, "%s", TR("Bake das multidões pronto"));
}

static void bake_all_deferred(App* app, void* user) { app_busy_run(app, N_("Bake das multidões"), "", TASK_CANCELLABLE, bake_all_job, user); }

void app_crowd_bake_all(App* app) { app_defer(app, bake_all_deferred, NULL); }

void app_crowd_free_bake(App* app, int node) {
    int i = app_crowd_index(app, node);
    if (i < 0) return;
    crowd_free_bake(&app->scene, i);
    app_set_status(app, "%s", TR("Bake liberado"));
}

void app_crowd_reset(App* app, int node) {
    int i = app_crowd_index(app, node);
    if (i < 0) return;
    crowd_reset(&app->scene, i);
    app_set_status(app, "%s", TR("Cache limpo: a simulação começa de novo"));
}

// The agent type node a crowd anim graph node feeds, -1.
static int agent_of_graph(const NodeTree* t, int node) {
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].from == node && t->links[i].to >= 0 && t->links[i].to < t->node_count &&
            t->nodes[t->links[i].to].type == CROWD_NODE_AGENT)
            return t->links[i].to;
    return -1;
}

static int object_named(const Scene* s, const char* name) {
    for (int i = 0; name[0] && i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int graph_named(const Scene* s, const char* name) {
    for (int i = 0; name[0] && i < s->graph_cap; i++)
        if (s->graphs[i].used && strcmp(s->graphs[i].name, name) == 0) return i;
    return -1;
}

void app_crowd_graph_new(App* app, int node) {
    Scene* s = &app->scene;
    NodeTree* t = s->crowd_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    int ag = agent_of_graph(t, node);
    int obj = ag >= 0 ? object_named(s, t->nodes[ag].image) : -1;
    if (obj < 0 || s->objects[obj].type != OBJ_ARMATURE) {
        app_set_status(app, "%s", TR("Ligue este node a um Tipo de agente com um personagem (armature)"));
        return;
    }
    int g = crowd_graph_template(s, obj, NULL);
    AnimGraph* gr = scene_graph(s, g);
    if (!gr) return;
    snprintf(t->nodes[node].image, sizeof t->nodes[node].image, "%s", gr->name);
    undo_push(app, N_("Anim graph de multidão"));
    int idle = crowd_find_action(s, obj, 0), walk = crowd_find_action(s, obj, 1), run = crowd_find_action(s, obj, 2);
    app_set_status(app, TR("%s: parado %s, andando %s, correndo %s"), gr->name, idle >= 0 ? s->actions[idle].name : "-",
                   walk >= 0 ? s->actions[walk].name : "-", run >= 0 ? s->actions[run].name : "-");
}

void app_crowd_graph_edit(App* app, int node) {
    Scene* s = &app->scene;
    NodeTree* t = s->crowd_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    int g = graph_named(s, t->nodes[node].image);
    if (g < 0) {
        app_crowd_graph_new(app, node);
        g = graph_named(s, t->nodes[node].image);
        if (g < 0) return;
    }
    app->ag_editor_graph = g;
    // the AnimGraph editor shows the active armature's graph: the agent's character when it has none of its own (the
    // graph stays off on it: the crowd runs it), else no active object
    int ag = agent_of_graph(t, node);
    int obj = ag >= 0 ? object_named(s, t->nodes[ag].image) : -1;
    if (obj >= 0 && s->objects[obj].type == OBJ_ARMATURE && (s->objects[obj].anim_graph < 0 || s->objects[obj].anim_graph == g)) {
        s->objects[obj].anim_graph = g;
        s->objects[obj].anim_graph_on = false;
        scene_select_only(s, obj);
    } else if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_ARMATURE) {
        scene_deselect_all(s);
        s->active = -1;
    }
    if (app->workspace != WS_CROWD && app->workspace != WS_ANIMGRAPH) app_set_workspace(app, WS_CROWD);
    app_set_status(app, TR("Editando \"%s\" no editor AnimGraph"), s->graphs[g].name);
}

void app_crowd_focus(App* app, NodeTree* t, int node) {
    Scene* s = &app->scene;
    if (!t || node < 0 || node >= t->node_count || app->mode != MODE_OBJECT) return;
    if (crowdnode_name_kind(t->nodes[node].type) != CROWDN_OBJECT) return;
    int o = object_named(s, t->nodes[node].image);
    if (o >= 0) scene_select_only(s, o);
}

void app_crowd_export(App* app, bool alembic) {
    Scene* s = &app->scene;
    if (!crowd_count(s)) {
        app_set_status(app, "%s", TR("Nenhuma multidão para exportar."));
        return;
    }
    char path[1024];
    app_output_base_dir(app, path, sizeof path);
    size_t n = strlen(path);
    snprintf(path + n, sizeof path - n, alembic ? "/crowd.abc" : "/crowd.usdc");
    if (!platform_file_dialog_ext(app->window, true, alembic ? TR("Alembic (.abc)") : TR("USD (.usd, .usda, .usdc)"),
                                  alembic ? "abc" : "usdc;usd;usda", path, sizeof path))
        return;
    CrowdExportOptions opt;
    crowd_export_defaults(&opt, alembic);
    char err[256] = "";
    int meshes = 0, frames = 0;
    double t0 = tl_time_seconds();
    if (crowd_export(s, path, &opt, &meshes, &frames, err, sizeof err))
        app_set_status(app, TR("Multidão exportada: %d malhas e os agentes, %d quadros em %.1f s"), meshes, frames, tl_time_seconds() - t0);
    else app_set_status(app, "%s: %s", TR("Exportar a multidão"), err);
}

void app_crowd_pick_cache(App* app, int node) {
    NodeTree* t = app->scene.crowd_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    char path[1024];
    int i = app_crowd_index(app, node);
    if (i < 0 || !crowd_cache_path(&app->scene, i, path, sizeof path)) app_output_base_dir(app, path, sizeof path);
    if (!platform_folder_dialog(app->window, TR("A pasta do cache da multidão"), path, sizeof path)) return;
    snprintf(t->nodes[node].image, sizeof t->nodes[node].image, "%s", path);
    undo_push(app, N_("Pasta do cache"));
}
