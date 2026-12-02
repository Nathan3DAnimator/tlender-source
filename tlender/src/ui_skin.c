// "Camadas de pesos" in a mesh's Data tab (plan item I19; app_skin.h, skin_layers.h): the layers with their switch
// and opacity, add / remove / duplicate / move, the mask of the active layer, the tools (transfer, copy and paste of
// a vertex, Geodesic Voxel Bind) and Flatten. Drawn by ui.c after the vertex groups.
#include <stdio.h>
#include <string.h>

#include "app_skin.h"
#include "i18n.h"
#include "icons.h"
#include "skin_layers.h"
#include "ui.h"

void ui_skin_layers_panel(App* app, Mesh* m) {
    igSeparatorText(TR("Camadas de pesos"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    float side = bh + igGetStyle()->ItemSpacing.x;
    bool on = skin_layers_on(m);
    bool want = on;
    if (igCheckbox(TR("Usar camadas"), &want) && want != on) {
        app_skin_layers_enable(app, want);
        return; // the layers were made or flattened: draw them next frame
    }
    ui_tooltip(TR("Os pesos passam a ficar em camadas: cada uma tem pesos, opacidade e máscara, e as de cima cobrem as de baixo onde têm peso. Os "
                  "grupos de vértices guardam sempre o resultado. Desligar achata as camadas nos grupos."),
               -1);
    if (on) {
        SkinLayers* sl = m->skl;
        float list_w = igGetContentRegionAvail().x - side;
        float rows = sl->count < 3 ? 3.0f : (sl->count > 8 ? 8.0f : (float)sl->count);
        if (igBeginListBox("##skinlayers", V2(list_w, rows * igGetFrameHeightWithSpacing() + 6.0f * sc))) {
            for (int i = sl->count - 1; i >= 0; i--) { // the top layer first, as it covers the others
                SkinLayer* l = &sl->layers[i];
                igPushID_Int(i);
                bool en = l->enabled;
                if (ui_icon_button_ex("##en", en ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, NULL, bh, bh, icon_size(), 0, 0)) {
                    app_skin_layer_enabled(app, i, !en);
                    igPopID();
                    break;
                }
                ui_tooltip(TR("Ligar ou desligar a camada no resultado"), -1);
                igSameLine(0.0f, 4.0f * sc);
                char label[TL_VGROUP_NAME_LEN + 16];
                snprintf(label, sizeof label, "%s%s", l->name, l->mask ? "  [M]" : "");
                float ow = 90.0f * sc;
                if (igSelectable_Bool(label, i == sl->active, 0, V2(igGetContentRegionAvail().x - ow - 6.0f * sc, bh))) app_skin_layer_set_active(app, i);
                char name[TL_VGROUP_NAME_LEN];
                if (ui_rename_item(l->name, name, sizeof name, false, 0.0f)) app_skin_layer_rename(app, i, name);
                igSameLine(0.0f, 6.0f * sc);
                igSetNextItemWidth(ow);
                float op = l->opacity;
                bool changed = igSliderFloat("##op", &op, 0.0f, 1.0f, "%.2f", 0);
                bool done = igIsItemDeactivatedAfterEdit();
                if (changed || done) app_skin_layer_opacity(app, i, op, done);
                ui_tooltip(TR("Opacidade da camada: quanto dos pesos dela entra no resultado"), -1);
                igPopID();
            }
            igEndListBox();
        }
        igSameLine(0.0f, -1.0f);
        igBeginGroup();
        if (ui_icon_button_ex("##skadd", ICON_ADD, false, NULL, bh, bh, icon_size(), 0, 0)) app_skin_layer_add(app);
        ui_tooltip(TR("Nova camada vazia acima da ativa"), -1);
        if (ui_icon_button_ex("##skdel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) app_skin_layer_remove(app);
        ui_tooltip(TR("Remover a camada ativa"), -1);
        if (ui_icon_button_ex("##skdup", ICON_DUPLICATE, false, NULL, bh, bh, icon_size(), 0, 0)) app_skin_layer_duplicate(app);
        ui_tooltip(TR("Duplicar a camada ativa"), -1);
        if (ui_icon_button_ex("##skup", ICON_TRIA_UP, false, NULL, bh, bh, icon_size(), 0, 0)) app_skin_layer_move(app, +1);
        ui_tooltip(TR("Mover a camada ativa para cima"), -1);
        if (ui_icon_button_ex("##skdown", ICON_TRIA_DOWN, false, NULL, bh, bh, icon_size(), 0, 0)) app_skin_layer_move(app, -1);
        ui_tooltip(TR("Mover a camada ativa para baixo"), -1);
        igEndGroup();
        if (!skin_layers_on(m)) return;
        sl = m->skl;
        igTextDisabled(TR("O pincel e o menu Pesos agem na camada ativa: %s"), sl->layers[sl->active].name);
        igTextUnformatted(TR("Máscara da camada ativa"), NULL);
        bool has_group = m->vgroup_active >= 0 && m->vgroup_active < m->vgroup_count;
        igBeginDisabled(!has_group);
        if (ui_button(TR("Do grupo ativo"), ICON_NONE, 0.0f)) app_skin_layer_mask(app, sl->active, 1);
        igEndDisabled();
        ui_tooltip(TR("A camada só age onde o grupo de vértices ativo tem peso, na proporção dele"), -1);
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Da seleção"), ICON_NONE, 0.0f)) app_skin_layer_mask(app, sl->active, 2);
        ui_tooltip(TR("A camada só age nos vértices selecionados"), -1);
        igSameLine(0.0f, -1.0f);
        igBeginDisabled(skin_layers_on(m) && !m->skl->layers[m->skl->active].mask);
        if (ui_button(TR("Sem máscara"), ICON_NONE, 0.0f)) app_skin_layer_mask(app, m->skl->active, 0);
        igEndDisabled();
    }
    // Tools (with or without layers)
    igTextUnformatted(TR("Ferramentas de pesos"), NULL);
    if (ui_button(TR("Transferir da outra malha"), ICON_NONE, 0.0f)) app_skin_transfer(app);
    ui_tooltip(TR("Com duas malhas selecionadas, os pesos da outra vêm para a ativa pelo ponto mais próximo da superfície (grupos pelo nome)"), -1);
    bool editing = app_edit_mesh(app) == m;
    igBeginDisabled(!editing);
    if (ui_button(TR("Copiar vértice"), ICON_NONE, 0.0f)) app_skin_copy_vertex(app);
    igEndDisabled();
    ui_tooltip(TR("Modo Edição, um vértice selecionado: guarda os pesos dele"), -1);
    igSameLine(0.0f, -1.0f);
    igBeginDisabled(!editing || !app_skin_has_copy());
    if (ui_button(TR("Colar nos selecionados"), ICON_NONE, 0.0f)) app_skin_paste_vertex(app);
    igEndDisabled();
    ui_tooltip(TR("Modo Edição: os vértices selecionados recebem os pesos copiados (grupos travados ficam como estão)"), -1);
    SkinVoxelSettings* vs = app_skin_voxel_settings();
    ui_prop_slider_int(TR("Resolução dos voxels"), &vs->resolution, 16, 256, "%d");
    ui_tooltip(TR("Voxels no lado mais comprido da malha: mais voxels separam partes mais próximas e demoram mais"), -1);
    ui_prop_slider_float(TR("Queda"), &vs->falloff, 0.0f, 1.0f, "%.2f");
    ui_tooltip(TR("Quão rápido o peso cai com a distância ao osso por dentro da malha"), -1);
    ui_prop_slider_int(TR("Máximo de influências"), &vs->max_influences, 1, 8, "%d");
    if (ui_button(TR("Voxel bind pelos ossos"), ICON_NONE, 0.0f)) app_skin_voxel_bind_active(app);
    ui_tooltip(TR("Refaz os pesos pelos ossos com distâncias medidas por dentro da malha (Geodesic Voxel Bind): um osso não alcança a outra perna "
                  "nem o braço encostado no corpo"),
               -1);
}
