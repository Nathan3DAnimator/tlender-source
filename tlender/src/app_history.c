// Construction history in the app (plan item MI29, history.h): what the app records while Construction History is on
// (new primitives, the Edit Mode operators of app_hs.c) and the redo after a node's setting changed. Each change is an
// undo step (the history is part of the undo state: app.c's UndoState).
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "history.h"
#include "i18n.h"

// The input of the operator about to run (a copy of the mesh and the faces of its region), and the input of the last
// recorded one (Adjust Last Operation redoes the last node from it).
static struct {
    bool pending;
    int mesh;
    Mesh input;
    uint8_t* region;
    bool last_ok;
    int last_mesh, last_count;
    Mesh last_input;
} g;

static int edit_mesh_slot(App* app, const Mesh* m) {
    Scene* s = &app->scene;
    if (app->mode != MODE_EDIT || app->edit_object < 0 || app->edit_object >= s->object_count) return -1;
    int mi = s->objects[app->edit_object].mesh;
    return mi >= 0 && mi < s->mesh_cap && &s->meshes[mi] == m ? mi : -1;
}

static void drop_pending(void) {
    if (g.pending) mesh_free(&g.input);
    free(g.region);
    g.region = NULL;
    g.pending = false;
}

static void drop_last(void) {
    if (g.last_ok) mesh_free(&g.last_input);
    g.last_ok = false;
}

void app_history_toggle(App* app, bool on) {
    app->construction_history = on;
    app_set_status(app, "%s", on ? TR("Histórico de construção: ligado (primitivas novas e operações do Modo Edição ficam editáveis)")
                                 : TR("Histórico de construção: desligado"));
}

void app_history_primitive_added(App* app, int type) {
    if (!app->construction_history) return;
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].mesh < 0) return;
    PrimParams p;
    prim_params_default((PrimitiveType)type, &p);
    history_start(s, s->objects[s->active].mesh, (PrimitiveType)type, &p);
}

void app_history_op_input(App* app, Mesh* m, const uint8_t* region) {
    drop_pending();
    Scene* s = &app->scene;
    if (!s->history) return;
    int mi = edit_mesh_slot(app, m);
    MeshHistory* h = mi >= 0 ? history_of(s, mi) : NULL;
    if (!h || h->broken) return;
    if (history_sync(s, h) == HSYNC_BROKEN) return; // vertices moved since: a tweak node first; else it stops here
    mesh_reset(&g.input);
    mesh_copy(&g.input, m);
    g.region = malloc(m->face_count + 1);
    if (!g.region) {
        mesh_free(&g.input);
        return;
    }
    memcpy(g.region, region, m->face_count);
    g.mesh = mi;
    g.pending = true;
}

void app_history_op_done(App* app, const void* call) {
    if (!g.pending) return;
    Scene* s = &app->scene;
    MeshHistory* h = history_of(s, g.mesh);
    bool same = g.mesh == (app->edit_object >= 0 ? s->objects[app->edit_object].mesh : -1);
    if (h && same && !history_add_op(s, h, call, &g.input, g.region, app->select_mode))
        app_set_status(app, "%s", TR("Esta operação não pôde entrar no histórico de construção: o histórico para aqui (Excluir histórico o tira)"));
    drop_last();
    if (h && !h->broken) { // kept for Adjust Last Operation
        g.last_input = g.input;
        g.last_ok = true;
        g.last_mesh = g.mesh;
        g.last_count = h->count;
        free(g.region);
        g.region = NULL;
        g.pending = false;
    } else {
        drop_pending();
    }
}

void app_history_op_redone(App* app, const void* call) {
    if (!g.last_ok) return;
    Scene* s = &app->scene;
    MeshHistory* h = history_of(s, g.last_mesh);
    if (!h || h->broken || h->count != g.last_count) return;
    if (!history_update_last(s, h, call, &g.last_input))
        app_set_status(app, "%s", TR("Esta operação não pôde entrar no histórico de construção: o histórico para aqui (Excluir histórico o tira)"));
}

MeshHistory* app_history_active(App* app) {
    Scene* s = &app->scene;
    if (!s->history || s->active < 0 || s->active >= s->object_count) return NULL;
    const Object* o = &s->objects[s->active];
    return o->type == OBJ_MESH ? history_of(s, o->mesh) : NULL;
}

static void redo_failed(App* app, const char* err) {
    if (strcmp(err, "broken") == 0)
        app_set_status(app, "%s", TR("O histórico não pode refazer esta malha: ela foi mudada por uma operação que não entra no histórico"));
    else if (strcmp(err, "deform") == 0)
        app_set_status(app, "%s", TR("A malha tem shape keys ou grupos de vértices: o histórico não a refaz (eles se perderiam)"));
    else
        app_set_status(app, TR("O histórico não cabe mais na malha a partir de %s (o número de vértices mudou)"), err);
}

bool app_history_redo(App* app, const char* undo_label, bool push) {
    MeshHistory* h = app_history_active(app);
    if (!h) return false;
    drop_last(); // the last node's input is not the one of before any more
    char err[96];
    if (!history_redo(&app->scene, h, err, sizeof err)) {
        redo_failed(app, err);
        return false;
    }
    app_evaluate(app);
    if (push) undo_push(app, undo_label);
    return true;
}

bool app_history_delete_node(App* app, int node) {
    MeshHistory* h = app_history_active(app);
    if (!h) return false;
    drop_last();
    char err[96], name[48];
    history_node_name(h, node, name, sizeof name);
    if (!history_delete_node(&app->scene, h, node, err, sizeof err)) {
        redo_failed(app, err);
        return false;
    }
    app_evaluate(app);
    undo_push(app, N_("Excluir nó do histórico"));
    app_set_status(app, TR("%s excluído; o resto do histórico refeito"), name);
    return true;
}
