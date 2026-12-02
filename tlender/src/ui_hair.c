// Hair in the UI: Add > Hair, the hair's data properties (surface, distribution, strands, the hair modifiers, scatter,
// dynamics), the Sculpt Mode header (brushes) and the brush circle.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "image_read.h"
#include "hair_dynamics.h"
#include "hair_sculpt.h"
#include "platform.h"
#include "ui.h"

#include "type_icons.h"
static const IconId k_brush_icons[HBRUSH_COUNT] = { ICON_HB_COMB,  ICON_HB_DELETE, ICON_HB_ADD,   ICON_HB_DENSITY, ICON_HB_SNAKE,
                                                    ICON_HB_GROW,  ICON_HB_PINCH,  ICON_HB_PUFF,  ICON_HB_SMOOTH,  ICON_HB_SLIDE };
static const char* k_preset_tips[HAIR_PRESET_COUNT] = {
    N_("Um hair sem guias na malha ativa: penteie com os pincéis do Modo Sculpt (Adicionar, Densidade)"),
    N_("Pelagem curta e densa em toda a malha ativa (guias + milhões de fios gerados)"),
    N_("Cabelo comprido caindo das faces que olham para cima"),
    N_("Espalha os objetos selecionados na malha ativa (instâncias: pedras, árvores, escamas...)"),
};

void ui_hair_add_menu(App* app) {
    for (int p = 0; p < HAIR_PRESET_COUNT; p++) {
        if (ui_menu_item(icon_hair_preset(p), TR(hair_preset_name(p)), -1, false, true)) app_add_hair(app, p);
        ui_tooltip(TR(k_preset_tips[p]), -1);
    }
}

void ui_hair_add_search(App* app, UiSearch* sr) {
    char text[160];
    for (int p = 0; p < HAIR_PRESET_COUNT; p++) {
        snprintf(text, sizeof text, "%s %s", TR(hair_preset_name(p)), TR("Hair"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, icon_hair_preset(p), TR(hair_preset_name(p)), TR("Hair"))) {
            app_add_hair(app, p);
            igCloseCurrentPopup();
        }
    }
}

// --- Properties ------------------------------------------------------------------------------------------------------

