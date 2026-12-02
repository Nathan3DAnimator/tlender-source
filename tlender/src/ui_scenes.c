// The scenes of the file in the interface (scene_set.h, scene_embed.h, render_layers.h):
//   - the Scene and View Layer selectors at the right of the top bar (Blender's): switch, New / Copy Settings / Linked
//     Copy / Full Copy, rename, delete; the view layers of the scene;
//   - Properties > Scene: the file's scenes (what each holds, which are parked) and the embedded scenes (one list, one
//     choice of mode: Instance, Background, Overlay, Shadow catcher);
//   - Properties > View Layer: the layers, their collections (Exclude, Holdout, Indirect only), the passes and the
//     render of a layer.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "collection.h"
#include "i18n.h"
#include "icons.h"
#include "render_layers.h"
#include "scene_embed.h"
#include "scene_set.h"
#include "ui.h"

static void label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

static const char* const k_new_kind[SCENE_NEW_COUNT] = { N_("Nova (vazia)"), N_("Copiar configurações"), N_("Cópia ligada"),
                                                         N_("Cópia inteira") };
static const char* const k_new_tip[SCENE_NEW_COUNT] = {
    N_("Uma cena vazia com a resolução, o motor e o intervalo de quadros desta"),
    N_("Uma cena vazia com todas as configurações desta (render, mundo, camadas, composição)"),
    N_("Os mesmos objetos desta cena (mudar um muda nas duas); render, mundo, câmera, camadas e quadros são dela"),
    N_("Uma cópia de tudo: objetos, malhas, materiais e configurações, independentes desta"),
};

static void new_scene_items(App* app) {
    for (int k = 0; k < SCENE_NEW_COUNT; k++) {
        if (ui_menu_item(k == SCENE_NEW_LINKED ? ICON_COLLECTION : k == SCENE_NEW_FULL ? ICON_DUPLICATE : ICON_ADD, TR(k_new_kind[k]), -1,
                         false, scene_set_count(&app->scene) < TL_MAX_SCENES))
            app_scene_new(app, k);
        ui_tooltip(TR(k_new_tip[k]), -1);
    }
}

static int s_rename = -1; // the slot whose name is being edited
static char s_rename_buf[TL_SCENE_NAME_LEN];

// --- Top bar ---------------------------------------------------------------------------------------------------------

static void selector_labels(App* app, char* scene, size_t scap, char* layer, size_t lcap) {
    snprintf(scene, scap, "%s", scene_set_active_name(&app->scene));
    const ViewLayers* v = app->scene.view_layers;
    snprintf(layer, lcap, "%s", v && v->active >= 0 && v->active < v->count ? v->layers[v->active].name : "ViewLayer");
}

float ui_scene_selector_width(App* app) {
    char a[TL_SCENE_NAME_LEN], b[64];
    selector_labels(app, a, sizeof a, b, sizeof b);
    float pad = igGetStyle()->FramePadding.x * 2.0f, icon = igGetFrameHeight();
    return igCalcTextSize(a, NULL, true, -1).x + igCalcTextSize(b, NULL, true, -1).x + 2.0f * (pad + icon) + 12.0f * ui_s();
}

static void scene_menu(App* app) {
    Scene* s = &app->scene;
    SceneSet* set = s->scenes;
    int count = scene_set_count(s);
    igSeparatorText(TR("Cenas do arquivo"));
    for (int i = 0; i < count; i++) {
        const char* name = set ? set->slots[i].name : "Scene";
        bool live = !set || i == set->active;
        char lab[TL_SCENE_NAME_LEN + 32];
        bool linked = set && set->slots[i].share;
        snprintf(lab, sizeof lab, "%s%s##sc%d", name, linked ? TR("  (ligada)") : "", i);
        igPushID_Int(i);
        if (igSelectable_Bool(lab, live, ImGuiSelectableFlags_NoAutoClosePopups, V2(0, 0)) && !live) {
            app_scene_switch(app, i);
            igCloseCurrentPopup();
        }
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal))
            igSetTooltip("%s", live ? TR("A cena à vista") : TR("Estacionada: não pesa (nada dela avalia, simula nem fica na GPU)"));
        igPopID();
    }
    igSeparator();
    if (ui_begin_menu(ICON_ADD, TR("Nova cena"), count < TL_MAX_SCENES)) {
        new_scene_items(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Renomear a cena"), -1, false, true)) {
        if (scene_set_ensure(s)) {
            s_rename = s->scenes->active;
            snprintf(s_rename_buf, sizeof s_rename_buf, "%s", scene_set_active_name(s));
        }
    }
    if (ui_menu_item(ICON_TRASH, TR("Excluir a cena"), -1, false, count > 1) && set) app_scene_delete(app, set->active);
}

