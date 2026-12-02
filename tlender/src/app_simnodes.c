// The app side of the simulation nodes (app_simnodes.h).
#include "app_simnodes.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_sim.h"
#include "granular.h"
#include "i18n.h"
#include "io_common.h"
#include "liquid.h"
#include "material_presets.h"
#include "renderer.h"
#include "scene.h"
#include "simnodes.h"
#include "smoke_presets.h"
#include "smoke_sim.h"
#include "tasks.h"
#include "ui.h"
#include "volume_object.h"

static struct {
    char warning[200];
    int active_object; // the scene's active object last frame (a click in the 3D view makes its node active)
    double last_pull;
} g = { "", -1, 0.0 };

static void release_freed(App* app, const SimSyncResult* r) {
    for (int i = 0; i < r->freed_count; i++) {
        Mesh* m = &app->scene.meshes[r->freed[i]];
        renderer_release_mesh(&app->renderer, &app->vk, m); // destroyed once the frames in flight finish
        mesh_free(m);
    }
}

static void sync_now(App* app) {
    Scene* s = &app->scene;
    SimSyncResult r;
    simtree_sync(s, s->sim_tree, s->cursor, &r);
    release_freed(app, &r);
    if (r.warning[0] && strcmp(r.warning, g.warning) != 0) app_set_status(app, "%s", r.warning);
    snprintf(g.warning, sizeof g.warning, "%s", r.warning);
    if (r.removed) app_set_status(app, TR("%d objeto(s) removido(s) com os seus nodes"), r.removed);
}

void app_simnodes_tick(App* app) {
    Scene* s = &app->scene;
    NodeTree* t = s->sim_tree;
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return; // editing an object: later
    if (t) {
        // a setting changed in the Properties comes back to its node (four times a second is plenty)
        double now = igGetTime();
        if (now - g.last_pull > 0.25) {
            g.last_pull = now;
            simtree_pull(s, t);
        }
        // an object picked in the 3D view makes its node active (the node editor shows what it is)
        if (s->active != g.active_object) {
            g.active_object = s->active;
            if (s->active >= 0 && s->active < s->object_count)
                for (int i = 0; i < t->node_count; i++) {
                    int k = simnode_name_kind(t->nodes[i].type);
                    if ((k == SIMN_OWNED_OBJECT || k == SIMN_OBJECT) && strcmp(t->nodes[i].image, s->objects[s->active].name) == 0) {
                        for (int j = 0; j < t->node_count; j++) t->nodes[j].selected = j == i;
                        t->active = i;
                        break;
                    }
                }
        }
    }
    if (!simtree_needs_sync(s, t)) return;
    sync_now(app);
}

const char* app_simnodes_warning(const App* app) {
    (void)app;
    return g.warning;
}

int app_simnodes_object_count(const App* app) {
    const NodeTree* t = app->scene.sim_tree;
    int n = 0;
    for (int i = 0; t && i < t->node_count; i++) n += simnode_object(&app->scene, &t->nodes[i]) >= 0;
    return n;
}

static void frame_new_nodes(NodeTree* t, int first) {
    // the view on the new nodes (the template lands right of the existing ones)
    if (first >= t->node_count) return;
    float x0 = 1e9f, y0 = 1e9f;
    for (int i = first; i < t->node_count; i++) {
        x0 = fminf(x0, t->nodes[i].x);
        y0 = fminf(y0, t->nodes[i].y);
    }
    t->view_x = x0 - 40.0f;
    t->view_y = y0 - 40.0f;
}

void app_simnodes_template(App* app, int index) {
    Scene* s = &app->scene;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    NodeTree* t = simtree_ensure(s);
    if (!t) return;
    vec3 size, at = app_sim_preset_anchor(app, &size); // under the selected object, else the 3D cursor
    int first = t->node_count;
    int n = simtemplate_apply(s, t, index, at);
    const SimTemplate* tp = simtemplate_at(index);
    if (n <= 0) {
        app_set_status(app, "%s", TR("Não foi possível criar o template"));
        return;
    }
    frame_new_nodes(t, first);
    sync_now(app);
    // the new simulation's domain selected (the Physics tab shows it)
    for (int i = first; i < t->node_count; i++)
        if (simnode_solver(t->nodes[i].type) >= 0) {
            int o = simnode_object(s, &t->nodes[i]);
            if (o >= 0) scene_select_only(s, o);
            t->active = i;
            break;
        }
    app_set_status(app, TR("Template \"%s\": %d nodes"), tp ? TR(tp->name) : "", n);
    undo_push(app, N_("Template de simulação"));
}

void app_simnodes_adopt(App* app) {
    Scene* s = &app->scene;
    NodeTree* t = simtree_ensure(s);
    if (!t) return;
    int first = t->node_count;
    int n = simtree_adopt_scene(s, t);
    if (n <= 0) {
        app_set_status(app, "%s", TR("Nenhuma simulação nova na cena"));
        return;
    }
    frame_new_nodes(t, first);
    sync_now(app);
    app_set_status(app, TR("%d nodes das simulações da cena"), n);
    undo_push(app, N_("Importar simulações da cena"));
}

