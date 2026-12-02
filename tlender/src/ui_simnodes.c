// The simulation nodes' own widgets in the node editor (ui_simnodes.h).
#include "ui_simnodes.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_sim.h"
#include "app_simnodes.h"
#include "i18n.h"
#include "scene.h"
#include "simnodes.h"
#include "ui.h"

static bool is_domain_solver(int type) { return type == SIM_NODE_GAS || type == SIM_NODE_LIQUID || type == SIM_NODE_TERRAIN; }

int ui_simnode_rows(const Node* n) {
    int rows = 0;
    switch (simnode_name_kind(n->type)) {
    case SIMN_OWNED_OBJECT:
    case SIMN_OBJECT: rows = 1; break;
    case SIMN_MATERIAL: rows = 2; break;
    case SIMN_PATH: rows = 2; break;
    default: break;
    }
    if (is_domain_solver(n->type)) rows += 2; // the status and Bake / Free / Reset
    return rows;
}

// The objects a shape can be (meshes and curves; Particles: meshes, which carry the particle systems).
static bool object_fits(const Node* n, const Object* o) {
    if (n->type == SIM_NODE_SHAPE_PARTICLES) return o->type == OBJ_MESH;
    return o->type == OBJ_MESH || o->type == OBJ_CURVE;
}