static void layer_menu(App* app) {
    Scene* s = &app->scene;
    ViewLayers* v = s->view_layers;
    igSeparatorText(TR("Camadas de visualização"));
    int n = v ? v->count : 1;
    for (int i = 0; i < n; i++) {
        char lab[96];
        snprintf(lab, sizeof lab, "%s##vl%d", v ? v->layers[i].name : "ViewLayer", i);
        if (igSelectable_Bool(lab, !v || v->active == i, 0, V2(0, 0)) && v) app_view_layer_activate(app, i);
    }
    igSeparator();
    if (ui_menu_item(ICON_ADD, TR("Nova camada"), -1, false, !v || v->count < TL_VIEW_LAYERS)) {
        ViewLayers* vl = view_layers_ensure(s);
        int k = vl ? view_layer_add(vl, "ViewLayer", VL_MODE_ALL) : -1;
        if (k >= 0) {
            view_layer_set_active(s, k);
            undo_push(app, N_("Nova camada de visualização"));
        }
    }
    if (ui_menu_item(ICON_TRASH, TR("Excluir a camada"), -1, false, v && v->count > 1)) {
        view_layer_remove_at(s, v->active);
        undo_push(app, N_("Excluir a camada de visualização"));
    }
}

void ui_scene_selector_draw(App* app, float width, float right) {
    float sc = ui_s();
    float x = igGetWindowWidth() - right - width - 6.0f * sc;
    igSameLine(0.0f, 8.0f * sc);
    if (igGetCursorPosX() > x) return; // no room (a phone held upright): Properties > Scene has the same
    igSetCursorPosX(x);
    char a[TL_SCENE_NAME_LEN], b[64];
    selector_labels(app, a, sizeof a, b, sizeof b);
    igPushStyleColor_U32(ImGuiCol_Button, g_theme.topbar_bg);
    ui_icon(ICON_SCENE, g_theme.icon_render);
    igSameLine(0.0f, 2.0f * sc);
    char lab[TL_SCENE_NAME_LEN + 16];
    if (s_rename >= 0 && app->scene.scenes && s_rename == app->scene.scenes->active) {
        igSetNextItemWidth(igCalcTextSize(a, NULL, true, -1).x + 40.0f * sc);
        igSetKeyboardFocusHere(0);
        if (igInputText("##screname", s_rename_buf, sizeof s_rename_buf, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) {
            if (s_rename_buf[0]) app_scene_rename(app, s_rename, s_rename_buf);
            s_rename = -1;
        } else if (igIsItemDeactivated()) {
            s_rename = -1;
        }
    } else {
        snprintf(lab, sizeof lab, "%s##scsel", a);
        if (igButton(lab, V2(0, 0))) igOpenPopup_Str("##scene_menu", 0);
        ui_tooltip(TR("Cena: troque, crie (vazia, cópia ligada ou inteira), renomeie. A que não está à vista não pesa."), -1);
        if (igIsItemHovered(0) && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left) && scene_set_ensure(&app->scene)) {
            s_rename = app->scene.scenes->active;
            snprintf(s_rename_buf, sizeof s_rename_buf, "%s", a);
        }
    }
    if (igBeginPopup("##scene_menu", 0)) {
        scene_menu(app);
        igEndPopup();
    }
    igSameLine(0.0f, 6.0f * sc);
    ui_icon(ICON_RENDER_LAYERS, g_theme.icon_render);
    igSameLine(0.0f, 2.0f * sc);
    snprintf(lab, sizeof lab, "%s##vlsel", b);
    if (igButton(lab, V2(0, 0))) igOpenPopup_Str("##layer_menu", 0);
    ui_tooltip(TR("Camada de visualização: as coleções que entram, holdout e indirect only, os passes (aba Camada de visualização)"), -1);
    if (igBeginPopup("##layer_menu", 0)) {
        layer_menu(app);
        igEndPopup();
    }
    igPopStyleColor(1);
}

