// Grass fields in the UI (grass.h): the Physics tab's "Grass Field" button and panel, the same settings in the
// modifier's panel, Add > Simulation > Vegetation (Grass, Grass Field, Lawn, Tall Grass, Dry Grass) and Object > Quick
// Effects > Grass on the selected.
#include "ui_grass.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "grass.h"
#include "grass_gpu.h"
#include "modifier.h"
#include "modifier_types.h"
#include "scene.h"
#include "sim.h"
#include "ui.h"

static void edited(App* app) {
    if (ui_prop_edited()) undo_push(app, N_("Ajuste da grama"));
}

static bool panel(const char* id, const char* label, bool open) {
    if (ui_panel_begin(id, label, open, NULL)) return true;
    ui_panel_end();
    return false;
}

static void g_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    ui_prop_float(label, v, speed, lo, hi, fmt);
    edited(app);
}
static void g_slider(App* app, const char* label, float* v, float lo, float hi, const char* fmt) {
    ui_prop_slider_float(label, v, lo, hi, fmt);
    edited(app);
}
static void g_check(App* app, const char* label, bool* v) {
    if (ui_prop_check(label, v)) undo_push(app, N_("Ajuste da grama"));
}
static void g_color(App* app, const char* label, float* rgb) {
    if (ui_prop_color(label, rgb)) undo_push(app, N_("Ajuste da grama"));
}
static void g_text(App* app, const char* label, char* buf, int cap) {
    if (ui_prop_text(label, buf, cap)) undo_push(app, N_("Ajuste da grama"));
}

static const char* const INTERACT[3] = { N_("Todos os objetos"), N_("Só colisores"), N_("Nenhum") };

