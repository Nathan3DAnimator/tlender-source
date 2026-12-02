// Burning and the wet layer in the UI (burn.h): the Physics tab's "Queimar" and "Camada molhada" buttons and panels (the
// same settings in the modifiers' panels), Add > Simulation > Queimar e molhar (paper burning, a log charring, with a
// fire domain) and Object > Quick Effects (Burn, Burn Like Paper, Wet Layer, Soaked).
#include "ui_burn.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "burn.h"
#include "modifier.h"
#include "modifier_types.h"
#include "smoke_presets.h"
#include "ui.h"

static void edited(App* app, const char* what) {
    if (ui_prop_edited()) undo_push(app, what);
}

static bool panel(const char* id, const char* label, bool open) {
    if (ui_panel_begin(id, label, open, NULL)) return true;
    ui_panel_end();
    return false;
}

static void name_combo(App* app, const char* label, char* name, int cap, int skip, bool objects, int object) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    igSetNextItemWidth(-1.0f);
    char id[96];
    snprintf(id, sizeof id, "##sfx_%s", label);
    bool changed = false;
    if (igBeginCombo(id, name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0)) && name[0]) {
            name[0] = 0;
            changed = true;
        }
        if (objects) {
            for (int i = 0; i < s->object_count; i++) {
                if (i == skip) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(s->objects[i].name, strcmp(name, s->objects[i].name) == 0, 0, V2(0, 0))) {
                    snprintf(name, (size_t)cap, "%s", s->objects[i].name);
                    changed = true;
                }
                igPopID();
            }
        } else { // the object's vertex groups
            const Object* o = object >= 0 ? &s->objects[object] : NULL;
            const Mesh* m = o && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
            for (int g = 0; m && g < m->vgroup_count; g++) {
                igPushID_Int(g);
                if (igSelectable_Bool(m->vgroups[g].name, strcmp(name, m->vgroups[g].name) == 0, 0, V2(0, 0))) {
                    snprintf(name, (size_t)cap, "%s", m->vgroups[g].name);
                    changed = true;
                }
                igPopID();
            }
        }
        igEndCombo();
    }
    if (changed) {
        mods_touch(s);
        undo_push(app, N_("Ajuste da queima"));
    }
}

static const char* const BURN_MODES[2] = { N_("Carbonizar"), N_("Consumir como papel") };

