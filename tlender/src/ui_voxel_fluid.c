// Voxel fluids in the UI (app_sim.h): the Physics tab's "Voxels" button and panels (Domain, Source, Obstacle),
// Add > Simulation > Voxels (voxel_fluid_presets.c) and Object > Quick Effects > Quick Voxel Liquid / Gas. Every change
// pushes an undo step and outdates the domain's cache (vox_touch).
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "modifier.h"
#include "tasks.h"
#include "ui.h"
#include "voxel_fluid.h"
#include "voxel_fluid_presets.h"

static void changed(App* app, int object) { vox_touch(&app->scene, object); }
static void edited(App* app, int object) {
    if (ui_prop_edited()) {
        undo_push(app, N_("Ajuste do fluido em voxels"));
        changed(app, object);
    }
}
static void f_float(App* app, int o, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    ui_prop_float(label, v, speed, lo, hi, fmt);
    edited(app, o);
}
static void f_slider(App* app, int o, const char* label, float* v, float lo, float hi, const char* fmt) {
    ui_prop_slider_float(label, v, lo, hi, fmt);
    edited(app, o);
}
static void f_int(App* app, int o, const char* label, int* v, float speed, int lo, int hi) {
    ui_prop_int(label, v, speed, lo, hi, "%d");
    edited(app, o);
}
static void f_check(App* app, int o, const char* label, bool* v) {
    if (ui_prop_check(label, v)) {
        undo_push(app, N_("Ajuste do fluido em voxels"));
        changed(app, o);
    }
}
static void f_combo(App* app, int o, const char* label, uint8_t* v, const char* const* names, int n) {
    const char* lab[8];
    for (int i = 0; i < n && i < 8; i++) lab[i] = TR(names[i]);
    int x = *v;
    if (ui_prop_combo(label, &x, lab, n)) {
        *v = (uint8_t)x;
        undo_push(app, N_("Ajuste do fluido em voxels"));
        changed(app, o);
    }
}
static void tip(const char* text) {
    if (igIsItemHovered(0)) igSetTooltip("%s", TR(text));
}

// ui_panel_begin wants its ui_panel_end also when closed
static bool panel(const char* id, const char* label, bool open) {
    if (ui_panel_begin(id, label, open, NULL)) return true;
    ui_panel_end();
    return false;
}

// --- the Physics tab button -----------------------------------------------------------------------------------------------
static bool available(App* app, int o) { return app->scene.objects[o].type == OBJ_MESH; }
static bool enabled(App* app, int o) { return vox_modifier_of(&app->scene, o) >= 0; }
static void toggle(App* app, int o) {
    Scene* s = &app->scene;
    if (vox_modifier_of(s, o) >= 0) {
        vox_remove(s, o);
        undo_push(app, N_("Remover fluido em voxels"));
        return;
    }
    // the first one of the scene is the domain (the block world), the next ones its sources
    vox_add(s, o, vox_domain_count(s) ? VOX_SOURCE : VOX_DOMAIN);
    undo_push(app, N_("Adicionar fluido em voxels"));
}