void app_simnodes_clear(App* app) {
    NodeTree* t = app->scene.sim_tree;
    if (!t || !t->node_count) return;
    nodetree_init(t);
    sync_now(app);
    undo_push(app, N_("Limpar nodes de simulação"));
}

// --- Solvers ---------------------------------------------------------------------------------------------------------

static const char* solver_type_id(int node_type) {
    switch (node_type) {
    case SIM_NODE_GAS: return "SMOKE";
    case SIM_NODE_LIQUID: return "LIQUID";
    case SIM_NODE_TERRAIN: return "GRANULAR";
    default: return NULL;
    }
}

bool app_simnodes_instance(App* app, int node, const SimType** type, int* instance) {
    Scene* s = &app->scene;
    NodeTree* t = s->sim_tree;
    if (!t || node < 0 || node >= t->node_count) return false;
    const char* id = solver_type_id(t->nodes[node].type);
    int o = simnode_object(s, &t->nodes[node]);
    const SimType* st = id ? sim_type_find(id) : NULL;
    if (!st || o < 0 || !st->count || !st->instance) return false;
    for (int i = 0; i < st->count(s); i++) {
        char name[128];
        int obj = -1;
        st->instance(s, i, name, sizeof name, &obj);
        if (obj == o) {
            *type = st;
            *instance = i;
            return true;
        }
    }
    return false;
}

bool app_simnodes_stats(App* app, int node, SimStats* out) {
    const SimType* st;
    int i;
    memset(out, 0, sizeof *out);
    if (!app_simnodes_instance(app, node, &st, &i) || !st->stats) return false;
    st->stats(&app->scene, i, out);
    return true;
}