void ui_grass_settings(App* app, int object, GrassSettings* g) {
    Scene* s = &app->scene;
    // presets of the look (keep the field's uid, LOD and budgets)
    ui_prop_label(TR("Predefinição"));
    int pick = -1;
    float bw = (igGetContentRegionAvail().x - 3.0f * 4.0f * app->ui_scale) / (float)GRASS_PRESET_COUNT;
    for (int i = 0; i < GRASS_PRESET_COUNT; i++) {
        if (i) igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR(grass_preset_name(i)), ICON_NONE, bw)) pick = i;
    }
    if (pick >= 0) {
        GrassSettings keep = *g;
        grass_preset(g, pick);
        g->lod_distance = keep.lod_distance, g->max_distance = keep.max_distance;
        g->max_blades = keep.max_blades, g->render_budget = keep.render_budget;
        undo_push(app, N_("Predefinição da grama"));
    }
    g_float(app, TR("Densidade"), &g->density, 10.0f, 0.0f, 20000.0f, TR("%.0f lâminas/m²"));
    float hcm = g->height * 100.0f;
    if (ui_prop_float(TR("Altura"), &hcm, 0.5f, 0.5f, 500.0f, "%.1f cm")) g->height = hcm / 100.0f;
    edited(app);
    g_slider(app, TR("Variação da altura"), &g->height_random, 0.0f, 1.0f, "%.2f");
    float wmm = g->width * 1000.0f;
    if (ui_prop_float(TR("Largura"), &wmm, 0.1f, 0.2f, 100.0f, "%.1f mm")) g->width = wmm / 1000.0f;
    edited(app);
    g_slider(app, TR("Largura da ponta"), &g->tip_width, 0.0f, 1.0f, "%.2f");
    g_slider(app, TR("Inclinação"), &g->bend, 0.0f, 1.5f, "%.2f");
    g_slider(app, TR("Variação da inclinação"), &g->bend_random, 0.0f, 1.0f, "%.2f");
    g_slider(app, TR("Tufos"), &g->clumping, 0.0f, 1.0f, "%.2f");
    {
        GrassStats st;
        grass_stats(s, object, &st);
        if (st.roots)
            igTextDisabled(TR("%.2f milhões de lâminas em %d blocos (%.0f ms), %.1f MB"), st.roots / 1e6, st.tiles, st.ms_roots,
                           (double)st.memory / 1048576.0);
        double bl = 0, ntr = 0, ms = 0;
        int draws = 0;
        grass_gpu_stats(app->renderer.grass, &bl, &ntr, &draws, &ms);
        if (bl > 0.0)
            igTextDisabled(TR("Na vista: %.2f milhões de lâminas, %.1f milhões de triângulos, %d blocos (plano %.2f ms)"), bl / 1e6,
                           ntr / 1e6, draws, ms);
    }
    if (panel("grass_color", TR("Cor"), true)) {
        g_color(app, TR("Raiz"), g->color_root);
        g_color(app, TR("Ponta"), g->color_tip);
        g_slider(app, TR("Variação da cor"), &g->color_random, 0.0f, 1.0f, "%.2f");
        g_slider(app, TR("Manchas secas"), &g->dry, 0.0f, 1.0f, "%.2f");
        g_color(app, TR("Cor seca"), g->dry_color);
        g_float(app, TR("Tamanho das manchas"), &g->patch_scale, 0.1f, 0.2f, 200.0f, "%.1f m");
        g_slider(app, TR("Rugosidade"), &g->roughness, 0.0f, 1.0f, "%.2f");
        g_slider(app, TR("Translucidez"), &g->translucency, 0.0f, 1.0f, "%.2f");
        g_text(app, TR("Material do render"), g->material, (int)sizeof g->material);
        igTextDisabled("%s", TR("Vazio: um material feito das cores acima. As lâminas são fios de hair no render (Informações do hair)."));
        ui_panel_end();
    }
    if (panel("grass_mask", TR("Densidade por máscara"), false)) {
        g_text(app, TR("Grupo de vértices"), g->vgroup, (int)sizeof g->vgroup);
        g_text(app, TR("Imagem (canal vermelho)"), g->image, (int)sizeof g->image);
        g_check(app, TR("Inverter"), &g->invert_mask);
        ui_panel_end();
    }
    if (panel("grass_wind", TR("Vento"), true)) {
        g_float(app, TR("Brisa"), &g->wind_speed, 0.05f, 0.0f, 40.0f, "%.1f m/s");
        float deg = g->wind_direction * 57.2957795f;
        if (ui_prop_float(TR("Direção"), &deg, 1.0f, -360.0f, 360.0f, "%.0f°")) g->wind_direction = deg / 57.2957795f;
        edited(app);
        g_float(app, TR("Resposta aos campos"), &g->wind_response, 0.01f, 0.0f, 10.0f, "%.2f");
        g_slider(app, TR("Rajadas"), &g->gust, 0.0f, 3.0f, "%.2f");
        g_float(app, TR("Tamanho das rajadas"), &g->gust_scale, 0.1f, 0.5f, 200.0f, "%.1f m");
        g_slider(app, TR("Balanço"), &g->sway, 0.0f, 2.0f, "%.2f");
        igTextDisabled("%s", TR("Campos de força da cena (Vento, Vórtice, Turbulência...) também movem a grama."));
        ui_panel_end();
    }
    if (panel("grass_interact", TR("Interação"), false)) {
        int x = g->interact;
        if (ui_prop_combo(TR("Dobram a grama"), &x, (const char* const[]){ TR(INTERACT[0]), TR(INTERACT[1]), TR(INTERACT[2]) }, 3)) {
            g->interact = (uint8_t)x;
            undo_push(app, N_("Ajuste da grama"));
        }
        g_float(app, TR("Tempo para levantar"), &g->recover, 0.05f, 0.0f, 120.0f, "%.1f s");
        g_float(app, TR("Margem"), &g->push_margin, 0.005f, 0.0f, 5.0f, "%.2f m");
        ui_panel_end();
    }
    if (panel("grass_lod", TR("Nível de detalhe"), false)) {
        g_float(app, TR("Distância do detalhe"), &g->lod_distance, 0.1f, 0.5f, 1000.0f, "%.1f m");
        g_float(app, TR("Queda do detalhe"), &g->lod_falloff, 0.01f, 0.0f, 4.0f, "%.2f");
        g_float(app, TR("Distância máxima"), &g->max_distance, 1.0f, 0.0f, 100000.0f, "%.0f m");
        ui_prop_int(TR("Segmentos"), &g->segments, 0.1f, 1, 16, "%d");
        edited(app);
        g_float(app, TR("Máximo na vista"), &g->max_blades, 0.1f, 0.1f, 100.0f, TR("%.1f milhões"));
        g_float(app, TR("Orçamento do render"), &g->render_budget, 0.5f, 0.5f, 200.0f, TR("%.1f milhões de triângulos"));
        g_float(app, TR("Detalhe no render"), &g->render_lod, 0.05f, 0.1f, 20.0f, "%.2f×");
        g_check(app, TR("Sombras na vista"), &g->shadows);
        g_check(app, TR("Mostrar na vista"), &g->show_viewport);
        ui_prop_int(TR("Semente"), &g->seed, 0.2f, 0, 1 << 20, "%d");
        edited(app);
        ui_panel_end();
    }
}

