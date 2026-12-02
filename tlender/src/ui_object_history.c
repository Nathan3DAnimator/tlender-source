// The Object menu's entries of the Maya mode's data items (F2-11 part B): the pivots apart from the origin (MI31).
#include <stdio.h>
#include <string.h>

#include "object_pivot.h"
#include "ui.h"

static int g_pivot_menu_drawn; // times the Pivot submenu's items were drawn (the in-app test reads it)

int ui_vp_pivot_menu_drawn(void) { return g_pivot_menu_drawn; }

void ui_vp_pivot_items(App* app, bool any) {
    g_pivot_menu_drawn++;
    if (ui_menu_item(ICON_NONE, TR("Centralizar pivô"), -1, false, any)) app_object_center_pivot(app);
    if (ui_menu_item(ICON_NONE, TR("Afetar só os pivôs"), -1, app->affect_pivots, true))
        app_object_affect_pivots(app, !app->affect_pivots);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Assar pivô"), -1, false, any)) app_object_bake_pivot(app);
    if (ui_menu_item(ICON_NONE, TR("Zerar pivô"), -1, false, any)) app_object_reset_pivot(app);
}

void ui_vp_pivot_submenu(App* app, bool any) {
    if (ui_begin_menu(ICON_NONE, TR("Pivô"), true)) {
        ui_vp_pivot_items(app, any);
        ui_end_menu();
    }
}

// --- Construction history (MI29, history.h): Object > Construction History and its window -----------------------------
#include "history.h"

static int g_history_window_drawn; // frames the window was drawn (the in-app test reads it)

int ui_history_window_drawn(void) { return g_history_window_drawn; }