static void bake_job(App* app, void* user) {
    int node = (int)(intptr_t)user;
    const SimType* st;
    int i;
    if (!app_simnodes_instance(app, node, &st, &i) || !st->bake) return;
    char err[256] = "";
    if (st->bake(&app->scene, i, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake da simulação pronto"));
    else app_set_status(app, "%s: %s", TR("Bake da simulação"), err[0] ? TR(err) : TR("falhou"));
}

static void bake_deferred(App* app, void* user) {
    int node = (int)(intptr_t)user;
    NodeTree* t = app->scene.sim_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    app_busy_run(app, N_("Bake da simulação"), t->nodes[node].image, TASK_CANCELLABLE, bake_job, user);
}

void app_simnodes_bake(App* app, int node) { app_defer(app, bake_deferred, (void*)(intptr_t)node); }

void app_simnodes_free_bake(App* app, int node) {
    const SimType* st;
    int i;
    if (!app_simnodes_instance(app, node, &st, &i) || !st->free_bake) return;
    st->free_bake(&app->scene, i);
    app_set_status(app, "%s", TR("Bake liberado"));
}

void app_simnodes_reset(App* app, int node) {
    const SimType* st;
    int i;
    if (!app_simnodes_instance(app, node, &st, &i) || !st->reset) return;
    st->reset(&app->scene, i);
    app_set_status(app, "%s", TR("Cache limpo: a simulação começa de novo"));
}

// --- Export ------------------------------------------------------------------------------------------------------------

// "//" is the .tlend's folder, the last run of '#' the frame (padded), as the Output tab's paths.
static void frame_path(App* app, const char* pattern, int frame, const char* ext, char* out, int cap) {
    char dir[TL_PATH_MAX], tmp[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    const char* p = pattern[0] ? pattern : "//simulation/frame_####";
    if (strncmp(p, "//", 2) == 0) snprintf(tmp, sizeof tmp, "%s/%s", dir, p + 2);
    else snprintf(tmp, sizeof tmp, "%s", p);
    char* last = NULL;
    for (char* q = tmp; *q; q++)
        if (*q == '#' && (q == tmp || q[-1] != '#')) last = q;
    if (last) {
        int n = 0;
        while (last[n] == '#') n++;
        char rest[TL_PATH_MAX];
        snprintf(rest, sizeof rest, "%s", last + n);
        *last = 0;
        snprintf(out, (size_t)cap, "%s%0*d%s", tmp, n, frame, rest);
    } else {
        snprintf(out, (size_t)cap, "%s_%04d", tmp, frame);
    }
    size_t len = strlen(out), el = strlen(ext);
    if (len < el || strcmp(out + len - el, ext) != 0) strncat(out, ext, (size_t)cap - len - 1);
}

static void export_job(App* app, void* user) {
    int node = (int)(intptr_t)user;
    Scene* s = &app->scene;
    NodeTree* t = s->sim_tree;
    if (!t || node >= t->node_count) return;
    const Node* n = &t->nodes[node];
    int sv = simnode_solver_of(t, node);
    int dom = simnode_domain_object(s, t, sv);
    if (dom < 0 || t->nodes[sv].type == SIM_NODE_TERRAIN) {
        app_set_status(app, "%s", TR("Ligue o Exportar a uma simulação de gás ou de líquido"));
        return;
    }
    bool gas = t->nodes[sv].type == SIM_NODE_GAS;
    const NodeDef* d = node_def(n->type);
    int format = 0;
    for (int i = 0; i < d->nin; i++)
        if (strcmp(d->in[i].name, "_format") == 0) format = (int)n->in[i][0];
    int f0 = s->frame_start, f1 = s->frame_end, saved = s->frame_current, done = 0;
    char path[TL_PATH_MAX], err[256] = "";
    for (int f = f0; f <= f1; f++) {
        if (task_cancel_requested(task_busy_id())) break;
        app_set_frame(app, f); // simulates the frames up to it (the cache keeps them)
        app_evaluate(app);
        frame_path(app, n->image, f, gas || format == 0 ? ".vdb" : ".ply", path, sizeof path);
        char folder[TL_PATH_MAX];
        io_dirname(path, folder, sizeof folder);
        io_make_dir(folder);
        bool ok;
        if (gas) {
            VolumeData* v = object_volume(s, &s->objects[dom]);
            ok = smoke_sim_export_vdb(s, dom, path, v ? v->smoke.bake_half : true, err, sizeof err);
        } else if (format == 0) {
            ok = liquid_export_vdb(s, dom, f, path, err, sizeof err);
        } else {
            ok = liquid_export_points_ply(s, dom, f, path, format == 2, err, sizeof err);
        }
        if (!ok) break;
        done++;
        task_set_progress(task_busy_id(), (float)(f - f0 + 1) / (float)(f1 - f0 + 1));
    }
    app_set_frame(app, saved);
    if (err[0]) app_set_status(app, "%s: %s", TR("Exportar"), TR(err));
    else app_set_status(app, TR("%d quadro(s) exportado(s): %s"), done, path);
}

static void export_deferred(App* app, void* user) {
    app_busy_run(app, N_("Exportar a simulação"), NULL, TASK_CANCELLABLE, export_job, user);
}

void app_simnodes_export(App* app, int node) { app_defer(app, export_deferred, (void*)(intptr_t)node); }

// --- Material ------------------------------------------------------------------------------------------------------------

void app_simnodes_new_material(App* app, int node) {
    Scene* s = &app->scene;
    NodeTree* t = s->sim_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    int sv = simnode_solver_of(t, node);
    if (sv < 0) {
        app_set_status(app, "%s", TR("Ligue o Material a uma simulação"));
        return;
    }
    int m = -1, type = t->nodes[sv].type;
    int dom = simnode_domain_object(s, t, sv);
    if (type == SIM_NODE_GAS) {
        VolumeData* v = dom >= 0 ? object_volume(s, &s->objects[dom]) : NULL;
        m = smoke_material_new(s, SMOKE_KIND_FIRE, v ? v->smoke.fire_color : 0);
    } else if (type == SIM_NODE_LIQUID) {
        m = scene_add_material_preset(s, MATPRESET_WATER);
    } else {
        m = scene_add_material_preset(s, MATPRESET_SAND);
    }
    if (m < 0) return;
    snprintf(t->nodes[node].image, sizeof t->nodes[node].image, "%s", s->materials[m].name);
    undo_push(app, N_("Novo material da simulação"));
}

void app_simnodes_edit_material(App* app, int node) {
    Scene* s = &app->scene;
    NodeTree* t = s->sim_tree;
    if (!t || node < 0 || node >= t->node_count) return;
    int dom = simnode_domain_object(s, t, simnode_solver_of(t, node));
    if (dom < 0) {
        app_set_status(app, "%s", TR("Ligue o Material a uma simulação de gás ou de líquido"));
        return;
    }
    scene_select_only(s, dom); // the Shader Editor shows the active object's material
    // a Shader Editor: the one of this workspace, else a floating window
    const Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_SHADER) return;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_SHADER) {
            app->floats[i].raise = true;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float r[4] = { 0, 0, vp->Size.x * 0.5f, vp->Size.y * 0.55f };
    r[0] = vp->Pos.x + (vp->Size.x - r[2]) * 0.5f;
    r[1] = vp->Pos.y + (vp->Size.y - r[3]) * 0.4f;
    app_float_open(app, ED_SHADER, NULL, r);
}

void app_simnodes_focus(App* app, NodeTree* t, int node) {
    Scene* s = &app->scene;
    if (!t || node < 0 || node >= t->node_count || app->mode != MODE_OBJECT) return;
    int o = simnode_object(s, &t->nodes[node]);
    if (o < 0) o = simnode_domain_object(s, t, simnode_solver_of(t, node)); // a modifier, an output: its domain
    if (o < 0) return;
    scene_select_only(s, o);
    g.active_object = o; // already in step: the next tick doesn't pick a node back
}