// A mesh object picked by name (the surface, an instanced object); `self` and `skip` are left out.
static bool mesh_combo(App* app, const char* label, char* name, int cap, const Object* skip) {
    Scene* s = &app->scene;
    bool changed = false;
    ui_prop_label(label);
    igSetNextItemWidth(-1);
    igPushID_Str(label);
    if (igBeginCombo("##obj", name[0] ? name : TR("(nenhum)"), 0)) {
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_MESH || o->mesh < 0 || o == skip) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(o->name, strcmp(o->name, name) == 0, 0, V2(0, 0))) {
                snprintf(name, (size_t)cap, "%s", o->name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    igPopID();
    return changed;
}

// Labels, ranges and formats of each modifier's parameters (hair.h)
typedef struct ModParam {
    const char* label;
    float speed, lo, hi;
    const char* fmt;
    bool toggle;
} ModParam;

static const ModParam k_mod_params[HMOD_COUNT][HAIR_MOD_PARAMS] = {
    [HMOD_LENGTH] = { { N_("Fator"), 0.01f, 0.0f, 10.0f, "%.3f" }, { N_("Aleatório"), 0.01f, 0.0f, 1.0f, "%.3f" } },
    [HMOD_CLUMP] = { { N_("Fator"), 0.01f, 0.0f, 1.0f, "%.3f" }, { N_("Forma"), 0.02f, 0.01f, 10.0f, "%.2f" },
                     { N_("Abrir na ponta"), 0.01f, 0.0f, 1.0f, "%.3f" } },
    [HMOD_FRIZZ] = { { N_("Quantidade"), 0.001f, 0.0f, 1.0f, "%.4f m" }, { N_("Frequência"), 0.1f, 0.0f, 100.0f, "%.2f" },
                     { N_("Forma"), 0.02f, 0.01f, 10.0f, "%.2f" } },
    [HMOD_CURL] = { { N_("Raio"), 0.001f, 0.0f, 1.0f, "%.4f m" }, { N_("Frequência"), 0.1f, 0.0f, 100.0f, "%.2f" },
                    { N_("Início"), 0.01f, 0.0f, 1.0f, "%.2f" }, { N_("Fase aleatória"), 0, 0, 1, NULL, true } },
    [HMOD_NOISE] = { { N_("Quantidade"), 0.001f, 0.0f, 1.0f, "%.4f m" }, { N_("Escala"), 0.1f, 0.0f, 1000.0f, "%.2f" },
                     { N_("Forma"), 0.02f, 0.01f, 10.0f, "%.2f" } },
    [HMOD_BRAID] = { { N_("Raio"), 0.001f, 0.0f, 1.0f, "%.4f m" }, { N_("Frequência"), 0.1f, 0.0f, 100.0f, "%.2f" },
                     { N_("Mechas"), 0.05f, 2.0f, 8.0f, "%.0f" } },
    [HMOD_TRIM] = { { N_("Corte aleatório"), 0.01f, 0.0f, 1.0f, "%.3f" }, { N_("Comprimento mínimo"), 0.01f, 0.0f, 1.0f, "%.3f" } },
};

static const IconId k_mod_icons[HMOD_COUNT] = { ICON_HB_GROW, ICON_HB_PINCH, ICON_HB_SMOOTH, ICON_HB_SNAKE,
                                                ICON_HB_DENSITY, ICON_HAIR, ICON_HB_DELETE };

// The hair modifier stack: add, and a panel per modifier (name, viewport/render, order, remove, parameters).
static void mods_panel(Hair* h, bool* changed, bool* edited) {
    igSetNextItemWidth(-1);
    if (igBeginCombo("##addhairmod", TR("Adicionar modificador de hair"), 0)) {
        for (int t = 0; t < HMOD_COUNT; t++) {
            igPushID_Int(t);
            ui_icon(k_mod_icons[t], g_theme.icon);
            igSameLine(0.0f, 4.0f * ui_s());
            if (igSelectable_Bool(TR(hair_mod_type_name(t)), false, 0, V2(0, 0)) && hair_add_mod(h, t)) *changed = *edited = true;
            igPopID();
        }
        igEndCombo();
    }
    int remove = -1, move = 0, move_index = -1;
    for (int i = 0; i < h->mod_count; i++) {
        HairMod* m = &h->mods[i];
        igPushID_Int(i);
        char label[128], id[32];
        snprintf(label, sizeof label, "%s (%s)", m->name, TR(hair_mod_type_name(m->type)));
        snprintf(id, sizeof id, "hairmod%d", i);
        bool open = ui_panel_begin(id, label, true, NULL);
        if (open) { // its buttons on the first row: viewport, render, up, down, remove
            if (ui_icon_button("##vp", ICON_EYE_OPEN, m->show_viewport, TR("Mostrar na viewport"))) {
                m->show_viewport = !m->show_viewport;
                *changed = *edited = true;
            }
            igSameLine(0.0f, 2.0f * ui_s());
            if (ui_icon_button("##rd", ICON_RENDER, m->show_render, TR("Usar no render"))) {
                m->show_render = !m->show_render;
                *changed = *edited = true;
            }
            igSameLine(0.0f, 2.0f * ui_s());
            if (ui_icon_button("##up", ICON_TRIA_UP, false, TR("Mover para cima"))) move = -1, move_index = i;
            igSameLine(0.0f, 2.0f * ui_s());
            if (ui_icon_button("##dn", ICON_TRIA_DOWN, false, TR("Mover para baixo"))) move = 1, move_index = i;
            igSameLine(0.0f, 2.0f * ui_s());
            if (ui_icon_button("##rm", ICON_CLOSE, false, TR("Remover"))) remove = i;
        }
        if (open) {
            *changed |= ui_prop_text(TR("Nome"), m->name, sizeof m->name);
            *edited |= ui_prop_edited();
            for (int k = 0; k < HAIR_MOD_PARAMS; k++) {
                const ModParam* p = &k_mod_params[m->type][k];
                if (!p->label) continue;
                if (p->toggle) {
                    bool on = m->p[k] > 0.5f;
                    if (ui_prop_check(TR(p->label), &on)) {
                        m->p[k] = on ? 1.0f : 0.0f;
                        *changed = true;
                    }
                } else {
                    *changed |= ui_prop_float(TR(p->label), &m->p[k], p->speed, p->lo, p->hi, p->fmt);
                }
                *edited |= ui_prop_edited();
            }
        }
        ui_panel_end(); // also when closed (it pops the panel's ID)
        igPopID();
    }
    if (move_index >= 0) {
        hair_move_mod(h, move_index, move);
        *changed = *edited = true;
    }
    if (remove >= 0) {
        hair_remove_mod(h, remove);
        *changed = *edited = true;
    }
}

void ui_hair_data_tab(App* app, Object* o) {
    Scene* s = &app->scene;
    Hair* h = object_hair(s, o);
    if (!h) return;
    bool changed = false, edited = false, shapes = false;
    const HairChildren* ch = hair_runtime_children(h->rt);
    igSeparatorText(TR("Hair"));
    igText(TR("Guias: %u   Pontos: %u"), h->guides.count, h->guides.pt_count);
    if (ch) {
        if (h->kind == HAIR_INSTANCES) igText(TR("Instâncias: %u   (tabela em %.1f ms)"), ch->count, ch->build_ms);
        else igText(TR("Fios gerados: %u   (tabela em %.1f ms)"), ch->count, ch->build_ms);
        if (ch->wanted > 0.0) {
            igTextColored((ImVec4){ 1.0f, 0.7f, 0.2f, 1.0f }, TR("A densidade pedia %.0f milhões de raízes: limitado."), ch->wanted * 1e-6);
            ui_tooltip(TR("A densidade vezes a área da superfície passa do teto (16 vezes o que os triângulos típicos da malha dão, no máximo 50 milhões). Confira se a malha tem um vértice muito longe ou baixe a densidade."), -1);
        }
    }
    const HairDevice* hd = &app->renderer.hair;
    if (hd->ok) igTextDisabled(TR("Viewport: %llu fios, %llu instâncias desenhados"), (unsigned long long)hd->drawn_strands,
                               (unsigned long long)hd->drawn_inst);
    if (ui_panel_begin("hair_surface", TR("Superfície"), true, NULL)) {
        if (mesh_combo(app, TR("Objeto"), h->surface, sizeof h->surface, NULL)) changed = edited = true;
        if (hair_surface_object(s, h) < 0) igTextColored(V4(0.9f, 0.6f, 0.2f, 1.0f), "%s", TR("Sem superfície: escolha uma malha"));
        if (ui_button(TR("Fixar guias de novo"), ICON_NONE, -1)) app_hair_reattach(app);
        ui_tooltip(TR("Prende cada guia ao ponto mais próximo da superfície (depois de editar a malha)"), -1);
        int kind = h->kind;
        const char* kinds[2] = { TR("Fios"), TR("Objetos (espalhar)") };
        if (ui_prop_combo(TR("Gerar"), &kind, kinds, 2)) {
            h->kind = (uint8_t)kind;
            changed = true;
        }
        edited |= ui_prop_edited();
    }
    ui_panel_end(); // also when closed (it pops the panel's ID)
    if (ui_panel_begin("hair_dist", TR("Distribuição"), true, NULL)) {
        int mode = h->dist_mode;
        const char* modes[2] = { TR("Quantidade"), TR("Densidade") };
        if (ui_prop_combo(TR("Modo"), &mode, modes, 2)) {
            h->dist_mode = (uint8_t)mode;
            changed = true;
        }
        edited |= ui_prop_edited();
        if (h->dist_mode == HAIR_DIST_COUNT) changed |= ui_prop_int(TR("Quantidade"), &h->count, 100.0f, 0, 50000000, "%d");
        else changed |= ui_prop_float(TR("Densidade"), &h->density, 10.0f, 0.0f, 1e8f, TR("%.0f /m²"));
        edited |= ui_prop_edited();
        changed |= ui_prop_float(TR("Distância mínima"), &h->min_dist, 0.0005f, 0.0f, 10.0f, "%.4f m");
        ui_tooltip(TR("Poisson disk: nenhuma raiz mais perto que isso de outra (0: aleatório)"), -1);
        edited |= ui_prop_edited();
        changed |= ui_prop_int(TR("Semente"), &h->seed, 0.2f, 0, 1000000, "%d");
        edited |= ui_prop_edited();
        // density masks: a vertex group of the surface, an image read at its UVs
        int si = hair_surface_object(s, h);
        const Mesh* sm = si >= 0 ? &s->meshes[s->objects[si].mesh] : NULL;
        ui_prop_label(TR("Grupo de vértices"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##dgroup", h->density_group[0] ? h->density_group : TR("(nenhum)"), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), !h->density_group[0], 0, V2(0, 0))) {
                h->density_group[0] = '\0';
                changed = edited = true;
            }
            for (int g = 0; sm && g < sm->vgroup_count; g++)
                if (igSelectable_Bool(sm->vgroups[g].name, strcmp(sm->vgroups[g].name, h->density_group) == 0, 0, V2(0, 0))) {
                    snprintf(h->density_group, sizeof h->density_group, "%s", sm->vgroups[g].name);
                    changed = edited = true;
                }
            igEndCombo();
        }
        ui_prop_label(TR("Imagem"));
        float bw = igGetFrameHeight();
        igSetNextItemWidth(-bw - 4.0f * ui_s());
        if (igInputText("##dimage", h->density_image, sizeof h->density_image, 0, NULL, NULL)) changed = true;
        if (igIsItemDeactivatedAfterEdit()) edited = true;
        igSameLine(0.0f, 4.0f * ui_s());
        if (igButton("...##dimgbrowse", V2(bw, 0))) {
            char path[TL_HAIR_PATH_LEN] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), path, sizeof path)) {
                snprintf(h->density_image, sizeof h->density_image, "%s", path);
                changed = edited = true;
            }
        }
        ui_tooltip(TR("O vermelho da imagem nas UVs da superfície multiplica a densidade"), -1);
        changed |= ui_prop_check(TR("Inverter máscara"), &h->density_invert);
        edited |= ui_prop_edited();
    }
    ui_panel_end(); // also when closed (it pops the panel's ID)
    if (h->kind == HAIR_STRANDS) {
        if (ui_panel_begin("hair_strands", TR("Fios"), true, NULL)) {
            changed |= ui_prop_check(TR("Gerar filhos"), &h->children);
            ui_tooltip(TR("Desligado: as guias são o hair (sem interpolação nem modificadores)"), -1);
            edited |= ui_prop_edited();
            float rr = h->radius_root * 1000.0f, rt = h->radius_tip * 1000.0f;
            if (ui_prop_float(TR("Raio na raiz"), &rr, 0.01f, 0.0f, 1000.0f, "%.3f mm")) h->radius_root = rr * 0.001f, changed = true;
            edited |= ui_prop_edited();
            if (ui_prop_float(TR("Raio na ponta"), &rt, 0.01f, 0.0f, 1000.0f, "%.3f mm")) h->radius_tip = rt * 0.001f, changed = true;
            edited |= ui_prop_edited();
            ui_next_limits(UI_HARD_RANGE); // the strands' arrays
            changed |= ui_prop_int(TR("Segmentos (viewport)"), &h->segments_view, 0.1f, 1, HAIR_MAX_SEGMENTS, "%d");
            edited |= ui_prop_edited();
            ui_next_limits(UI_HARD_RANGE); // the strands' arrays
            changed |= ui_prop_int(TR("Segmentos (render)"), &h->segments_render, 0.1f, 1, HAIR_MAX_SEGMENTS, "%d");
            edited |= ui_prop_edited();
            float pct = h->display_fraction * 100.0f;
            ui_next_limits(UI_HARD_RANGE); // a percentage
            if (ui_prop_float(TR("Exibir na viewport"), &pct, 0.5f, 0.0f, 100.0f, "%.1f %%")) h->display_fraction = pct * 0.01f, changed = true;
            ui_tooltip(TR("A parte dos fios desenhada na viewport (o render usa todos)"), -1);
            edited |= ui_prop_edited();
            changed |= ui_prop_check(TR("Nível de detalhe"), &h->lod);
            ui_tooltip(TR("Menos segmentos e fios quando o hair fica pequeno na tela"), -1);
            edited |= ui_prop_edited();
            changed |= ui_prop_check(TR("Mostrar guias"), &h->show_guides);
            edited |= ui_prop_edited();
            if (ui_prop_color(TR("Cor"), h->color)) {
                o->color[0] = h->color[0], o->color[1] = h->color[1], o->color[2] = h->color[2];
                changed = true;
            }
            edited |= ui_prop_edited();
            int mm = h->mat_mode;
            const char* mats[3] = { TR("Próprio"), TR("Da superfície"), TR("Cor da superfície") };
            if (ui_prop_combo(TR("Material do hair"), &mm, mats, 3)) {
                h->mat_mode = (uint8_t)mm;
                changed = true;
            }
            ui_tooltip(TR("Próprio: o material do slot do hair. Da superfície: cada fio usa o material da face onde nasce. "
                          "Cor da superfície: o material do hair com a cor da superfície na raiz (Hair Info > Cor da superfície)"),
                       -1);
            edited |= ui_prop_edited();
        }
        ui_panel_end(); // also when closed (it pops the panel's ID)
        if (ui_panel_begin("hair_guides", TR("Guias"), false, NULL)) {
            static int grow_count = 100, grow_points = 8;
            static float grow_len = 0.1f;
            ui_prop_int(TR("Quantidade"), &grow_count, 1.0f, 1, 100000, "%d");
            ui_prop_float(TR("Comprimento"), &grow_len, 0.005f, 0.001f, 100.0f, "%.3f m");
            ui_prop_int(TR("Pontos do fio"), &grow_points, 0.1f, 2, 64, "%d");
            if (ui_button(TR("Crescer guias"), ICON_HB_ADD, -1)) app_hair_grow(app, grow_count, grow_len, grow_points);
            ui_tooltip(TR("Novas guias ao longo das normais, em pontos aleatórios da superfície"), -1);
            if (ui_button(TR("Apagar guias"), ICON_TRASH, -1)) app_hair_clear_guides(app);
        }
        ui_panel_end(); // also when closed (it pops the panel's ID)
        if (ui_panel_begin("hair_mods", TR("Modificadores de hair"), true, NULL)) {
            mods_panel(h, &changed, &edited);
        }
        ui_panel_end(); // also when closed (it pops the panel's ID)
    } else {
        if (ui_panel_begin("hair_inst", TR("Objetos espalhados"), true, NULL)) {
            // from a collection (its meshes, in order) or a list of objects
            ui_prop_label(TR("Coleção"));
            igSetNextItemWidth(-1.0f);
            if (igBeginCombo("##hcoll", h->inst_collection[0] ? h->inst_collection : TR("(nenhuma)"), 0)) {
                if (igSelectable_Bool(TR("(nenhuma)"), !h->inst_collection[0], 0, V2(0, 0)) && h->inst_collection[0]) {
                    h->inst_collection[0] = '\0';
                    h->inst_count = 0;
                    changed = edited = true;
                }
                for (int c = 1; c < app->scene.colls.count; c++) {
                    const char* nm = scene_coll_name(&app->scene, c);
                    igPushID_Int(c);
                    if (igSelectable_Bool(nm, !strcmp(nm, h->inst_collection), 0, V2(0, 0)) && strcmp(nm, h->inst_collection)) {
                        snprintf(h->inst_collection, TL_HAIR_NAME_LEN, "%s", nm);
                        changed = edited = true;
                    }
                    igPopID();
                }
                igEndCombo();
            }
            if (h->inst_collection[0]) {
                int pick = h->inst_pick;
                const char* picks[2] = { TR("Aleatório"), TR("Por peso") };
                if (ui_prop_combo(TR("Escolha"), &pick, picks, 2)) h->inst_pick = (uint8_t)pick, changed = edited = true;
                if (h->inst_count == 0) igTextDisabled("%s", TR("A coleção não tem malhas."));
                for (int k = 0; k < h->inst_count; k++) {
                    igPushID_Int(k);
                    if (h->inst_pick == HAIR_PICK_WEIGHTED) {
                        changed |= ui_prop_float(h->inst_objects[k], &h->inst_weight[k], 0.01f, 0.0f, 1000.0f, "%.2f");
                        edited |= ui_prop_edited();
                    } else {
                        igBulletText("%s", h->inst_objects[k]);
                    }
                    igPopID();
                }
            }
            int remove = -1;
            for (int k = 0; k < h->inst_count && !h->inst_collection[0]; k++) {
                igPushID_Int(k);
                char label[32];
                snprintf(label, sizeof label, TR("Objeto %d"), k + 1);
                if (mesh_combo(app, label, h->inst_objects[k], TL_HAIR_NAME_LEN, NULL)) changed = edited = true;
                igSameLine(0.0f, 2.0f * ui_s());
                if (ui_icon_button("##rmo", ICON_CLOSE, false, TR("Remover"))) remove = k;
                igPopID();
            }
            if (remove >= 0) {
                for (int k = remove; k + 1 < h->inst_count; k++) memcpy(h->inst_objects[k], h->inst_objects[k + 1], TL_HAIR_NAME_LEN);
                h->inst_count--;
                changed = edited = true;
            }
            if (!h->inst_collection[0] && h->inst_count < HAIR_MAX_INSTANCE_OBJECTS && ui_button(TR("Adicionar objeto"), ICON_ADD, -1)) {
                h->inst_objects[h->inst_count++][0] = '\0';
                changed = edited = true;
            }
            changed |= ui_prop_float(TR("Escala"), &h->inst_scale, 0.005f, 0.0f, 1000.0f, "%.3f");
            edited |= ui_prop_edited();
            changed |= ui_prop_float(TR("Escala aleatória"), &h->inst_scale_random, 0.01f, 0.0f, 1.0f, "%.3f");
            edited |= ui_prop_edited();
            float deg = TL_RAD2DEG(h->inst_rot_random);
            if (ui_prop_float(TR("Inclinação aleatória"), &deg, 0.5f, 0.0f, 180.0f, "%.1f°")) h->inst_rot_random = TL_DEG2RAD(deg), changed = true;
            edited |= ui_prop_edited();
            changed |= ui_prop_check(TR("Alinhar à normal"), &h->inst_align);
            edited |= ui_prop_edited();
            changed |= ui_prop_check(TR("Giro aleatório"), &h->inst_spin);
            edited |= ui_prop_edited();
            float pct = h->display_fraction * 100.0f;
            ui_next_limits(UI_HARD_RANGE); // a percentage
            if (ui_prop_float(TR("Exibir na viewport"), &pct, 0.5f, 0.0f, 100.0f, "%.1f %%")) h->display_fraction = pct * 0.01f, changed = true;
            edited |= ui_prop_edited();
        }
        ui_panel_end(); // also when closed
    }
    bool dyn_was = h->dyn.on;
    if (ui_panel_begin("hair_dyn", TR("Dinâmica"), false, &h->dyn.on)) {
        HairDynamics* d = &h->dyn;
        const HairSolver* cur = hair_solver_find(d->solver);
        ui_prop_label(TR("Solver"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##solver", cur ? TR(cur->label) : d->solver, 0)) {
            for (int i = 0; i < hair_solver_count(); i++) {
                const HairSolver* so = hair_solver_at(i);
                if (igSelectable_Bool(TR(so->label), so == cur, 0, V2(0, 0))) {
                    snprintf(d->solver, sizeof d->solver, "%s", so->name);
                    edited = true;
                }
            }
            igEndCombo();
        }
        bool realistic = cur && cur->frame;
        if (d->baked) igTextDisabled("%s", TR("Bake feito: os ajustes estão travados até liberar o bake."));
        igBeginDisabled(d->baked);
        ui_prop_float(TR("Rigidez"), &d->stiffness, 0.005f, 0.0f, 1.0f, "%.3f");
        if (realistic) ui_tooltip(TR("Quanto o cabelo volta à forma de repouso (forte na raiz)"), -1);
        edited |= ui_prop_edited();
        ui_prop_float(TR("Amortecimento"), &d->damping, 0.005f, 0.0f, 1.0f, "%.3f");
        edited |= ui_prop_edited();
        ui_prop_float(TR("Gravidade"), &d->gravity, 0.01f, -10.0f, 10.0f, "%.2f");
        edited |= ui_prop_edited();
        ui_prop_int(TR("Iterações"), &d->iterations, 0.1f, 1, 50, "%d");
        edited |= ui_prop_edited();
        ui_prop_int(TR("Subpassos"), &d->substeps, 0.1f, 1, 32, "%d");
        edited |= ui_prop_edited();
        if (cur && cur->world_space) { // the strand and the realistic solvers
            ui_prop_float(TR("Flexão"), &d->bend, 0.005f, 0.0f, 1.0f, "%.3f");
            ui_tooltip(TR("Quanto cada segmento mantém o ângulo com o anterior (0: fio solto)"), -1);
            edited |= ui_prop_edited();
            if (realistic) {
                float tp = d->tip_stiffness * 100.0f;
                if (ui_prop_float(TR("Rigidez na ponta"), &tp, 0.5f, 0.0f, 100.0f, "%.0f %%")) d->tip_stiffness = tp * 0.01f;
                ui_tooltip(TR("A rigidez da forma e da flexão na ponta, em relação à da raiz"), -1);
                edited |= ui_prop_edited();
            }
            ui_prop_float(TR("Inércia"), &d->inertia, 0.005f, 0.0f, 1.0f, "%.3f");
            ui_tooltip(TR("1: o cabelo atrasa e balança quando o objeto se move; 0: acompanha o objeto rígido"), -1);
            edited |= ui_prop_edited();
            float st = d->stretch * 100.0f;
            if (ui_prop_float(TR("Esticamento máx."), &st, 0.1f, 0.0f, 100.0f, "%.1f %%")) d->stretch = st * 0.01f;
            edited |= ui_prop_edited();
            if (realistic) {
                ui_prop_float(TR("Atrito entre fios"), &d->friction, 0.005f, 0.0f, 1.0f, "%.3f");
                ui_tooltip(TR("Os fios vizinhos se movem juntos (a velocidade puxada para a dos vizinhos, numa grade)"), -1);
                edited |= ui_prop_edited();
                ui_prop_float(TR("Volume"), &d->volume, 0.005f, 0.0f, 1.0f, "%.3f");
                ui_tooltip(TR("Os fios não se amontoam: onde a densidade passa da média eles se afastam"), -1);
                edited |= ui_prop_edited();
                ui_prop_float(TR("Resistência do ar"), &d->air, 0.005f, 0.0f, 1.0f, "%.3f");
                edited |= ui_prop_edited();
            }
            ui_prop_check(TR("Colidir com a superfície"), &d->collide_surface);
            edited |= ui_prop_edited();
            if (d->collide_surface) {
                float cd = d->collide_distance * 1000.0f;
                if (ui_prop_float(TR("Distância da superfície"), &cd, 0.05f, 0.0f, 1000.0f, "%.2f mm")) d->collide_distance = cd * 0.001f;
                edited |= ui_prop_edited();
                if (realistic) {
                    ui_prop_float(TR("Atrito na superfície"), &d->surface_friction, 0.005f, 0.0f, 1.0f, "%.3f");
                    edited |= ui_prop_edited();
                }
            }
            if (realistic) {
                ui_prop_check(TR("Simular na GPU"), &d->gpu);
                edited |= ui_prop_edited();
            }
        }
        igEndDisabled();
        HairSim** simp = hair_runtime_sim(h->rt);
        HairSim* sim = simp ? *simp : NULL;
        size_t mb = (hair_sim_cache_bytes(sim) + 512u * 1024u) / (1024u * 1024u);
        double ms = 0.0;
        const char* dev = hair_sim_device(sim, &ms);
        if (dev) igTextDisabled(TR("Último quadro: %.2f ms (%s), %u guias"), ms, TR(dev), h->guides.count);
        igTextDisabled(TR("Cache: %d quadros (%d MB)"), hair_sim_cached_frames(sim), (int)mb);
        // The bake (memory or disk) and the cache
        if (realistic || (cur && cur->state_size)) {
            igBeginDisabled(d->baked);
            ui_prop_check(TR("Bake em disco"), &d->bake_disk);
            edited |= ui_prop_edited();
            igEndDisabled();
            if (d->bake_disk) {
                char dir[300];
                hair_bake_dir(&app->scene, (int)(o - app->scene.objects), dir, sizeof dir);
                igTextDisabled("%s", dir);
            }
            float w = (igGetContentRegionAvail().x - 4.0f * ui_s()) * 0.5f;
            if (!d->baked) {
                if (ui_button(TR("Bake"), ICON_NONE, w)) app_hair_bake(app, (int)(o - app->scene.objects));
            } else if (ui_button(TR("Liberar bake"), ICON_NONE, w)) {
                app_hair_free_bake(app, (int)(o - app->scene.objects));
            }
            igSameLine(0.0f, 4.0f * ui_s());
            igBeginDisabled(d->baked || !sim || !hair_sim_cached_frames(sim));
            if (ui_button(TR("Limpar cache"), ICON_NONE, w) && sim) {
                hair_sim_cache_clear(sim);
                sim->from_start = false;
            }
            igEndDisabled();
        }
        igTextDisabled("%s", TR("Simula as guias a cada quadro; pular na linha do tempo ou renderizar a sequência dá o mesmo "
                                "resultado que tocar (o cache guarda os quadros)."));
    }
    ui_panel_end(); // also when closed (it pops the panel's ID)
    if (h->dyn.on != dyn_was) edited = true;
    if (changed) {
        if (shapes) hair_shapes_changed(h);
        else hair_changed(h);
        app_evaluate(app);
    }
    if (edited) undo_push(app, N_("Propriedades do hair"));
}