void ui_burn_settings(App* app, int object, BurnSettings* b) {
    Scene* s = &app->scene;
    const char* U = N_("Ajuste da queima");
    int mode = b->mode;
    const char* modes[2] = { TR(BURN_MODES[0]), TR(BURN_MODES[1]) };
    if (ui_prop_combo(TR("Modo"), &mode, modes, 2)) {
        b->mode = (uint8_t)mode;
        undo_push(app, U);
    }
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Carbonizar: a parte queimada fica preta e mantém a forma. Consumir: uma borda incandescente come o objeto como papel até sumir."));
    ui_prop_float(TR("Velocidade"), &b->speed, 0.002f, 0.0005f, 10.0f, "%.3f m/s");
    edited(app, U);
    ui_prop_slider_float(TR("Subida"), &b->upward, 0.0f, 1.0f, "%.2f");
    edited(app, U);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O fogo sobe mais rápido do que desce"));
    ui_prop_float(TR("Combustível"), &b->fuel, 0.05f, 0.05f, 600.0f, "%.2f s");
    edited(app, U);
    ui_prop_float(TR("Largura da brasa"), &b->ember_width, 0.001f, 0.0005f, 2.0f, "%.3f m");
    edited(app, U);
    ui_prop_slider_float(TR("Ruído"), &b->noise, 0.0f, 1.0f, "%.2f");
    edited(app, U);
    ui_prop_float(TR("Escala do ruído"), &b->noise_scale, 0.005f, 0.001f, 100.0f, "%.3f m");
    edited(app, U);
    if (b->mode == BURN_MODE_CONSUME) {
        ui_prop_float(TR("Atraso para consumir"), &b->consume_delay, 0.02f, 0.01f, 100.0f, "%.2f s");
        edited(app, U);
        ui_prop_float(TR("Enrolar"), &b->curl, 0.001f, 0.0f, 1.0f, "%.3f m");
        edited(app, U);
        ui_prop_check(TR("Remover as faces consumidas"), &b->remove_faces);
        edited(app, U);
    }
    if (panel("burn_ignite", TR("Ignição"), true)) {
        bool v;
        v = (b->sources & BURN_SRC_OBJECT) != 0;
        if (ui_prop_check(TR("Perto de um objeto"), &v)) b->sources = (uint8_t)(v ? b->sources | BURN_SRC_OBJECT : b->sources & ~BURN_SRC_OBJECT);
        edited(app, U);
        if (b->sources & BURN_SRC_OBJECT) {
            name_combo(app, TR("Objeto"), b->ignite_object, (int)sizeof b->ignite_object, object, true, object);
            ui_prop_float(TR("Raio"), &b->ignite_radius, 0.005f, 0.001f, 100.0f, "%.3f m");
            edited(app, U);
        }
        v = (b->sources & BURN_SRC_GROUP) != 0;
        if (ui_prop_check(TR("Grupo de vértices"), &v)) b->sources = (uint8_t)(v ? b->sources | BURN_SRC_GROUP : b->sources & ~BURN_SRC_GROUP);
        edited(app, U);
        if (b->sources & BURN_SRC_GROUP) name_combo(app, TR("Grupo"), b->ignite_group, (int)sizeof b->ignite_group, -1, false, object);
        v = (b->sources & BURN_SRC_FIRE) != 0;
        if (ui_prop_check(TR("Chamas das simulações de fogo"), &v)) b->sources = (uint8_t)(v ? b->sources | BURN_SRC_FIRE : b->sources & ~BURN_SRC_FIRE);
        edited(app, U);
        if (b->sources & BURN_SRC_FIRE) {
            ui_prop_slider_float(TR("Limiar da chama"), &b->fire_threshold, 0.0f, 2.0f, "%.2f");
            edited(app, U);
        }
        v = (b->sources & BURN_SRC_SPREAD) != 0;
        if (ui_prop_check(TR("Brasas de outros objetos"), &v)) b->sources = (uint8_t)(v ? b->sources | BURN_SRC_SPREAD : b->sources & ~BURN_SRC_SPREAD);
        edited(app, U);
        if (b->sources & BURN_SRC_SPREAD) {
            ui_prop_float(TR("Distância para pegar fogo"), &b->catch_distance, 0.002f, 0.0f, 10.0f, "%.3f m");
            edited(app, U);
        }
        name_combo(app, TR("Grupo do combustível"), b->fuel_group, (int)sizeof b->fuel_group, -1, false, object);
        ui_prop_slider_float(TR("Resistência da umidade"), &b->wet_resist, 0.0f, 1.0f, "%.2f");
        edited(app, U);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("O que está molhado (o atributo de umidade) queima devagar ou não queima"));
        ui_panel_end();
    }
    if (panel("burn_look", TR("Aparência"), true)) {
        ui_prop_check(TR("Camada queimada nos materiais"), &b->layer);
        edited(app, U);
        if (ui_prop_color(TR("Cor do carvão"), b->char_color)) undo_push(app, U);
        if (ui_prop_color(TR("Cor do chamuscado"), b->scorch_color)) undo_push(app, U);
        ui_prop_float(TR("Temperatura da brasa"), &b->ember_temperature, 10.0f, 600.0f, 12000.0f, "%.0f K");
        edited(app, U);
        ui_prop_float(TR("Intensidade da brasa"), &b->ember_strength, 0.1f, 0.0f, 10000.0f, "%.1f");
        edited(app, U);
        ui_prop_slider_float(TR("Ruído da borda"), &b->edge_noise, 0.0f, 1.0f, "%.2f");
        edited(app, U);
        ui_panel_end();
    }
    if (panel("burn_fire", TR("Fogo e fumaça"), false)) {
        ui_prop_check(TR("Alimentar o fogo"), &b->emit_fire);
        edited(app, U);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("A frente que queima emite combustível, calor e chama nos domínios de fumaça"));
        if (b->emit_fire) {
            ui_prop_float(TR("Quantidade"), &b->fire_amount, 0.02f, 0.0f, 50.0f, "%.2f");
            edited(app, U);
        }
        if (ui_button(TR("Domínio de fogo em volta"), ICON_SIM_FIRE, 0.0f)) {
            int objs[1] = { object };
            bool emit = s->objects[object].smoke.emit;
            int d = smoke_quick_effect(s, SMOKE_KIND_FIRE, objs, 1);
            s->objects[object].smoke.emit = emit; // the front emits, not the whole surface
            if (d >= 0) undo_push(app, N_("Domínio de fogo"));
        }
        ui_panel_end();
    }
    if (panel("burn_cache", TR("Tempo"), false)) {
        ui_prop_int(TR("Início"), &b->frame_start, 1.0f, -100000, 100000, "%d");
        edited(app, U);
        ui_prop_int(TR("Fim"), &b->frame_end, 1.0f, -100000, 100000, "%d");
        edited(app, U);
        BurnStats st;
        if (burn_stats(s, object, &st))
            igTextDisabled(TR("%d de %d vértices acesos, %d queimando, %d consumidos (%.2f ms)"), st.ignited, st.verts, st.burning,
                           st.consumed, st.ms);
        if (ui_button(TR("Recomeçar"), ICON_LOOP, 0.0f)) burn_reset(s, object);
        ui_panel_end();
    }
}

