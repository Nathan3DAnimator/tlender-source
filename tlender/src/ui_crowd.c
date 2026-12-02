// The crowd nodes' own widgets in the node editor (ui_crowd.h).
#include "ui_crowd.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "animgraph.h"
#include "app.h"
#include "app_crowd.h"
#include "collection.h"
#include "crowd.h"
#include "i18n.h"
#include "scene.h"
#include "ui.h"

int ui_crowdnode_rows(const Node* n) {
    switch (n->type) {
    case CROWD_NODE_ANIMGRAPH: return 2; // the graph, New / Edit
    case CROWD_NODE_SIM: return 4;       // the state, the numbers, Bake / Reset, the disk cache's folder
    case CROWD_NODE_OBSTACLES: return 1; // the collection
    case CROWD_NODE_MATVAR: return 1;    // the material
    case CROWD_NODE_NAVMESH: return 1;   // its grid
    case CROWD_NODE_FOOTIK: return 1;    // the legs found
    default: return crowdnode_name_kind(n->type) == CROWDN_OBJECT ? 1 : 0;
    }
}

// The objects a node can point at.
static bool object_fits(const Node* n, const Object* o) {
    switch (n->type) {
    case CROWD_NODE_AGENT: return o->type == OBJ_ARMATURE || (o->type == OBJ_MESH && o->parent < 0);
    case CROWD_NODE_GROUND: return o->type == OBJ_MESH;
    case CROWD_NODE_DISTRIBUTE: return o->type == OBJ_MESH || o->type == OBJ_CURVE;
    case CROWD_NODE_NAVREGION: return o->type == OBJ_MESH || o->type == OBJ_EMPTY;
    default: return true; // a target, a path, a repeller: any object
    }
}

static const char* object_hint(int type) {
    switch (type) {
    case CROWD_NODE_AGENT: return N_("O personagem (armature com as malhas e as actions) ou o objeto deste tipo");
    case CROWD_NODE_GROUND: return N_("A malha do terreno: os agentes ficam nela e seguem o relevo");
    case CROWD_NODE_DISTRIBUTE: return N_("A malha (superfície) ou a curva de onde os agentes nascem");
    case CROWD_NODE_MOVE: return N_("O alvo (qualquer objeto) ou o caminho (uma curva)");
    case CROWD_NODE_REPELLER: return N_("O objeto de onde os agentes desviam (a forma e o raio vêm do tamanho dele)");
    case CROWD_NODE_NAVGOAL: return N_("O alvo: um objeto (o seu ponto) ou uma malha (com Raio 0, a área dela vista de cima)");
    case CROWD_NODE_NAVREGION: return N_("A área: uma malha vista de cima (um plano no chão) ou a caixa de um empty");
    default: return N_("O objeto da cena");
    }
}