// --- Sculpt Mode -----------------------------------------------------------------------------------------------------

void ui_hair_header(App* app) {
    float sc = app->ui_scale;
    HairBrush* cur = app_hair_brush(app);
    igSameLine(0.0f, 10.0f * sc);
    for (int t = 0; t < HBRUSH_COUNT; t++) {
        igPushID_Int(t);
        if (ui_icon_button("##hb", k_brush_icons[t], app->hair_brush == t, NULL)) app->hair_brush = t;
        ui_tooltip(TR(hair_brush_name(t)), -1);
        igPopID();
        igSameLine(0.0f, 1.0f * sc);
    }
    cur = app_hair_brush(app);
    igSameLine(0.0f, 8.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    igDragFloat("##hradius", &cur->radius, 0.5f, 1.0f, 500.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
    ui_tooltip(TR("Raio do pincel"), KM_BRUSH_RADIUS);
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    ui_slider_float("##hstrength", &cur->strength, 0.0f, 1.0f, TR("Força %.3f"));
    ui_tooltip(TR("Força do pincel"), KM_BRUSH_STRENGTH);
    igSameLine(0.0f, 6.0f * sc);
    if (ui_icon_button("##hsym", ICON_MIRROR_X, app->hair_symmetry_x, NULL)) app->hair_symmetry_x = !app->hair_symmetry_x;
    ui_tooltip(TR("Simetria X: o pincel age também do outro lado"), -1);
    if (cur->type == HBRUSH_ADD || cur->type == HBRUSH_DENSITY) {
        igSameLine(0.0f, 8.0f * sc);
        igSetNextItemWidth(80.0f * sc);
        igDragInt("##hcount", &cur->add_count, 0.2f, 1, 1000, TR("Quantidade %d"), ImGuiSliderFlags_AlwaysClamp);
        if (cur->type == HBRUSH_DENSITY) {
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(110.0f * sc);
            igDragFloat("##hdist", &cur->density_dist, 0.0005f, 0.0001f, 10.0f, TR("Distância %.4f m"), ImGuiSliderFlags_AlwaysClamp);
            ui_tooltip(TR("Distância mínima entre as raízes (Ctrl: tira as próximas demais)"), -1);
        }
        igSameLine(0.0f, 6.0f * sc);
        igCheckbox(TR("Interpolar"), &cur->add_interpolate);
        ui_tooltip(TR("Comprimento, forma e pontos copiados das guias em volta"), -1);
        if (!cur->add_interpolate) {
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(100.0f * sc);
            igDragFloat("##hlen", &cur->add_length, 0.002f, 0.001f, 100.0f, TR("Comprimento %.3f m"), ImGuiSliderFlags_AlwaysClamp);
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(80.0f * sc);
            igDragInt("##hpts", &cur->add_points, 0.1f, 2, 64, TR("Pontos %d"), ImGuiSliderFlags_AlwaysClamp);
        }
    }
    if (cur->type == HBRUSH_GROW || cur->type == HBRUSH_PINCH || cur->type == HBRUSH_PUFF) {
        igSameLine(0.0f, 6.0f * sc);
        igTextDisabled("%s", TR("(Ctrl: inverte)"));
    }
}

// The brush circle (radius) and, inside, the strength, at the mouse (or where F started)
void ui_hair_viewport(App* app, ImDrawList* dl, bool active) {
    if (app->mode != MODE_SCULPT_CURVES || !active) return;
    ImGuiIO* io = igGetIO_Nil();
    View3D* v = &app->view;
    HairBrush* b = app_hair_brush(app);
    float sc = app->ui_scale;
    ImVec2_c c = app->brush_modal ? V2(app->brush_modal_x, io->MousePos.y) : io->MousePos;
    if (!app->brush_modal && !(view3d_contains(v, c.x, c.y) && app_view_mouse_free(app))) return;
    float r = b->radius * sc;
    ImU32 col = io->KeyCtrl ? COL32(120, 170, 255, 210) : COL32(255, 255, 255, 200);
    ImDrawList_AddCircle(dl, c, r, col, 64, 1.5f * sc);
    ImDrawList_AddCircle(dl, c, r * clampf(b->strength, 0.0f, 1.0f), COL32(255, 255, 255, 70), 64, 1.0f * sc);
    if (app->hair_symmetry_x) { // the mirrored brush's place: the surface point under the mouse, mirrored in the hair's X
        Object* o = app_mode_object(app);
        Hair* h = o ? object_hair(&app->scene, o) : NULL;
        const vec3* def = NULL;
        const Mesh* rest = h ? hair_rest_mesh(&app->scene, h, &def, NULL) : NULL;
        HairStrokeView sv = { v->viewproj, v->inv_viewproj, v->w, v->h, o ? object_matrix(o) : mat4_identity() };
        uint32_t tri;
        float bary[2];
        vec3 hit;
        if (rest && hair_surface_raycast(rest, def, &sv, c.x - v->x, c.y - v->y, &tri, bary, &hit)) {
            mat4 inv;
            if (mat4_inverse(sv.world, &inv)) {
                vec3 l = mat4_mul_point(inv, hit);
                l.x = -l.x;
                float mx, my;
                if (view3d_project(v, mat4_mul_point(sv.world, l), &mx, &my))
                    ImDrawList_AddCircle(dl, V2(mx, my), r, COL32(255, 255, 255, 90), 48, 1.0f * sc);
            }
        }
    }
}