// --- The Physics tab ---------------------------------------------------------------------------------------------------

static bool p_available(App* app, int object) { return app->scene.objects[object].type == OBJ_MESH; }
static bool p_enabled(App* app, int object) { return grass_settings_of(&app->scene, object) != NULL; }
static void p_toggle(App* app, int object) {
    Scene* s = &app->scene;
    int i = mods_find(s, object, MOD_GRASS);
    if (i >= 0) {
        mods_remove(s, i);
        undo_push(app, N_("Remover campo de grama"));
        return;
    }
    if (grass_add_to_object(s, object, NULL) >= 0) undo_push(app, N_("Adicionar campo de grama"));
}
static void p_draw(App* app, int object) {
    GrassSettings* g = grass_settings_of(&app->scene, object);
    if (!g) return;
    if (ui_panel_begin("grass", TR("Campo de grama"), true, NULL)) ui_grass_settings(app, object, g);
    ui_panel_end();
}

// --- Presets -----------------------------------------------------------------------------------------------------------

enum { PR_GRASS, PR_FIELD, PR_LAWN, PR_TALL, PR_DRY, PR_QUICK, PR_COUNT };

static void preset_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    GrassSettings g;
    grass_settings_defaults(&g);
    if (p->index == PR_QUICK) {
        int n = 0;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].selected && s->objects[i].type == OBJ_MESH && !grass_settings_of(s, i))
                n += grass_add_to_object(s, i, &g) >= 0;
        if (n) undo_push(app, N_("Grama nos selecionados"));
        else app_set_status(app, TR("Selecione uma malha para cobrir de grama"));
        return;
    }
    float size = 10.0f, hills = 0.0f;
    switch (p->index) {
    case PR_FIELD: size = 100.0f, hills = 2.5f; break;
    case PR_LAWN: grass_preset(&g, GRASS_PRESET_LAWN), size = 20.0f; break;
    case PR_TALL: grass_preset(&g, GRASS_PRESET_WILD), size = 20.0f, hills = 0.4f; break;
    case PR_DRY: grass_preset(&g, GRASS_PRESET_DRY), size = 30.0f, hills = 0.8f; break;
    default: break;
    }
    int o = grass_add_field(s, s->cursor, size, hills, &g);
    if (o < 0) {
        app_set_status(app, TR("Memória insuficiente para o objeto"));
        return;
    }
    scene_select_only(s, o);
    undo_push(app, N_("Adicionar campo de grama"));
}

void ui_grass_register(void) {
    SimPanel pn = { "grass", N_("Campo de grama"), ICON_GRASS_FIELD, 32, p_available, p_enabled, p_toggle, p_draw };
    app_sim_panel_register(&pn);
    static const struct {
        const char* name;
        const char* hint;
        int icon;
    } P[PR_COUNT] = {
        { N_("Grama"), N_("10 x 10 m de grama densa feita na GPU, ao vento e dobrando onde algo passa"), ICON_GRASS_FIELD },
        { N_("Campo de grama"), N_("Um campo de 100 x 100 m com morros e milhões de lâminas (LOD pela distância)"), ICON_GRASS_WIND },
        { N_("Gramado"), N_("Grama baixa, densa e uniforme (20 x 20 m)"), ICON_GRASS_FIELD },
        { N_("Grama alta"), N_("Grama alta e variada, em tufos (20 x 20 m)"), ICON_GRASS_WIND },
        { N_("Grama seca"), N_("Capim seco de savana (30 x 30 m)"), ICON_GRASS_FIELD },
        { N_("Grama nos selecionados"), N_("Cobre as malhas selecionadas de grama (modificador Campo de grama)"), ICON_GRASS_FIELD },
    };
    for (int i = 0; i < PR_COUNT; i++) {
        SimPreset sp = { N_("Vegetação"), P[i].name, P[i].hint, P[i].icon, i == PR_QUICK, preset_apply, i };
        app_sim_preset_register(&sp);
    }
}
