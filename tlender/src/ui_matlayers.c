// The Material tab's layers and parameters (ui_matlib.h): the Surface as a stack of layers with masks
// (material_layers.h) and the material's parameters and instances (material_instance.h).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "material_instance.h"
#include "material_layers.h"
#include "ui.h"
#include "ui_matlib.h"
#include "ui_node_tips.h"

void ui_node_settings(App* app, NodeTree* t, int n); // ui.c

static bool is_surface_shader(int type) {
    if (!node_type_in_material(type)) return false;
    const NodeDef* d = node_def(type);
    return d && d->category == NODECAT_SHADER && type != NODE_PRINCIPLED_VOLUME && type != NODE_VOLUME_ABSORPTION &&
           type != NODE_VOLUME_SCATTER && type != NODE_MIX_SHADER && type != NODE_ADD_SHADER;
}

// The shader feeding (to, sock) replaced by a new node of `type` (the old one goes when nothing else uses it)
static void replace_shader(App* app, NodeTree* t, int to, int sock, int old, int type) {
    const NodeDef* d = node_def(type);
    float x = old >= 0 ? t->nodes[old].x : t->nodes[to].x - d->width - 60.0f, y = old >= 0 ? t->nodes[old].y : t->nodes[to].y + 120.0f;
    int nn = nodetree_add_node(t, type, x, y);
    if (nn < 0) return;
    if (old >= 0) {
        int uses = 0;
        for (int i = 0; i < t->link_count; i++) uses += t->links[i].from == old;
        if (uses <= 1) {
            nodetree_remove_node(t, old);
            if (nn > old) nn--;
            if (to > old) to--;
        }
    }
    nodetree_link(t, nn, 0, to, sock);
    undo_push(app, N_("Trocar shader"));
}

static void shader_combo(App* app, NodeTree* t, int to, int sock, int cur) {
    const NodeDef* cd = cur >= 0 ? node_def(t->nodes[cur].type) : NULL;
    ui_prop_label(TR("Shader"));
    if (!igBeginCombo("##lshader", cd ? TR(cd->label) : TR("Nenhum"), 0)) return;
    const NodeDef* defs[NODE_TYPE_COUNT];
    int count = node_def_list(defs, NODE_TYPE_COUNT);
    for (int i = 0; i < count; i++) {
        if (!is_surface_shader(defs[i]->type)) continue;
        if (igSelectable_Bool(TR(defs[i]->label), cd == defs[i], 0, V2(0, 0)) && cd != defs[i]) {
            replace_shader(app, t, to, sock, cur, defs[i]->type);
            break;
        }
        igSetItemTooltip("%s", node_tip_text(defs[i]->type, NODE_TIP_SUMMARY, 0) ? node_tip_text(defs[i]->type, NODE_TIP_SUMMARY, 0) : "");
    }
    igEndCombo();
}