void ui_wetlayer_settings(App* app, int object, WetLayerSettings* w) {
    Scene* s = &app->scene;
    (void)object;
    const char* U = N_("Ajuste da camada molhada");
    // the wet material: any scene material, or the built-in water film
    ui_prop_label(TR("Material molhado"));
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##wetmat", w->material[0] ? w->material : TR("(película de água)"), 0)) {
        if (igSelectable_Bool(TR("(película de água)"), !w->material[0], 0, V2(0, 0))) {
            w->material[0] = 0;
            undo_push(app, U);
        }
        for (int i = 0; i < s->material_count; i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->materials[i].name, strcmp(w->material, s->materials[i].name) == 0, 0, V2(0, 0))) {
                snprintf(w->material, sizeof w->material, "%s", s->materials[i].name);
                undo_push(app, U);
            }
            igPopID();
        }
        igEndCombo();
    }
    if (ui_prop_text(TR("Atributo"), w->attribute, (int)sizeof w->attribute)) undo_push(app, U);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("De onde vem a umidade: \"wetness\" é o que os líquidos gravam"));
    ui_prop_float(TR("Intensidade"), &w->strength, 0.02f, 0.0f, 10.0f, "%.2f");
    edited(app, U);
    ui_prop_slider_float(TR("Molhado em tudo"), &w->amount, 0.0f, 1.0f, "%.2f");
    edited(app, U);
    ui_prop_float(TR("Tempo para secar"), &w->dry_time, 0.1f, 0.0f, 3600.0f, "%.1f s");
    edited(app, U);
    if (!w->material[0]) {
        ui_prop_slider_float(TR("Escurecer"), &w->darken, 0.0f, 1.0f, "%.2f");
        edited(app, U);
        ui_prop_slider_float(TR("Rugosidade"), &w->roughness, 0.0f, 1.0f, "%.2f");
        edited(app, U);
        if (ui_prop_color(TR("Tonalidade"), w->tint)) undo_push(app, U);
    }
    ui_prop_slider_float(TR("Borda"), &w->edge, 0.0f, 1.0f, "%.2f");
    edited(app, U);
    ui_prop_slider_float(TR("Ruído"), &w->noise, 0.0f, 1.0f, "%.2f");
    edited(app, U);
    ui_prop_float(TR("Escala do ruído"), &w->noise_scale, 0.1f, 0.0f, 1000.0f, "%.1f");
    edited(app, U);
}

// --- The Physics tab ---------------------------------------------------------------------------------------------------

static bool p_available(App* app, int object) { return app->scene.objects[object].type == OBJ_MESH; }
static Modifier* find_mod(App* app, int object, int type) {
    int k = mods_find(&app->scene, object, type);
    return k >= 0 ? &app->scene.mods.items[k] : NULL;
}
static bool burn_enabled(App* app, int object) { return find_mod(app, object, MOD_BURN) != NULL; }
static bool wet_enabled(App* app, int object) { return find_mod(app, object, MOD_WET_LAYER) != NULL; }
static void toggle_type(App* app, int object, int type, const char* add, const char* rem) {
    Scene* s = &app->scene;
    int k = mods_find(s, object, type);
    if (k >= 0) {
        mods_remove(s, k);
        undo_push(app, rem);
        return;
    }
    if ((type == MOD_BURN ? burn_quick(s, object, BURN_MODE_CHAR) : wetlayer_add(s, object)) >= 0) undo_push(app, add);
}
static void burn_toggle(App* app, int object) { toggle_type(app, object, MOD_BURN, N_("Adicionar queima"), N_("Remover queima")); }
static void wet_toggle(App* app, int object) {
    toggle_type(app, object, MOD_WET_LAYER, N_("Adicionar camada molhada"), N_("Remover camada molhada"));
}
static void burn_draw(App* app, int object) {
    Modifier* md = find_mod(app, object, MOD_BURN);
    if (!md) return;
    if (ui_panel_begin("burn", TR("Queimar"), true, NULL)) ui_burn_settings(app, object, &md->burn);
    ui_panel_end();
}
static void wet_draw(App* app, int object) {
    Modifier* md = find_mod(app, object, MOD_WET_LAYER);
    if (!md) return;
    if (ui_panel_begin("wetlayer", TR("Camada molhada"), true, NULL)) ui_wetlayer_settings(app, object, &md->wet);
    ui_panel_end();
}