void ui_vp_history_submenu(App* app) {
    if (ui_begin_menu(ICON_NONE, TR("Histórico de construção"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Gravar histórico de construção"), -1, app->construction_history, true))
            app_history_toggle(app, !app->construction_history);
        if (ui_menu_item(ICON_NONE, TR("Nós do histórico..."), -1, false, true)) app->show_history = true;
        ui_end_menu();
    }
}

// A setting changed: the mesh again from its history; refused (the value goes back) when the history can't redo it.
// The undo step is pushed when the widget is let go.
static bool redo_or_revert(App* app, bool changed, void* value, const void* before, size_t size) {
    if (changed && !app_history_redo(app, "", false)) memcpy(value, before, size);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Mudar histórico de construção"));
    return changed;
}

#define HIST_FLOAT(label, field, speed, lo, hi, fmt)                                                    \
    do {                                                                                                \
        float was_ = (field);                                                                           \
        bool ch_ = igDragFloat(label, &(field), speed, lo, hi, fmt, 0);                                 \
        redo_or_revert(app, ch_, &(field), &was_, sizeof was_);                                         \
    } while (0)
#define HIST_INT(label, field, lo, hi)                                                                  \
    do {                                                                                                \
        int was_ = (field);                                                                             \
        bool ch_ = igDragInt(label, &(field), 0.1f, lo, hi, "%d", 0);                                   \
        redo_or_revert(app, ch_, &(field), &was_, sizeof was_);                                         \
    } while (0)

static void generator_fields(App* app, MeshHistory* h) {
    PrimParams* p = &h->prim;
    switch (h->prim_type) {
    case PRIM_PLANE:
    case PRIM_CUBE: HIST_FLOAT(TR("Tamanho"), p->size, 0.01f, 0.0001f, 1e6f, "%.3f m"); break;
    case PRIM_UV_SPHERE:
        HIST_FLOAT(TR("Raio"), p->radius, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_INT(TR("Segmentos"), p->segments, 3, 512);
        HIST_INT(TR("Anéis"), p->rings, 2, 512);
        break;
    case PRIM_ICO_SPHERE:
        HIST_FLOAT(TR("Raio"), p->radius, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_INT(TR("Subdivisões"), p->subdivisions, 0, 6);
        break;
    case PRIM_CYLINDER:
    case PRIM_CONE:
        HIST_FLOAT(TR("Raio"), p->radius, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_FLOAT(TR("Altura"), p->depth, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_INT(TR("Segmentos"), p->segments, 3, 512);
        break;
    case PRIM_TORUS:
        HIST_FLOAT(TR("Raio maior"), p->radius, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_FLOAT(TR("Raio menor"), p->minor_radius, 0.01f, 0.0001f, 1e6f, "%.3f m");
        HIST_INT(TR("Segmentos"), p->segments, 3, 512);
        HIST_INT(TR("Anéis"), p->rings, 3, 512);
        break;
    default: break;
    }
}

static void node_fields(App* app, HistNode* n) {
    HsCall* c = &n->call;
    if (n->kind == HIST_TWEAK) {
        igTextDisabled(TR("%u vértice(s) movido(s)"), n->tcount);
        return;
    }
    switch (c->op) {
    case HSOP_BEVEL:
        HIST_FLOAT(TR("Largura"), c->p.bevel.offset, 0.001f, 0.0f, 1e6f, "%.4f m");
        HIST_INT(TR("Segmentos"), c->p.bevel.segments, 1, 1000);
        break;
    case HSOP_INSET:
        HIST_FLOAT(TR("Espessura"), c->p.inset.thickness, 0.001f, 0.0f, 1e6f, "%.4f m");
        HIST_FLOAT(TR("Profundidade"), c->p.inset.depth, 0.001f, -1e6f, 1e6f, "%.4f m");
        break;
    case HSOP_EXTRUDE_NORMALS:
    case HSOP_EXTRUDE_INDIV:
    case HSOP_SHRINK_FATTEN: HIST_FLOAT(TR("Distância"), c->p.shrink.value, 0.001f, -1e6f, 1e6f, "%.4f m"); break;
    case HSOP_SUBDIVIDE: HIST_INT(TR("Cortes"), c->p.subdiv.cuts, 1, 100); break;
    case HSOP_POKE: HIST_FLOAT(TR("Deslocamento"), c->p.poke.offset, 0.001f, -1e6f, 1e6f, "%.4f m"); break;
    case HSOP_RING_CONNECT: HIST_INT(TR("Cortes"), c->p.ring.cuts, 1, 100); break;
    case HSOP_LOOPCUT: HIST_INT(TR("Cortes"), c->p.loopcut.lp.cuts, 1, 100); break;
    default: igTextDisabled("%s", TR("(sem ajustes aqui; Ajustar última operação, F9, enquanto for a última)")); break;
    }
}

void ui_history_draw(App* app) {
    if (!app->show_history) return;
    g_history_window_drawn++;
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(380.0f * sc, 460.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Histórico de construção"), &open, ImGuiWindowFlags_NoCollapse)) {
        bool rec = app->construction_history;
        if (igCheckbox(TR("Gravar histórico de construção"), &rec)) app_history_toggle(app, rec);
        ui_tooltip(TR("Ligado: primitivas novas e operações do Modo Edição (Bevel, Inset, Extrudar ao longo das normais, Loop Cut...) viram nós editáveis, refeitos quando um parâmetro muda. Desligado: nada é gravado."), -1);
        igSeparator();
        MeshHistory* h = app_history_active(app);
        Scene* s = &app->scene;
        if (!h) {
            igTextWrapped("%s", TR("O objeto ativo não tem histórico de construção. Ligue a gravação e adicione uma primitiva."));
        } else {
            igText("%s", s->objects[s->active].name);
            if (h->broken)
                igTextWrapped("%s", TR("A malha foi mudada por uma operação que não entra no histórico: os nós ficam só para consulta. Excluir histórico os tira."));
            igBeginDisabled(h->broken);
            char name[48];
            history_node_name(h, -1, name, sizeof name);
            igPushID_Int(-1);
            if (igCollapsingHeader_TreeNodeFlags(name, ImGuiTreeNodeFlags_DefaultOpen)) generator_fields(app, h);
            igPopID();
            for (int k = 0; k < h->count; k++) {
                if (k >= h->count) break; // a node deleted this frame
                history_node_name(h, k, name, sizeof name);
                igPushID_Int(k);
                bool open_node = igCollapsingHeader_TreeNodeFlags(name, ImGuiTreeNodeFlags_DefaultOpen);
                if (open_node) {
                    node_fields(app, &h->nodes[k]);
                    if (ui_button(TR("Excluir nó"), ICON_NONE, 0.0f)) {
                        app_history_delete_node(app, k);
                        igPopID();
                        break;
                    }
                }
                igPopID();
            }
            igEndDisabled();
        }
    }
    igEnd();
    if (!open) app->show_history = false;
}