// The mask of layer i: its kind, opacity, shape and the source's own setting
static void mask_rows(App* app, NodeTree* t, int i, const MatLayer* l) {
    ui_prop_label(TR("Máscara"));
    if (igBeginCombo("##lmask", TR(matlayer_mask_name(l->mask)), 0)) {
        for (int k = 0; k < MATMASK_CUSTOM; k++) {
            if (igSelectable_Bool(TR(matlayer_mask_name(k)), l->mask == k, 0, V2(0, 0)) && l->mask != k) {
                if (matlayer_set_mask(t, i, k)) undo_push(app, N_("Máscara da camada"));
                else app_set_status(app, "%s", TR("Não coube: a árvore do material está cheia"));
            }
            igSetItemTooltip("%s", TR(matlayer_mask_tip(k)));
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR(matlayer_mask_tip(l->mask)));
    float op = l->opacity;
    ui_prop_label(TR("Opacidade"));
    ui_next_limits(UI_HARD_RANGE);
    if (ui_slider_float("##lop", &op, 0.0f, 1.0f, "%.2f")) matlayer_set_opacity(t, i, op);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Opacidade da camada"));
    float thr, soft;
    bool inv;
    if (matlayer_mask_shape(t, i, &thr, &soft, &inv)) {
        bool ch = false;
        ui_prop_label(TR("Limiar"));
        ui_next_limits(UI_HARD_RANGE);
        ch |= ui_slider_float("##lthr", &thr, 0.0f, 1.0f, "%.2f");
        igSetItemTooltip("%s", TR("Onde a máscara passa de preto para branco"));
        bool done = igIsItemDeactivatedAfterEdit();
        ui_prop_label(TR("Suavidade"));
        ui_next_limits(UI_HARD_RANGE);
        ch |= ui_slider_float("##lsoft", &soft, 0.0f, 1.0f, "%.2f");
        igSetItemTooltip("%s", TR("0: borda dura; 1: passagem suave"));
        done |= igIsItemDeactivatedAfterEdit();
        ui_prop_label("");
        if (igCheckbox(TR("Inverter"), &inv)) ch = done = true;
        if (ch) matlayer_set_mask_shape(t, i, thr, soft, inv);
        if (done) undo_push(app, N_("Forma da máscara"));
    }
    int sc = matlayer_mask_scale_input(t, l);
    if (sc >= 0) {
        ui_prop_label(TR("Escala"));
        float v = t->nodes[l->mask_src].in[sc][0];
        if (igDragFloat("##lscale", &v, 0.05f, 0.0f, 1000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) t->nodes[l->mask_src].in[sc][0] = v;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Escala da máscara"));
    }
    if (l->mask == MATMASK_IMAGE && l->mask_src >= 0) {
        ui_prop_label(TR("Imagem"));
        node_image_widget(app, &t->nodes[l->mask_src], -1.0f);
    }
    if (l->mask == MATMASK_VERTEX && l->mask_src >= 0) {
        ui_prop_label(TR("Nome"));
        node_attr_name_widget(app, &t->nodes[l->mask_src], -1.0f);
    }
    if (l->mask == MATMASK_CUSTOM) igTextDisabled("%s", TR("Máscara feita por nodes: edite no Editor de shader."));
}

static void add_layer_menu(App* app, NodeTree* t) {
    if (ui_menu_item(ICON_MATERIAL, TR("Da biblioteca..."), -1, false, true)) ui_matlib_open(app, MATLIB_LAYER);
    igSetItemTooltip("%s", TR("Um material pronto (ferrugem, sujeira, verniz, neve...) como camada por cima"));
    igSeparator();
    const NodeDef* defs[NODE_TYPE_COUNT];
    int count = node_def_list(defs, NODE_TYPE_COUNT);
    for (int i = 0; i < count; i++) {
        if (!is_surface_shader(defs[i]->type)) continue;
        if (ui_menu_item(ICON_NONE, TR(defs[i]->label), -1, false, true)) {
            if (matlayer_add(t, defs[i]->type) >= 0) undo_push(app, N_("Adicionar camada"));
            else app_set_status(app, "%s", TR("Não coube: a árvore do material está cheia"));
        }
    }
}

static int s_layers_drawn, s_layers_frame, s_params_drawn, s_params_frame;
int ui_matlayers_drawn(void) { return s_layers_frame >= igGetFrameCount() - 2 ? s_layers_drawn : 0; }
int ui_matparams_drawn(void) { return s_params_frame >= igGetFrameCount() - 2 ? s_params_drawn : 0; }

void ui_matlayers_panel(App* app, NodeTree* t, int out) {
    (void)out;
    float sc = app->ui_scale;
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    s_layers_drawn = n;
    s_layers_frame = igGetFrameCount();
    if (ui_button(TR("Camada"), ICON_ADD, igGetContentRegionAvail().x * 0.5f - 2 * sc)) igOpenPopup_Str("##addlayer", 0);
    igSetItemTooltip("%s", TR("Uma camada nova por cima: um shader com máscara e opacidade (vira nodes Misturar shader)"));
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Da biblioteca"), ICON_MATERIAL, -1)) ui_matlib_open(app, MATLIB_LAYER);
    igSetItemTooltip("%s", TR("Um material pronto da biblioteca como camada por cima"));
    if (igBeginPopup("##addlayer", 0)) {
        add_layer_menu(app, t);
        igEndPopup();
    }
    if (n == 0) {
        igTextDisabled("%s", TR("Superfície vazia: adicione uma camada."));
        return;
    }
    for (int i = n - 1; i >= 0; i--) { // the top first, as in Substance and Photoshop
        const MatLayer* l = &ls[i];
        igPushID_Int(700 + i);
        bool msgid;
        const char* nm = matlayer_name(t, l, &msgid);
        char header[160];
        snprintf(header, sizeof header, "%s%s%s###layer", i == 0 ? TR("Base: ") : "", nm ? (msgid ? TR(nm) : nm) : TR("(vazia)"),
                 i > 0 && l->mask != MATMASK_NONE ? "  ·  " : "");
        if (i > 0 && l->mask != MATMASK_NONE) {
            size_t len = strlen(header) - 9; // before "###layer"
            snprintf(header + len, sizeof header - len, "%s###layer", TR(matlayer_mask_name(l->mask)));
        }
        float bw = igGetFrameHeight(), right = igGetCursorPosX() + igGetContentRegionAvail().x;
        bool open = igCollapsingHeader_TreeNodeFlags(header, ImGuiTreeNodeFlags_AllowOverlap | (n <= 2 ? ImGuiTreeNodeFlags_DefaultOpen : 0));
        // up / down / remove on the header's right
        igSameLine(right - bw * 3.0f - 8 * sc, 0);
        igBeginDisabled(i == n - 1);
        if (ui_icon_button("##up", ICON_TRIA_UP, false, TR("Subir a camada")) && matlayer_move(t, i, 1)) undo_push(app, N_("Mover camada"));
        igEndDisabled();
        igSameLine(0, 2 * sc);
        igBeginDisabled(i == 0);
        if (ui_icon_button("##down", ICON_TRIA_DOWN, false, TR("Descer a camada")) && matlayer_move(t, i, -1)) undo_push(app, N_("Mover camada"));
        igEndDisabled();
        igSameLine(0, 2 * sc);
        igBeginDisabled(n < 2);
        if (ui_icon_button("##rm", ICON_CLOSE, false, TR("Remover a camada"))) {
            if (matlayer_remove(t, i)) undo_push(app, N_("Remover camada"));
            igEndDisabled();
            igPopID();
            return; // the indices changed
        }
        igEndDisabled();
        if (open) {
            igIndent(8 * sc);
            if (i > 0) { // the layer's name is its Mix Shader's label
                char label[NODE_LABEL_LEN];
                snprintf(label, sizeof label, "%s", t->nodes[l->mix].label);
                if (ui_prop_text(TR("Nome"), label, sizeof label)) {
                    snprintf(t->nodes[l->mix].label, sizeof t->nodes[l->mix].label, "%s", label);
                    undo_push(app, N_("Renomear camada"));
                }
            }
            int to = i > 0 ? l->mix : -1, sock = i > 0 ? 2 : 0;
            if (i == 0) { // the base feeds the first layer's Mix Shader (its first shader) or the output
                if (n > 1) to = ls[1].mix, sock = 1;
                else to = nodetree_output_node(t), sock = 0;
            }
            if (to >= 0) shader_combo(app, t, to, sock, l->shader);
            if (i > 0) mask_rows(app, t, i, l);
            MatLayer now[MATLAYER_MAX]; // the combo or the mask may have changed the tree
            int n2 = matlayer_list(t, now, MATLAYER_MAX);
            if (n2 == n && now[i].shader >= 0) {
                igSeparatorText(TR("Shader"));
                ui_node_settings(app, t, now[i].shader);
            }
            igUnindent(8 * sc);
            if (n2 != n) {
                igPopID();
                return;
            }
        }
        igPopID();
    }
}

// --- Parameters and instances ---------------------------------------------------------------------------------------

static bool param_widget(App* app, NodeTree* t, int p, const char* name) {
    Node* nd = &t->nodes[p];
    bool changed = false;
    ui_prop_label(name);
    igPushID_Int(p);
    if (nd->type == NODE_RGB) {
        changed = igColorEdit3("##pc", nd->value, ImGuiColorEditFlags_Float);
    } else {
        changed = igDragFloat("##pv", &nd->value[0], 0.01f, 0.0f, 0.0f, "%.3f", 0);
    }
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Valor do parâmetro"));
    igPopID();
    return changed;
}

void ui_matparams_panel(App* app, int mat) {
    Scene* s = &app->scene;
    if (mat < 0 || mat >= s->material_count) return;
    Material* m = &s->materials[mat];
    NodeTree* t = m->tree;
    int parent = material_parent(s, mat);
    int ps[MATPARAM_MAX];
    int n = matparam_list(t, ps, MATPARAM_MAX);
    s_params_drawn = n;
    s_params_frame = igGetFrameCount();
    if (parent >= 0) {
        igSeparatorText(TR("Instância"));
        igTextWrapped(TR("Instância de %s: os nodes vêm dele; aqui só os parâmetros marcados mudam."), s->materials[parent].name);
        if (ui_button(TR("Tornar independente"), ICON_NONE, -1)) {
            material_detach_instance(m);
            undo_push(app, N_("Tornar material independente"));
        }
        igSetItemTooltip("%s", TR("Deixa de seguir o material base: os nodes ficam como estão e passam a ser só deste material"));
        if (n == 0) igTextDisabled("%s", TR("O material base não tem parâmetros: no Editor de shader, clique com o botão direito numa entrada > Expor como parâmetro."));
    }
    if (n > 0) {
        igSeparatorText(TR("Parâmetros"));
        for (int k = 0; k < n; k++) {
            bool msgid;
            const char* nm = matparam_name(t, ps[k], &msgid);
            char name[NODE_LABEL_LEN];
            snprintf(name, sizeof name, "%s", msgid ? TR(nm) : nm);
            if (parent >= 0) { // the override box before the field
                bool ov = material_overrides(m, t->nodes[ps[k]].label);
                igPushID_Int(900 + k);
                if (igCheckbox("##ov", &ov)) {
                    material_set_override(s, mat, t->nodes[ps[k]].label, ov);
                    undo_push(app, N_("Sobrescrever parâmetro"));
                }
                igSetItemTooltip("%s", TR("Marcado: esta instância usa o seu valor; desmarcado: o do material base"));
                igPopID();
                igSameLine(0, 4 * app->ui_scale);
            }
            if (param_widget(app, t, ps[k], name) && parent >= 0) material_set_override(s, mat, t->nodes[ps[k]].label, true);
        }
    }
    if (parent < 0) {
        if (ui_button(TR("Criar instância"), ICON_DUPLICATE, -1)) {
            int inst = scene_add_material_instance(s, mat);
            Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
            if (inst >= 0 && o) {
                object_set_material(o, inst);
                undo_push(app, N_("Criar instância de material"));
                app_set_status(app, TR("Instância: %s"), s->materials[inst].name);
            }
        }
        igSetItemTooltip("%s", TR("Um material novo que segue este (os nodes) e só muda os parâmetros: variações sem copiar a árvore"));
    }
}

void ui_matparam_menu_items(App* app, NodeTree* t, int node, int sock) {
    const NodeDef* d = node_def(t->nodes[node].type);
    if (!d || sock < 0 || sock >= d->nin) return;
    const SocketDef* s = &d->in[sock];
    bool ok = (s->type == SOCK_FLOAT || s->type == SOCK_COLOR) && socket_linkable(s) && nodetree_input_link(t, node, sock) < 0;
    if (ui_menu_item(ICON_NONE, TR("Expor como parâmetro"), -1, false, ok)) {
        int p = matparam_expose(t, node, sock);
        if (p >= 0) {
            undo_push(app, N_("Expor como parâmetro"));
            app_set_status(app, TR("Parâmetro: %s (aba Material)"), t->nodes[p].label);
        }
    }
    igSetItemTooltip("%s", TR("Um node Valor/RGB com nome liga nesta entrada: o valor aparece na aba Material e as instâncias podem mudá-lo"));
}