// --- bake -----------------------------------------------------------------------------------------------------------------
static void bake_now(App* app, void* user) {
    int o = (int)(intptr_t)user;
    char err[256] = "";
    if (vox_bake(&app->scene, o, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake dos voxels feito"));
    else app_set_status(app, TR("Bake falhou: %s"), err[0] ? TR(err) : TR("cancelado"));
}
static void bake_deferred(App* app, void* user) {
    int o = (int)(intptr_t)user;
    if (o < 0 || o >= app->scene.object_count) return;
    app_busy_run(app, N_("Bake dos voxels"), app->scene.objects[o].name, TASK_CANCELLABLE, bake_now, user);
}

// Ready-made rules for the liquid (Minecraft's water and lava, and the mass rule)
typedef struct VoxKind {
    const char* name;
    uint8_t rule;
    int reach, search;
    float rate;
    bool infinite;
} VoxKind;
static const VoxKind KINDS[] = {
    { N_("Água (Minecraft)"), VOX_RULE_LEVELS, 7, 4, 4.0f, true },
    { N_("Lava (Minecraft)"), VOX_RULE_LEVELS, 3, 2, 2.0f / 3.0f, false },
    { N_("Água por massa"), VOX_RULE_MASS, 7, 4, 12.0f, false },
};
#define KIND_COUNT ((int)(sizeof KINDS / sizeof KINDS[0]))

static void kind_menu(App* app, int o, VoxelFluidSettings* vs) {
    ui_prop_label(TR("Predefinição do líquido"));
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##voxkind", TR("Escolher..."), 0)) {
        for (int k = 0; k < KIND_COUNT; k++)
            if (igSelectable_Bool(TR(KINDS[k].name), false, 0, V2(0, 0))) {
                vs->liquid_rule = KINDS[k].rule;
                vs->liquid_reach = KINDS[k].reach;
                vs->liquid_search = KINDS[k].search;
                vs->liquid_rate = KINDS[k].rate;
                vs->infinite_sources = KINDS[k].infinite;
                undo_push(app, N_("Tipo de líquido"));
                changed(app, o);
            }
        igEndCombo();
    }
}

static void stats(App* app, int o) {
    VoxStats st;
    if (!vox_stats(&app->scene, o, &st)) {
        igTextDisabled("%s", TR("Toque a linha do tempo para simular"));
        return;
    }
    igTextDisabled(TR("Grade %d×%d×%d, blocos de %.3g m"), st.dims[0], st.dims[1], st.dims[2], (double)st.block);
    igTextDisabled(TR("%d blocos de líquido (%d fontes), %d de gás"), st.totals.liquid_blocks, st.totals.source_blocks, st.totals.gas_blocks);
    igTextDisabled(TR("Passo %.1f ms · malha %.1f ms · %d faces"), st.ms_step, st.ms_mesh, st.quads);
    igTextDisabled(TR("Cache: %d quadros, %.1f MB"), st.frames_cached, (double)st.memory / 1048576.0);
    if (st.baked) igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), "%s", TR("Bake feito: o fluido está congelado"));
}