static void object_picker(App* app, Node* n, float w) {
    Scene* s = &app->scene;
    int cur = simnode_object(s, n);
    const char* preview = cur >= 0 ? s->objects[cur].name : n->image[0] ? n->image : TR("(escolha um objeto)");
    igSetNextItemWidth(w);
    if (igBeginCombo("##obj", preview, ImGuiComboFlags_HeightLarge)) {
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
    igSetItemTooltip("%s", TR("O objeto da cena que esta forma usa"));
}

static void owned_label(App* app, NodeTree* t, int node, float w) {
    Scene* s = &app->scene;
    Node* n = &t->nodes[node];
    int o = simnode_object(s, n);
    if (o >= 0) {
        char lab[160];
        snprintf(lab, sizeof lab, "%s##own", s->objects[o].name);
        if (ui_button(lab, n->type == SIM_NODE_GAS ? ICON_VOLUME : n->type >= SIM_NODE_FORCE_NOISE && n->type <= SIM_NODE_FORCE_DRAG ? ICON_FORCE_FIELD : ICON_OBJECT, w))
            app_simnodes_focus(app, t, node);
        igSetItemTooltip("%s", TR("O objeto que este node mantém: clique para selecioná-lo (mova e escale na vista 3D)"));
    } else if (n->image[0]) { // deleted by hand: made again on request
        if (ui_button(TR("Objeto apagado: recriar"), ICON_LOOP, w)) {
            n->image[0] = 0;
            undo_push(app, N_("Recriar o objeto do node"));
        }
    } else {
        igTextDisabled("%s", TR("(o objeto vem na próxima atualização)"));
    }
}

static void material_widgets(App* app, NodeTree* t, int node, float w, float x, float y, float row) {
    Scene* s = &app->scene;
    Node* n = &t->nodes[node];
    igSetNextItemWidth(w);
    if (igBeginCombo("##mat", n->image[0] ? n->image : TR("(o do domínio)"), ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < s->material_count; i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->materials[i].name, strcmp(n->image, s->materials[i].name) == 0, 0, V2(0, 0))) {
                snprintf(n->image, sizeof n->image, "%s", s->materials[i].name);
                undo_push(app, N_("Material da simulação"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("O material do domínio (o gás ou a superfície do líquido)"));
    igSetCursorScreenPos(V2(x, y + row + 1));
    float bw = (w - 4.0f) * 0.5f;
    if (ui_button(TR("Novo"), ICON_ADD, bw)) app_simnodes_new_material(app, node);
    igSetItemTooltip("%s", TR("Um material novo pronto para a simulação (fogo, água ou terra)"));
    igSameLine(0, 4.0f);
    if (ui_button(TR("Editar"), ICON_EDITOR_NODE, bw)) app_simnodes_edit_material(app, node);
    igSetItemTooltip("%s", TR("Abre o Editor de shader no material do domínio"));
}

static void solver_status(App* app, int node, float w, float x, float y, float row) {
    SimStats st;
    if (app_simnodes_stats(app, node, &st)) {
        // short line (the node is narrow); the solver details in the tooltip
        char line[128];
        snprintf(line, sizeof line, "%d %s · %.0f MB%s", st.frames_cached, TR("quadros"),
                 (double)st.memory / 1048576.0, st.gpu ? " · GPU" : "");
        igTextDisabled("%s", line);
        igSetItemTooltip("%s\n%s", st.info, line);
    } else {
        igTextDisabled("%s", TR("Toque a linha do tempo para simular"));
    }
    igSetCursorScreenPos(V2(x, y + row + 1));
    float bw = (w - 8.0f) / 3.0f;
    if (st.baked) {
        if (ui_button(TR("Liberar"), ICON_NONE, bw)) app_simnodes_free_bake(app, node);
        igSetItemTooltip("%s", TR("Libera o bake: a simulação volta a ser calculada"));
    } else {
        if (ui_button(TR("Bake"), ICON_NONE, bw)) app_simnodes_bake(app, node);
        igSetItemTooltip("%s", TR("Calcula e guarda todos os quadros do intervalo"));
    }
    igSameLine(0, 4.0f);
    if (ui_button(TR("Limpar"), ICON_NONE, bw)) app_simnodes_reset(app, node);
    igSetItemTooltip("%s", TR("Esquece o cache: a simulação começa de novo"));
    igSameLine(0, 4.0f);
    if (ui_button(TR("Física"), ICON_PHYSICS, bw)) app_simnodes_focus(app, app->scene.sim_tree, node);
    igSetItemTooltip("%s", TR("Seleciona o domínio: a aba Física das Propriedades mostra todos os ajustes"));
}

static void export_widgets(App* app, int node, Node* n, float w, float x, float y, float row) {
    igSetNextItemWidth(w);
    igInputTextWithHint("##path", "//simulation/frame_####", n->image, sizeof n->image, 0, NULL, NULL);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Caminho da exportação"));
    igSetItemTooltip("%s", TR("// = a pasta do arquivo .tlend; cada # é um dígito do número do quadro"));
    igSetCursorScreenPos(V2(x, y + row + 1));
    if (ui_button(TR("Exportar os quadros"), ICON_EXPORT, w)) app_simnodes_export(app, node);
    igSetItemTooltip("%s", TR("Grava cada quadro do intervalo da cena (simulando o que faltar)"));
}

void ui_simnode_widgets(App* app, NodeTree* t, int node, float x, float y, float w, float row) {
    Node* n = &t->nodes[node];
    igPushID_Str("simw");
    igSetCursorScreenPos(V2(x, y + 1));
    switch (simnode_name_kind(n->type)) {
    case SIMN_OBJECT:
        object_picker(app, n, w);
        y += row;
        break;
    case SIMN_OWNED_OBJECT:
        owned_label(app, t, node, w);
        y += row;
        break;
    case SIMN_MATERIAL:
        material_widgets(app, t, node, w, x, y, row);
        y += row * 2;
        break;
    case SIMN_PATH:
        export_widgets(app, node, n, w, x, y, row);
        y += row * 2;
        break;
    default: break;
    }
    if (is_domain_solver(n->type)) {
        igSetCursorScreenPos(V2(x, y + 1));
        solver_status(app, node, w, x, y, row);
    }
    igPopID();
}

void ui_simnodes_empty_hint(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    const char* l1 = TR("Uma simulação feita de nodes: formas -> emissores -> simulação -> material");
    const char* l2 = TR("Comece por um template ou adicione nodes com Shift+A");
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    ImVec2_c s1 = igCalcTextSize(l1, NULL, false, -1), s2 = igCalcTextSize(l2, NULL, false, -1);
    ImDrawList_AddText_Vec2(dl, V2(cx - s1.x * 0.5f, cy - s1.y * 3.2f), g_theme.text, l1, NULL);
    ImDrawList_AddText_Vec2(dl, V2(cx - s2.x * 0.5f, cy - s2.y * 2.0f), g_theme.text_dim, l2, NULL);
    // the quick starts: one per solver (the "from scratch" templates)
    static const char* const names[4] = { N_("Fogo"), N_("Líquido"), N_("Terreno"), N_("Partículas") };
    static const IconId icons[4] = { ICON_SIM_FIRE, ICON_LIQUID, ICON_TERRAIN, ICON_PARTICLES };
    float bw = 120.0f * app->ui_scale, gap = 8.0f * app->ui_scale;
    float bx = cx - (bw * 4 + gap * 3) * 0.5f;
    for (int i = 0; i < 4; i++) {
        igSetCursorScreenPos(V2(bx + (bw + gap) * (float)i, cy));
        igPushID_Int(70000 + i);
        if (ui_button(TR(names[i]), icons[i], bw)) app_simnodes_template(app, i);
        igPopID();
    }
}

void ui_simnodes_focus(App* app, NodeTree* t, int node) { app_simnodes_focus(app, t, node); }

void ui_simnodes_template_menu(App* app) {
    if (ui_menu_item(ICON_IMPORT, TR("Importar simulações da cena"), -1, false, true)) app_simnodes_adopt(app);
    igSetItemTooltip("%s", TR("Nodes para as simulações que a cena já tem (domínios, emissores, colisores, campos)"));
    igSeparator();
    const char* cat = NULL;
    bool open = false;
    for (int i = 0; i < simtemplate_count(); i++) {
        const SimTemplate* tp = simtemplate_at(i);
        if (!cat || strcmp(cat, tp->category) != 0) { // a submenu per category (the templates come grouped)
            if (open) igEndMenu();
            cat = tp->category;
            open = igBeginMenu(TR(cat), true);
        }
        if (!open) continue;
        igPushID_Int(i);
        if (igMenuItem_Bool(TR(tp->name), NULL, false, true)) app_simnodes_template(app, i);
        if (tp->hint) igSetItemTooltip("%s", TR(tp->hint));
        igPopID();
    }
    if (open) igEndMenu();
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Limpar a árvore"), -1, false, app->scene.sim_tree && app->scene.sim_tree->node_count > 0))
        app_simnodes_clear(app);
    igSetItemTooltip("%s", TR("Remove todos os nodes (os objetos que eles criaram também)"));
}

void ui_simnodes_header_tools(App* app, NodeTree* t) {
    float s = app->ui_scale;
    if (ui_button(TR("Importar da cena"), ICON_IMPORT, 0)) app_simnodes_adopt(app);
    igSetItemTooltip("%s", TR("Nodes para as simulações que a cena já tem"));
    igSameLine(0, 10 * s);
    if (ui_button(TR("Bake de tudo"), ICON_NONE, 0)) app_sim_bake_all(app);
    igSetItemTooltip("%s", TR("Calcula e guarda todas as simulações da cena"));
    igSameLine(0, 12 * s);
    igAlignTextToFramePadding();
    const char* w = app_simnodes_warning(app);
    if (w[0]) {
        igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", w);
    } else {
        int n = t ? t->node_count : 0;
        igTextDisabled(TR("%d nodes · %d objetos · %s"), n, app_simnodes_object_count(app),
                       app_sim_busy() ? TR("simulando...") : TR("em dia"));
    }
}