// --- Properties > Scene ------------------------------------------------------------------------------------------------

static size_t scene_bytes(const Scene* s) { // what a scene's meshes hold (the bulk of its memory)
    size_t b = 0;
    for (int i = 0; s && i < s->mesh_cap; i++) {
        const Mesh* m = &s->meshes[i];
        if (!m->used) continue;
        b += (size_t)m->vert_count * 12 + (size_t)m->rvert_count * sizeof(MeshVertex) + (size_t)m->rindex_count * 4;
    }
    return b;
}

static void scenes_panel(App* app) {
    Scene* s = &app->scene;
    if (!ui_panel_begin("scenes_file", TR("Cenas do arquivo"), true, NULL)) {
        ui_panel_end();
        return;
    }
    SceneSet* set = s->scenes;
    int count = scene_set_count(s);
    float sc = app->ui_scale, bh = igGetFrameHeight();
    for (int i = 0; i < count; i++) {
        igPushID_Int(9100 + i);
        bool live = !set || i == set->active;
        const Scene* c = set ? scene_set_content(s, i) : s;
        const char* name = set ? set->slots[i].name : "Scene";
        if (ui_icon_button_ex("##go", live ? ICON_EYE_OPEN : ICON_EYE_CLOSED, live, NULL, bh, bh, icon_size(), 0, 0) && !live)
            app_scene_switch(app, i);
        ui_tooltip(live ? TR("A cena à vista") : TR("Mostrar esta cena (a de agora fica estacionada: não pesa)"), -1);
        igSameLine(0.0f, 4.0f * sc);
        char buf[TL_SCENE_NAME_LEN];
        snprintf(buf, sizeof buf, "%s", name);
        igSetNextItemWidth(130.0f * sc);
        if (igInputText("##name", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && buf[0]) app_scene_rename(app, i, buf);
        igSameLine(0.0f, 6.0f * sc);
        if (set && set->slots[i].share) {
            int o = scene_set_owner(set, i);
            igTextDisabled(TR("cópia ligada de %s"), o >= 0 ? set->slots[o].name : "?");
        } else {
            igTextDisabled(TR("%d objetos, %.1f MB"), c ? c->object_count : 0, (double)scene_bytes(c) / (1024.0 * 1024.0));
        }
        if (count > 1) {
            igSameLine(0.0f, 6.0f * sc);
            if (ui_icon_button_ex("##del", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
                app_scene_delete(app, i);
                igPopID();
                break;
            }
            ui_tooltip(TR("Excluir a cena"), -1);
        }
        igPopID();
    }
    if (ui_button(TR("Nova cena"), ICON_ADD, 0.0f)) igOpenPopup_Str("##newscene", 0);
    if (igBeginPopup("##newscene", 0)) {
        new_scene_items(app);
        igEndPopup();
    }
    if (set && set->switch_ms > 0.0)
        igTextDisabled(TR("Última troca: %.1f ms (%d objetos entraram)"), app->scene_switch_ms > 0 ? app->scene_switch_ms : set->switch_ms,
                       set->switch_objects_in);
    igTextWrapped("%s", TR("Só a cena à vista avalia, simula e ocupa a GPU. As outras ficam estacionadas na memória, prontas para voltar."));
    ui_panel_end();
}

static void embed_scene_combo(App* app, SceneEmbed* e) {
    Scene* s = &app->scene;
    SceneSet* set = s->scenes;
    const Scene* src = scene_embed_source(s, e);
    if (!igBeginCombo("##escene", src ? e->scene_name : TR("(nenhuma)"), 0)) return;
    for (int i = 0; set && i < set->count; i++) {
        if (!scene_embed_allowed(s, i)) continue;
        if (igSelectable_Bool(set->slots[i].name, set->slots[i].uid == e->scene_uid, 0, V2(0, 0))) {
            e->scene_uid = set->slots[i].uid;
            snprintf(e->scene_name, sizeof e->scene_name, "%s", set->slots[i].name);
            undo_push(app, N_("Cena incorporada"));
        }
    }
    igEndCombo();
}

static void vec3_field(App* app, const char* id, vec3* v, float speed, bool degrees) {
    float f[3] = { v->x, v->y, v->z };
    if (degrees)
        for (int k = 0; k < 3; k++) f[k] = TL_RAD2DEG(f[k]);
    if (igDragFloat3(id, f, speed, 0.0f, 0.0f, degrees ? "%.1f°" : "%.3f", 0)) {
        if (degrees)
            for (int k = 0; k < 3; k++) f[k] = TL_DEG2RAD(f[k]);
        v->x = f[0], v->y = f[1], v->z = f[2];
    }
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cena incorporada"));
}

static void embeds_panel(App* app) {
    Scene* s = &app->scene;
    if (!ui_panel_begin("scenes_embeds", TR("Cenas incorporadas"), true, NULL)) {
        ui_panel_end();
        return;
    }
    float sc = app->ui_scale, bh = igGetFrameHeight();
    SceneEmbeds* l = s->embeds;
    int allowed = 0;
    for (int i = 0; s->scenes && i < s->scenes->count; i++) allowed += scene_embed_allowed(s, i);
    if (!l || !l->count)
        igTextWrapped("%s", allowed ? TR("Mostre outra cena dentro desta: como instância, fundo, sobreposição (UI) ou shadow catcher.")
                                     : TR("Crie outra cena (seletor de cena no topo) para incorporá-la aqui."));
    for (int i = 0; l && i < l->count; i++) {
        SceneEmbed* e = &l->items[i];
        igPushID_Int(9300 + i);
        if (igCheckbox("##on", &e->enabled)) undo_push(app, N_("Cena incorporada"));
        ui_tooltip(TR("Mostrar esta cena incorporada"), -1);
        igSameLine(0.0f, 4.0f * sc);
        char lab[160];
        const Scene* src = scene_embed_source(s, e);
        snprintf(lab, sizeof lab, "%s  —  %s%s##e", e->name, TR(embed_mode_name(e->mode)), src ? "" : TR(" (cena ausente)"));
        if (igSelectable_Bool(lab, l->active == i, 0, V2(igGetContentRegionAvail().x - bh - 4.0f * sc, 0))) l->active = i;
        igSameLine(0.0f, 4.0f * sc);
        if (ui_icon_button_ex("##del", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
            scene_embed_remove(s, i);
            undo_push(app, N_("Remover cena incorporada"));
            igPopID();
            break;
        }
        ui_tooltip(TR("Remover (a cena continua no arquivo)"), -1);
        igPopID();
    }
    if (ui_button(TR("Incorporar uma cena"), ICON_ADD, 0.0f)) igOpenPopup_Str("##addembed", 0);
    ui_tooltip(TR("Mostra outra cena do arquivo dentro desta"), -1);
    if (igBeginPopup("##addembed", 0)) {
        for (int m = 0; m < EMBED_MODE_COUNT; m++) {
            if (ui_begin_menu(ICON_SCENE, TR(embed_mode_name(m)), allowed > 0)) {
                for (int k = 0; s->scenes && k < s->scenes->count; k++)
                    if (scene_embed_allowed(s, k) && ui_menu_item(ICON_SCENE, s->scenes->slots[k].name, -1, false, true)) {
                        if (scene_embed_add(s, k, m) >= 0) undo_push(app, N_("Incorporar cena"));
                    }
                ui_end_menu();
            }
            ui_tooltip(TR(embed_mode_tip(m)), -1);
        }
        igEndPopup();
    }
    if (l && l->active >= 0 && l->active < l->count) {
        SceneEmbed* e = &l->items[l->active];
        igSeparatorText(e->name);
        label(TR("Nome"));
        igInputText("##ename", e->name, sizeof e->name, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cena incorporada"));
        label(TR("Cena"));
        embed_scene_combo(app, e);
        label(TR("Modo"));
        if (igBeginCombo("##emode", TR(embed_mode_name(e->mode)), 0)) {
            for (int m = 0; m < EMBED_MODE_COUNT; m++) {
                if (igSelectable_Bool(TR(embed_mode_name(m)), e->mode == m, 0, V2(0, 0))) {
                    scene_embed_set_mode(e, m);
                    undo_push(app, N_("Cena incorporada"));
                }
                ui_tooltip(TR(embed_mode_tip(m)), -1);
            }
            igEndCombo();
        }
        igTextDisabled("%s", TR(embed_mode_tip(e->mode)));
        label(TR("Onde"));
        if (igBeginCombo("##espace", TR(embed_space_name(e->space)), 0)) {
            for (int k = 0; k < EMBED_SPACE_COUNT; k++)
                if (igSelectable_Bool(TR(embed_space_name(k)), e->space == k, 0, V2(0, 0))) {
                    e->space = (uint8_t)k;
                    undo_push(app, N_("Cena incorporada"));
                }
            igEndCombo();
        }
        if (e->space == EMBED_SPACE_OBJECT) {
            label(TR("Objeto"));
            if (igBeginCombo("##efollow", e->follow[0] ? e->follow : TR("(nenhum)"), 0)) {
                for (int o = 0; o < s->object_count; o++)
                    if (igSelectable_Bool(s->objects[o].name, strcmp(e->follow, s->objects[o].name) == 0, 0, V2(0, 0))) {
                        snprintf(e->follow, sizeof e->follow, "%s", s->objects[o].name);
                        undo_push(app, N_("Cena incorporada"));
                    }
                igEndCombo();
            }
        } else if (e->space == EMBED_SPACE_CAMERA) {
            igTextDisabled("%s", TR("Presa à câmera do render: a outra cena aparece como a câmera dela a vê"));
        }
        label(TR("Posição"));
        vec3_field(app, "##eloc", &e->loc, 0.01f, false);
        label(TR("Rotação"));
        vec3_field(app, "##erot", &e->rot, 0.5f, true);
        label(TR("Escala"));
        vec3_field(app, "##escale", &e->scale, 0.01f, false);
        if (e->mode == EMBED_BACKGROUND || e->mode == EMBED_OVERLAY) {
            label(TR("Opacidade"));
            ui_slider_float("##eop", &e->opacity, 0.0f, 1.0f, "%.2f");
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cena incorporada"));
            igTextDisabled("%s", TR("No render final a outra cena é uma camada com o mundo e as luzes dela; a vista mostra-a no lugar"));
        }
        if (igCheckbox(TR("Tocar junto (quadro desta cena)"), &e->animate)) undo_push(app, N_("Cena incorporada"));
        ui_tooltip(TR("A outra cena anima no quadro desta (+ o deslocamento); desligado: fica parada no quadro dela"), -1);
        if (e->animate) {
            label(TR("Deslocamento"));
            igDragInt("##eoff", &e->frame_offset, 0.2f, -100000, 100000, "%d", 0);
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cena incorporada"));
        }
        if (igCheckbox(TR("Na vista"), &e->show_viewport)) undo_push(app, N_("Cena incorporada"));
        igSameLine(0.0f, 12.0f * sc);
        if (igCheckbox(TR("No render"), &e->show_render)) undo_push(app, N_("Cena incorporada"));
        EmbedStats st;
        scene_embed_stats(s, &st);
        igTextDisabled(TR("Mostrando %d objeto(s), %u triângulos (%.2f ms)"), st.objects, st.tris, st.update_ms);
    }
    ui_panel_end();
}

void ui_scenes_scene_tab(App* app) {
    scenes_panel(app);
    embeds_panel(app);
}

// --- Properties > View Layer -------------------------------------------------------------------------------------------

void ui_view_layer_tab(App* app) {
    Scene* s = &app->scene;
    ViewLayers* v = view_layers_ensure(s);
    if (!v) {
        igTextDisabled("%s", TR("Memória insuficiente."));
        return;
    }
    float sc = app->ui_scale, bh = igGetFrameHeight();
    if (ui_panel_begin("vl_layers", TR("Camadas de visualização"), true, NULL)) {
        static const char* const modes[VL_MODE_COUNT] = { N_("Tudo"), N_("Só os objetos"), N_("Só a sombra"), N_("Oclusão") };
        for (int i = 0; i < v->count; i++) {
            ViewLayer* l = &v->layers[i];
            igPushID_Int(9500 + i);
            if (igCheckbox("##use", &l->use)) undo_push(app, N_("Camada de visualização"));
            ui_tooltip(TR("Usar no render (pela linha de comando: tlender --render cena.tlend --view-layer <nome>)"), -1);
            igSameLine(0.0f, 4.0f * sc);
            char lab[96];
            snprintf(lab, sizeof lab, "%s  (%s)##l", l->name, TR(modes[l->mode < VL_MODE_COUNT ? l->mode : 0]));
            if (igSelectable_Bool(lab, v->active == i, 0, V2(igGetContentRegionAvail().x - bh - 4.0f * sc, 0))) app_view_layer_activate(app, i);
            igSameLine(0.0f, 4.0f * sc);
            if (v->count > 1 && ui_icon_button_ex("##del", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
                view_layer_remove_at(s, i);
                undo_push(app, N_("Excluir a camada de visualização"));
                igPopID();
                break;
            }
            igPopID();
        }
        if (ui_button(TR("Nova camada"), ICON_ADD, 0.0f) && v->count < TL_VIEW_LAYERS) {
            int k = view_layer_add(v, "ViewLayer", VL_MODE_ALL);
            if (k >= 0) {
                view_layer_set_active(s, k);
                undo_push(app, N_("Nova camada de visualização"));
            }
        }
        ViewLayer* l = &v->layers[v->active >= 0 && v->active < v->count ? v->active : 0];
        igSeparatorText(l->name);
        label(TR("Nome"));
        igInputText("##lname", l->name, sizeof l->name, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Camada de visualização"));
        label(TR("Modo"));
        int md = l->mode < VL_MODE_COUNT ? l->mode : 0;
        if (igBeginCombo("##lmode", TR(modes[md]), 0)) {
            for (int k = 0; k < VL_MODE_COUNT; k++)
                if (igSelectable_Bool(TR(modes[k]), k == md, 0, V2(0, 0))) {
                    l->mode = (uint8_t)k;
                    undo_push(app, N_("Camada de visualização"));
                }
            igEndCombo();
        }
        if (igCheckbox(TR("Filme transparente"), &l->transparent)) undo_push(app, N_("Camada de visualização"));
        label(TR("Amostras"));
        igDragInt("##lsamp", &l->samples, 1.0f, 0, 1 << 20, l->samples ? "%d" : TR("as da cena"), 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Camada de visualização"));
        if (ui_button(TR("Renderizar esta camada (F12)"), ICON_RENDER, -1.0f)) app_render_start(app);
        ui_tooltip(TR("O render usa a camada ativa: as coleções excluídas nela ficam de fora"), -1);
    }
    ui_panel_end();
    if (ui_panel_begin("vl_colls", TR("Coleções da camada"), true, NULL)) {
        ViewLayer* l = &v->layers[v->active >= 0 && v->active < v->count ? v->active : 0];
        if (s->colls.count <= 1) igTextDisabled("%s", TR("A cena não tem coleções."));
        if (s->colls.count > 1 && igBeginTable("##vlc", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0)) {
            igTableSetupColumn(TR("Coleção"), 0, 3.0f, 0);
            igTableSetupColumn(TR("Excluir"), 0, 1.0f, 0);
            igTableSetupColumn(TR("Holdout"), 0, 1.0f, 0);
            igTableSetupColumn(TR("Indirect only"), 0, 1.4f, 0);
            igTableHeadersRow();
            for (int c = 1; c < s->colls.count; c++) {
                Collection* k = &s->colls.items[c];
                igPushID_Int(9700 + c);
                igTableNextRow(0, 0);
                igTableSetColumnIndex(0);
                igIndent((float)(scene_coll_depth(s, c) - 1) * 10.0f * sc);
                igTextUnformatted(k->name, NULL);
                igUnindent((float)(scene_coll_depth(s, c) - 1) * 10.0f * sc);
                igTableSetColumnIndex(1);
                bool ex = k->exclude;
                if (igCheckbox("##ex", &ex)) { // the active layer's Exclude is the collection's (the Outliner's checkbox)
                    k->exclude = ex;
                    s->colls.revision++;
                    scene_colls_update(s);
                    view_layers_store_colls(s);
                    undo_push(app, N_("Excluir coleção da camada"));
                }
                uint8_t f = view_layer_coll_flags(l, k->name);
                igTableSetColumnIndex(2);
                bool ho = (f & VLC_HOLDOUT) != 0;
                if (igCheckbox("##ho", &ho)) {
                    view_layer_set_coll_flags(l, k->name, (uint8_t)(ho ? f | VLC_HOLDOUT : f & ~VLC_HOLDOUT));
                    undo_push(app, N_("Holdout da coleção"));
                }
                ui_tooltip(TR("Holdout: os objetos dela recortam a imagem (os de trás somem), nos passes das camadas"), -1);
                igTableSetColumnIndex(3);
                bool io = (f & VLC_INDIRECT) != 0;
                if (igCheckbox("##io", &io)) {
                    view_layer_set_coll_flags(l, k->name, (uint8_t)(io ? f | VLC_INDIRECT : f & ~VLC_INDIRECT));
                    undo_push(app, N_("Indirect only da coleção"));
                }
                ui_tooltip(TR("Indirect only: os objetos dela só aparecem na luz indireta (reflexos, sombras), nos passes das camadas"), -1);
                igPopID();
            }
            igEndTable();
        }
    }
    ui_panel_end();
    if (ui_panel_begin("vl_passes", TR("Passes"), false, NULL)) {
        if (igCheckbox(TR("Vetor (movimento)"), &s->render.pass_vector)) undo_push(app, N_("Passes"));
        if (igCheckbox(TR("Volume"), &v->pass_volume)) undo_push(app, N_("Passes"));
        if (igCheckbox(TR("Deep EXR ao lado"), &v->deep_exr)) undo_push(app, N_("Passes"));
        igSeparatorText(TR("Cryptomatte"));
        static const char* const crypto[3] = { N_("Objeto"), N_("Material"), N_("Asset") };
        for (int k = 0; k < 3; k++) {
            bool on = (v->crypto & (1u << k)) != 0;
            if (igCheckbox(TR(crypto[k]), &on)) {
                v->crypto = (uint8_t)(on ? v->crypto | (1u << k) : v->crypto & ~(1u << k));
                undo_push(app, N_("Passes"));
            }
            if (k < 2) igSameLine(0.0f, 10.0f * sc);
        }
        label(TR("Níveis"));
        igDragInt("##crl", &v->crypto_levels, 0.1f, 2, 10, "%d", 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Passes"));
        igSeparatorText(TR("Oclusão e sombra"));
        label(TR("Amostras AO"));
        igDragInt("##aos", &v->ao_samples, 0.2f, 1, 1024, "%d", 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Passes"));
        label(TR("Distância AO"));
        igDragFloat("##aod", &v->ao_distance, 0.01f, 0.01f, 1000.0f, "%.2f m", 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Passes"));
        label(TR("Amostras de sombra"));
        igDragInt("##shs", &v->shadow_samples, 0.2f, 1, 256, "%d", 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Passes"));
    }
    ui_panel_end();
}