// --- Presets -----------------------------------------------------------------------------------------------------------

enum { PR_PAPER, PR_LOG, PR_QUICK_BURN, PR_QUICK_PAPER, PR_QUICK_WET, PR_QUICK_SOAKED, PR_COUNT };

static void fire_domain(Scene* s, int object) {
    int objs[1] = { object };
    bool emit = s->objects[object].smoke.emit;
    smoke_quick_effect(s, SMOKE_KIND_FIRE, objs, 1);
    s->objects[object].smoke.emit = emit;
}

static void preset_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    if (p->index >= PR_QUICK_BURN) { // the selected meshes
        int n = 0;
        for (int i = 0; i < s->object_count; i++) {
            if (!s->objects[i].selected || s->objects[i].type != OBJ_MESH) continue;
            if (p->index == PR_QUICK_BURN || p->index == PR_QUICK_PAPER) {
                if (mods_find(s, i, MOD_BURN) >= 0) continue;
                n += burn_quick(s, i, p->index == PR_QUICK_PAPER ? BURN_MODE_CONSUME : BURN_MODE_CHAR) >= 0;
            } else {
                int k = wetlayer_add(s, i);
                if (k >= 0 && p->index == PR_QUICK_SOAKED) s->mods.items[k].wet.amount = 1.0f;
                n += k >= 0;
            }
        }
        if (n) undo_push(app, p->name);
        else app_set_status(app, TR("Selecione uma malha"));
        return;
    }
    vec3 size, at = app_sim_preset_anchor(app, &size);
    int o = p->index == PR_PAPER ? burn_preset_paper(s, at) : burn_preset_log(s, at);
    if (o < 0) {
        app_set_status(app, TR("Memória insuficiente para o objeto"));
        return;
    }
    fire_domain(s, o);
    scene_select_only(s, o);
    undo_push(app, p->name);
}

void ui_burn_register(void) {
    SimPanel pb = { "burn", N_("Queimar"), ICON_BURN, 95, p_available, burn_enabled, burn_toggle, burn_draw };
    SimPanel pw = { "wetlayer", N_("Camada molhada"), ICON_WET_LAYER, 96, p_available, wet_enabled, wet_toggle, wet_draw };
    app_sim_panel_register(&pb);
    app_sim_panel_register(&pw);
    static const struct {
        const char* name;
        const char* hint;
        int icon;
        bool quick;
    } P[PR_COUNT] = {
        { N_("Papel queimando"), N_("Uma folha de papel em pé pega fogo no canto: a borda incandescente a come até sumir, com chamas"),
          ICON_BURN_PAPER, false },
        { N_("Tronco carbonizando"), N_("Um tronco deitado queima a partir de uma ponta e fica preto, com chamas"), ICON_BURN, false },
        { N_("Queimar"), N_("Os objetos selecionados pegam fogo por baixo e carbonizam"), ICON_BURN, true },
        { N_("Queimar como papel"), N_("Os objetos selecionados queimam como papel até sumir"), ICON_BURN_PAPER, true },
        { N_("Camada molhada"), N_("Os objetos selecionados ficam molhados onde um líquido toca e secam com o tempo"), ICON_WET_LAYER, true },
        { N_("Encharcar"), N_("Os objetos selecionados ficam molhados por inteiro (e secam com o tempo se a umidade cair)"),
          ICON_WET_LAYER, true },
    };
    for (int i = 0; i < PR_COUNT; i++) {
        SimPreset sp = { N_("Queimar e molhar"), P[i].name, P[i].hint, P[i].icon, P[i].quick, preset_apply, i };
        app_sim_preset_register(&sp);
    }
}