static void domain_panels(App* app, int o, VoxelFluidSettings* vs) {
    float sc = app->ui_scale;
    if (panel("vox_domain", TR("Mundo de blocos"), true)) {
        f_float(app, o, TR("Tamanho do bloco"), &vs->block_size, 0.005f, 0.01f, 100.0f, "%.3f m");
        f_int(app, o, TR("Blocos no máximo"), &vs->max_blocks, 1.0f, 4, 1024);
        tip(N_("Blocos no lado maior do domínio, no máximo: um bloco menor que isso cresce"));
        f_check(app, o, TR("Toda malha é sólida"), &vs->collide_all);
        tip(N_("Toda malha visível dentro do domínio vira blocos sólidos (o mundo do Minecraft); desligado, só os obstáculos"));
        static const char* const SIDES[6] = { "-X", "+X", "-Y", "+Y", "-Z", "+Z" };
        ui_prop_label(TR("Paredes"));
        for (int b = 0; b < 6; b++) {
            if (b) igSameLine(0.0f, 2.0f * sc);
            bool on = (vs->borders >> b) & 1;
            char id[32];
            snprintf(id, sizeof id, "%s##voxwall%d", SIDES[b], b);
            if (igCheckbox(id, &on)) {
                vs->borders = (uint8_t)(on ? vs->borders | (1u << b) : vs->borders & ~(1u << b));
                undo_push(app, N_("Ajuste do fluido em voxels"));
                changed(app, o);
            }
        }
        ui_panel_end();
    }
    if (panel("vox_liquid", TR("Líquido"), true)) {
        static const char* const RULES[2] = { N_("Níveis (Minecraft)"), N_("Massa (enche por igual)") };
        kind_menu(app, o, vs);
        f_combo(app, o, TR("Regra"), &vs->liquid_rule, RULES, 2);
        f_float(app, o, TR("Atualizações por segundo"), &vs->liquid_rate, 0.05f, 0.0f, 240.0f, "%.2f");
        if (vs->liquid_rule == VOX_RULE_LEVELS) {
            ui_next_limits(UI_HARD_RANGE); // 3 bits of level
            f_int(app, o, TR("Alcance"), &vs->liquid_reach, 0.05f, 1, 7);
            tip(N_("Blocos que o líquido anda a partir da fonte no chão plano (água 7, lava 3)"));
            ui_next_limits(UI_HARD_RANGE);
            f_int(app, o, TR("Procura de descidas"), &vs->liquid_search, 0.05f, 0, 8);
            tip(N_("Até quantos blocos o líquido procura o buraco mais perto para onde correr (água 4, lava 2)"));
            f_check(app, o, TR("Fontes infinitas"), &vs->infinite_sources);
            tip(N_("Um bloco entre duas fontes, sobre o chão, vira fonte (a água infinita do Minecraft)"));
        } else {
            f_slider(app, o, TR("Escoamento"), &vs->liquid_flow, 0.0f, 1.0f, "%.2f");
        }
        ui_panel_end();
    }
    if (panel("vox_gas", TR("Gás"), true)) {
        f_float(app, o, TR("Atualizações por segundo"), &vs->gas_rate, 0.05f, 0.0f, 240.0f, "%.2f");
        f_slider(app, o, TR("Empuxo"), &vs->gas_buoyancy, -1.0f, 1.0f, "%.2f");
        tip(N_("Positivo sobe (fumaça, vapor); negativo desce e se acumula no chão (gás pesado)"));
        f_slider(app, o, TR("Espalhar"), &vs->gas_spread, 0.0f, 1.0f, "%.2f");
        f_slider(app, o, TR("Dissipação"), &vs->gas_dissipation, 0.0f, 1.0f, "%.2f");
        tip(N_("Fração do gás que some por segundo"));
        ui_panel_end();
    }
    if (panel("vox_display", TR("Exibição"), false)) {
        f_check(app, o, TR("Topo inclinado"), &vs->smooth_top);
        tip(N_("O topo do líquido acompanha os blocos vizinhos, como a água do Minecraft; desligado, degraus retos"));
        f_slider(app, o, TR("Gás visível a partir de"), &vs->gas_threshold, 0.0f, 1.0f, "%.2f");
        igTextDisabled("%s", TR("Material 1: o líquido; material 2: o gás. O atributo \"density\" tem a altura do líquido e a densidade do gás."));
        ui_panel_end();
    }
    if (panel("vox_cache", TR("Cache"), true)) {
        f_int(app, o, TR("Quadro inicial"), &vs->frame_start, 1.0f, -100000, 100000);
        f_int(app, o, TR("Quadro final"), &vs->frame_end, 1.0f, -100000, 100000);
        if (vs->frame_end < vs->frame_start) vs->frame_end = vs->frame_start;
        VoxStats st;
        bool baked = vox_stats(&app->scene, o, &st) && st.baked;
        float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
        if (!baked) {
            if (ui_button(TR("Bake"), ICON_REC, w)) app_defer(app, bake_deferred, (void*)(intptr_t)o);
        } else if (ui_button(TR("Liberar bake"), ICON_NONE, w)) {
            vox_free_bake(&app->scene, o);
            app_set_status(app, "%s", TR("Bake dos voxels liberado"));
        }
        igSameLine(0.0f, 4.0f * sc);
        if (ui_button(TR("Limpar cache"), ICON_NONE, w)) vox_reset(&app->scene, o);
        stats(app, o);
        ui_panel_end();
    }
}

static void source_panels(App* app, int o, VoxelFluidSettings* vs) {
    if (!panel("vox_source", TR("Fonte"), true)) return;
    static const char* const SUBST[2] = { N_("Líquido"), N_("Gás") };
    static const char* const MODE[3] = { N_("Sempre (fonte infinita)"), N_("Encher uma vez"), N_("Dreno") };
    f_combo(app, o, TR("Faz"), &vs->substance, SUBST, 2);
    f_combo(app, o, TR("Modo"), &vs->emit_mode, MODE, 3);
    tip(N_("Sempre: blocos-fonte que nunca acabam onde o objeto está; Encher uma vez: no quadro inicial; Dreno: esvazia os blocos"));
    f_check(app, o, TR("Emitir"), &vs->emit_use);
    if (vs->substance == VOX_GAS && vs->emit_mode != VOX_EMIT_DRAIN) f_slider(app, o, TR("Densidade"), &vs->gas_amount, 0.0f, 1.0f, "%.2f");
    if (!vox_domain_count(&app->scene)) igTextColored(V4(1.0f, 0.7f, 0.3f, 1.0f), "%s", TR("Falta um domínio: ligue Voxels numa caixa e escolha Domínio"));
    ui_panel_end();
}