static void object_picker(App* app, Node* n, float w) {
    Scene* s = &app->scene;
    int cur = -1;
    for (int i = 0; n->image[0] && i < s->object_count && cur < 0; i++)
        if (strcmp(s->objects[i].name, n->image) == 0) cur = i;
    const char* preview = cur >= 0 ? s->objects[cur].name : n->image[0] ? n->image : TR("(escolha um objeto)");
    igSetNextItemWidth(w);
    if (igBeginCombo("##obj", preview, ImGuiComboFlags_HeightLarge)) {
        if (igSelectable_Bool(TR("(nenhum)"), cur < 0 && !n->image[0], 0, V2(0, 0))) {
            n->image[0] = 0;
            undo_push(app, N_("Objeto do node"));
        }
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (!object_fits(n, o)) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(o->name, i == cur, 0, V2(0, 0))) {
                snprintf(n->image, sizeof n->image, "%s", o->name);
                undo_push(app, N_("Objeto do node"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR(object_hint(n->type)));
}

static void collection_picker(App* app, Node* n, float w) {
    Scene* s = &app->scene;
    igSetNextItemWidth(w);
    if (igBeginCombo("##coll", n->image[0] ? n->image : TR("(todas as malhas visíveis)"), ImGuiComboFlags_HeightLarge)) {
        if (igSelectable_Bool(TR("(todas as malhas visíveis)"), !n->image[0], 0, V2(0, 0))) {
            n->image[0] = 0;
            undo_push(app, N_("Coleção do node"));
        }
        for (int i = 1; i < s->colls.count; i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->colls.items[i].name, strcmp(n->image, s->colls.items[i].name) == 0, 0, V2(0, 0))) {
                snprintf(n->image, sizeof n->image, "%s", s->colls.items[i].name);
                undo_push(app, N_("Coleção do node"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("As paredes: as malhas desta coleção, ou todas as visíveis menos o chão, os agentes e os repelentes"));
}

static void graph_widgets(App* app, NodeTree* t, int node, float x, float y, float w, float row) {
    Scene* s = &app->scene;
    Node* n = &t->nodes[node];
    igSetNextItemWidth(w);
    if (igBeginCombo("##graph", n->image[0] ? n->image : TR("(nenhum AnimGraph)"), ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < s->graph_cap; i++) {
            if (!s->graphs[i].used) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->graphs[i].name, strcmp(n->image, s->graphs[i].name) == 0, 0, V2(0, 0))) {
                snprintf(n->image, sizeof n->image, "%s", s->graphs[i].name);
                undo_push(app, N_("Anim graph de multidão"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("O AnimGraph que os agentes deste tipo tocam (parâmetros: speed, moving, turn, random)"));
    igSetCursorScreenPos(V2(x, y + row + 1));
    float bw = (w - 4.0f) * 0.5f;
    if (ui_button(TR("Novo"), ICON_ADD, bw)) app_crowd_graph_new(app, node);
    igSetItemTooltip("%s", TR("Um grafo de locomoção feito com as actions do personagem: parado, andando e correndo pela velocidade"));
    igSameLine(0, 4.0f);
    if (ui_button(TR("Editar"), ICON_EDITOR_ANIMGRAPH, bw)) app_crowd_graph_edit(app, node);
    igSetItemTooltip("%s", TR("Abre o grafo no editor AnimGraph (estados, transições, blend spaces)"));
}

static void material_picker(App* app, Node* n, float w) {
    Scene* s = &app->scene;
    igSetNextItemWidth(w);
    if (igBeginCombo("##mat", n->image[0] ? n->image : TR("(os outros materiais)"), ImGuiComboFlags_HeightLarge)) {
        if (igSelectable_Bool(TR("(os outros materiais)"), !n->image[0], 0, V2(0, 0))) {
            n->image[0] = 0;
            undo_push(app, N_("Material do node"));
        }
        for (int i = 0; i < s->material_count; i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->materials[i].name, strcmp(n->image, s->materials[i].name) == 0, 0, V2(0, 0))) {
                snprintf(n->image, sizeof n->image, "%s", s->materials[i].name);
                undo_push(app, N_("Material do node"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("O material cujas cores variam por agente (pele, roupa, cabelo); sem material: todos os que não têm uma variação própria"));
}

static void navmesh_widgets(App* app, NodeTree* t, int node) {
    Scene* s = &app->scene;
    // the navmesh of the first crowd this node feeds
    int sim = -1;
    for (int k = 0; k < t->link_count && sim < 0; k++)
        if (t->links[k].from == node && t->links[k].to >= 0 && t->nodes[t->links[k].to].type == CROWD_NODE_SIM) sim = t->links[k].to;
    CrowdNavStats st;
    memset(&st, 0, sizeof st);
    int i = sim >= 0 ? app_crowd_index(app, sim) : -1;
    if (i >= 0) crowd_nav_stats(s, i, &st);
    if (!st.built) igTextDisabled("%s", TR("(ligue à Simulação de multidão)"));
    else igTextDisabled(TR("%d × %d células de %.2f m · %d alvos · %.0f ms"), st.nx, st.ny, st.cell, st.goals, st.build_ms);
    if (st.built)
        igSetItemTooltip(TR("%d células andáveis, %d bloqueadas (paredes, inclinação, repelentes, regiões proibidas)"), st.walkable, st.blocked);
}

static void footik_widgets(App* app, NodeTree* t, int node) {
    Scene* s = &app->scene;
    int types = 0, legs = 0;
    for (int k = 0; k < t->link_count; k++) {
        if (t->links[k].from != node || t->links[k].to < 0 || t->nodes[t->links[k].to].type != CROWD_NODE_SIM) continue;
        int i = app_crowd_index(app, t->links[k].to);
        CrowdStats cs;
        crowd_stats(s, i, &cs);
        for (int ty = 0; ty < cs.types; ty++) {
            const CrowdTypeCache* c = crowd_type_cache_peek(s, i, ty);
            types++;
            legs += c && c->legs;
        }
    }
    if (types) igTextDisabled(TR("Pernas achadas em %d de %d tipos"), legs, types);
    else igTextDisabled("%s", TR("(ligue à Simulação de multidão)"));
    igSetItemTooltip("%s", TR("As pernas são as cadeias de três ossos (coxa, canela, pé) que terminam mais baixo de cada lado"));
}

static void sim_widgets(App* app, int node, float x, float y, float w, float row) {
    Scene* s = &app->scene;
    Node* n = &s->crowd_tree->nodes[node];
    int i = app_crowd_index(app, node);
    CrowdStats st;
    memset(&st, 0, sizeof st);
    if (i >= 0) crowd_stats(s, i, &st);
    if (st.warning[0]) igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", TR(st.warning));
    else igTextDisabled(TR("%d agentes · %d tipos"), st.agents, st.types);
    if (st.warning[0]) igSetItemTooltip("%s", TR(st.warning));
    igSetCursorScreenPos(V2(x, y + row + 1));
    bool disk = i >= 0 && crowd_from_disk(s, i);
    if (disk) igTextDisabled("%s", TR("Lida do cache em disco"));
    else igTextDisabled(TR("%d quadros · %.0f MB · %.1f ms"), st.frames_cached, (double)st.memory / 1048576.0, st.ms_step);
    igSetItemTooltip(TR("Quadros no cache, memória (cache + poses dos tipos), o último passo; poses dos tipos feitas em %.0f ms"),
                     st.ms_poses);
    igSetCursorScreenPos(V2(x, y + row * 2 + 1));
    float bw = (w - 4.0f) * 0.5f;
    if (st.baked) {
        if (ui_button(TR("Liberar"), ICON_NONE, bw)) app_crowd_free_bake(app, node);
        igSetItemTooltip("%s", TR("Libera o bake: a multidão volta a ser simulada (o cache em disco é apagado)"));
    } else {
        if (ui_button(TR("Bake"), ICON_NONE, bw)) app_crowd_bake(app, node);
        igSetItemTooltip("%s", TR("Simula e guarda todos os quadros do intervalo (com Bake em disco: em arquivos, lidos ao abrir sem simular)"));
    }
    igSameLine(0, 4.0f);
    if (ui_button(TR("Limpar"), ICON_NONE, bw)) app_crowd_reset(app, node);
    igSetItemTooltip("%s", TR("Esquece o cache: a multidão começa de novo"));
    // the disk cache's folder
    igSetCursorScreenPos(V2(x, y + row * 3 + 1));
    float pb = igGetFrameHeight();
    igSetNextItemWidth(w - pb - 4.0f);
    if (igInputTextWithHint("##cache", "//crowd_cache", n->image, sizeof n->image, 0, NULL, NULL) && igIsItemDeactivatedAfterEdit())
        undo_push(app, N_("Pasta do cache"));
    char path[1024] = "";
    if (i >= 0) crowd_cache_path(s, i, path, sizeof path);
    igSetItemTooltip(TR("A pasta do bake em disco (\"//\": a pasta do .tlend); esta multidão em %s"), path);
    igSameLine(0, 4.0f);
    if (ui_button("...", ICON_NONE, pb)) app_crowd_pick_cache(app, node);
    igSetItemTooltip("%s", TR("Escolher a pasta"));
}

void ui_crowdnode_widgets(App* app, NodeTree* t, int node, float x, float y, float w, float row) {
    Node* n = &t->nodes[node];
    igPushID_Str("crowdw");
    igSetCursorScreenPos(V2(x, y + 1));
    if (n->type == CROWD_NODE_ANIMGRAPH) graph_widgets(app, t, node, x, y, w, row);
    else if (n->type == CROWD_NODE_SIM) sim_widgets(app, node, x, y, w, row);
    else if (n->type == CROWD_NODE_OBSTACLES) collection_picker(app, n, w);
    else if (n->type == CROWD_NODE_MATVAR) material_picker(app, n, w);
    else if (n->type == CROWD_NODE_NAVMESH) navmesh_widgets(app, t, node);
    else if (n->type == CROWD_NODE_FOOTIK) footik_widgets(app, t, node);
    else if (crowdnode_name_kind(n->type) == CROWDN_OBJECT) object_picker(app, n, w);
    igPopID();
}

void ui_crowdnodes_empty_hint(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    const char* l1 = TR("Uma multidão feita de nodes: tipos de agente, distribuição, chão e comportamentos -> simulação");
    const char* l2 = TR("Comece pela demonstração ou por um template, ou adicione nodes com Shift+A");
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    ImVec2_c s1 = igCalcTextSize(l1, NULL, false, -1), s2 = igCalcTextSize(l2, NULL, false, -1);
    ImDrawList_AddText_Vec2(dl, V2(cx - s1.x * 0.5f, cy - s1.y * 3.2f), g_theme.text, l1, NULL);
    ImDrawList_AddText_Vec2(dl, V2(cx - s2.x * 0.5f, cy - s2.y * 2.0f), g_theme.text_dim, l2, NULL);
    int n = crowd_template_count();
    float bw = 150.0f * app->ui_scale, gap = 8.0f * app->ui_scale;
    float bx = cx - (bw * (float)n + gap * (float)(n - 1)) * 0.5f;
    for (int i = 0; i < n; i++) {
        const CrowdTemplate* tp = crowd_template_at(i);
        igSetCursorScreenPos(V2(bx + (bw + gap) * (float)i, cy));
        igPushID_Int(71000 + i);
        if (ui_button(TR(tp->name), i == 0 ? ICON_ARMATURE : ICON_ADD, bw)) app_crowd_template(app, i);
        igSetItemTooltip("%s", TR(tp->hint));
        igPopID();
    }
}

void ui_crowdnodes_focus(App* app, NodeTree* t, int node) { app_crowd_focus(app, t, node); }

void ui_crowdnodes_template_menu(App* app) {
    for (int i = 0; i < crowd_template_count(); i++) {
        const CrowdTemplate* tp = crowd_template_at(i);
        igPushID_Int(i);
        if (igMenuItem_Bool(TR(tp->name), NULL, false, true)) app_crowd_template(app, i);
        igSetItemTooltip("%s", TR(tp->hint));
        igPopID();
    }
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Limpar a árvore"), -1, false, app->scene.crowd_tree && app->scene.crowd_tree->node_count > 0))
        app_crowd_clear(app);
    igSetItemTooltip("%s", TR("Remove todos os nodes (os objetos da cena ficam)"));
}

void ui_crowdnodes_header_tools(App* app, NodeTree* t) {
    float s = app->ui_scale;
    (void)t;
    if (ui_button(TR("Bake de tudo"), ICON_NONE, 0)) app_crowd_bake_all(app);
    igSetItemTooltip("%s", TR("Simula e guarda todos os quadros de todas as multidões"));
    igSameLine(0, 6 * s);
    if (ui_button(TR("Exportar"), ICON_NONE, 0)) igOpenPopup_Str("crowd_export", 0);
    igSetItemTooltip("%s", TR("As multidões em Alembic ou USD: as malhas dos agentes posadas e os agentes como pontos (PointInstancer no USD)"));
    if (igBeginPopup("crowd_export", 0)) {
        if (igMenuItem_Bool(TR("Alembic (.abc)..."), NULL, false, true)) app_crowd_export(app, true);
        if (igMenuItem_Bool(TR("USD (.usd, .usda, .usdc)..."), NULL, false, true)) app_crowd_export(app, false);
        igEndPopup();
    }
    igSameLine(0, 12 * s);
    igAlignTextToFramePadding();
    int n = crowd_count(&app->scene), agents = 0;
    char warning[160] = "";
    for (int i = 0; i < n; i++) {
        CrowdStats st;
        crowd_stats(&app->scene, i, &st);
        agents += st.agents;
        if (!warning[0] && st.warning[0]) snprintf(warning, sizeof warning, "%s", st.warning);
    }
    if (warning[0]) igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", TR(warning));
    else igTextDisabled(TR("%d multidões · %d agentes"), n, agents);
}