static void obstacle_panels(App* app, int o, VoxelFluidSettings* vs) {
    if (!panel("vox_obstacle", TR("Obstáculo"), true)) return;
    f_check(app, o, TR("Ativo"), &vs->obstacle_use);
    igTextDisabled("%s", TR("Com \"Toda malha é sólida\" no domínio, toda malha visível já é obstáculo."));
    ui_panel_end();
}

static void draw(App* app, int o) {
    Scene* s = &app->scene;
    VoxelFluidSettings* vs = vox_settings_of(s, o);
    if (!vs) return;
    if (ui_panel_begin("vox_main", TR("Fluido em voxels"), true, NULL)) {
        int role = vs->role;
        const char* lab[VOX_ROLE_COUNT];
        for (int r = 0; r < VOX_ROLE_COUNT; r++) lab[r] = TR(vox_role_name(r));
        if (ui_prop_combo(TR("Tipo"), &role, lab, VOX_ROLE_COUNT) && role != vs->role) {
            uint32_t uid = vs->uid;
            vox_settings_defaults(vs, role);
            vs->uid = uid; // the runtime stays the same object's
            if (role == VOX_DOMAIN) vs->frame_start = s->frame_start, vs->frame_end = s->frame_end;
            undo_push(app, N_("Tipo do fluido em voxels"));
            changed(app, o);
        }
    }
    ui_panel_end();
    if (vs->role == VOX_DOMAIN) domain_panels(app, o, vs);
    else if (vs->role == VOX_SOURCE) source_panels(app, o, vs);
    else obstacle_panels(app, o, vs);
}

// --- presets ----------------------------------------------------------------------------------------------------------------
static void apply_preset(App* app, const SimPreset* p) {
    app_set_mode(app, MODE_OBJECT);
    if (vox_preset_build(&app->scene, p->index, app_sim_preset_anchor(app, NULL)) < 0) {
        app_set_status(app, "%s", TR("Sem memória para os voxels"));
        return;
    }
    undo_push(app, N_("Adicionar fluido em voxels"));
    app_set_status(app, TR("%s: toque a linha do tempo (Espaço) para simular"), TR(p->name));
}

static void apply_quick(App* app, const SimPreset* p) {
    app_set_mode(app, MODE_OBJECT);
    if (vox_quick(&app->scene, p->index) < 0) {
        app_set_status(app, "%s", TR("Voxels rápidos: selecione as malhas que viram fontes"));
        return;
    }
    undo_push(app, N_("Fluido em voxels rápido"));
    app_set_status(app, "%s", TR("Voxels rápidos: toque a linha do tempo (Espaço) para simular"));
}

void ui_voxel_register(void) {
    SimPanel p;
    memset(&p, 0, sizeof p);
    p.id = "voxel";
    p.name = N_("Voxels");
    p.icon = ICON_VOX_LIQUID;
    p.order = 75;
    p.available = available;
    p.enabled = enabled;
    p.toggle = toggle;
    p.draw = draw;
    app_sim_panel_register(&p);
    for (int i = 0; i < VXP_COUNT; i++) {
        SimPreset sp;
        memset(&sp, 0, sizeof sp);
        sp.category = N_("Voxels");
        sp.name = vox_preset_name(i);
        sp.hint = vox_preset_tip(i);
        sp.icon = vox_preset_icon(i);
        sp.apply = apply_preset;
        sp.index = i;
        app_sim_preset_register(&sp);
    }
    static const char* const QNAMES[2] = { N_("Líquido em voxels rápido"), N_("Gás em voxels rápido") };
    static const char* const QTIPS[2] = { N_("As malhas selecionadas viram fontes de água em blocos num domínio em volta delas"),
                                          N_("As malhas selecionadas viram fontes de fumaça em blocos num domínio em volta delas") };
    for (int k = 0; k < 2; k++) {
        SimPreset q;
        memset(&q, 0, sizeof q);
        q.category = N_("Voxels");
        q.name = QNAMES[k];
        q.hint = QTIPS[k];
        q.icon = k ? ICON_VOX_GAS : ICON_VOX_LIQUID;
        q.quick = true;
        q.apply = apply_quick;
        q.index = k; // VOX_LIQUID / VOX_GAS
        app_sim_preset_register(&q);
    }
}
