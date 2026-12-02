// The deformable terrain in the UI (granular.h): the Physics tab's "Deformable Terrain" button and panel, the same
// settings in the modifier's panel, Add > Simulation > Terrain (sand, wet sand, earth, mud, snow, gravel, snow trails,
// the creature coming out of the ground) and Object > Quick Effects > Deformable Terrain.
#include "ui_granular.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "granular.h"
#include "modifier.h"
#include "modifier_types.h"
#include "sim.h"
#include "tasks.h"
#include "ui.h"

static void bake_deferred(App* app, void* user);

static void edited(App* app) {
    if (ui_prop_edited()) undo_push(app, N_("Ajuste do terreno"));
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
static void g_combo(App* app, const char* label, uint8_t* v, const char* const* items, int n) {
    const char* lab[8];
    for (int i = 0; i < n && i < 8; i++) lab[i] = TR(items[i]);
    int x = *v;
    if (ui_prop_combo(label, &x, lab, n)) {
        *v = (uint8_t)x;
        undo_push(app, N_("Ajuste do terreno"));
    }
}

static const char* const MATERIALS[GRAN_MATERIAL_COUNT] = { N_("Areia seca"), N_("Areia molhada"), N_("Terra"),
                                                            N_("Lama"), N_("Neve"), N_("Cascalho") };
static const char* const MODES[2] = { N_("Partículas (MPM)"), N_("Rastros (leve)") };
static const char* const SHOWS[3] = { N_("Soltos"), N_("Todos"), N_("Nenhum") };
static const char* const DEVICES[2] = { N_("Automático (GPU)"), N_("CPU") };

// The settings of a terrain: the physics tab and the modifier's panel draw the same
void ui_granular_settings(App* app, int object, GranularSettings* gs) {
    Scene* s = &app->scene;
    int mat = gs->material;
    g_combo(app, TR("Material"), &gs->material, MATERIALS, GRAN_MATERIAL_COUNT);
    if (gs->material != mat) { // a new material: its defaults, keeping the range, the mode, the display and the grain
        GranularSettings keep = *gs;
        granular_settings_defaults(gs, gs->material);
        gs->frame_start = keep.frame_start, gs->frame_end = keep.frame_end;
        gs->mode = keep.mode;
        gs->show = keep.show;
        gs->device = keep.device;
        gs->cache_mb = keep.cache_mb;
        gs->cell = keep.cell;
    }
    g_combo(app, TR("Modo"), &gs->mode, MODES, 2);
    float deg = TL_RAD2DEG(gs->friction);
    if (ui_prop_slider_float(TR("Atrito"), &deg, 5.0f, 60.0f, "%.1f°")) gs->friction = TL_DEG2RAD(deg);
    edited(app);
    g_slider(app, TR("Coesão"), &gs->cohesion, 0.0f, 1.0f, "%.2f");
    g_slider(app, TR("Umidade"), &gs->wetness, 0.0f, 1.0f, "%.2f");
    g_slider(app, TR("Adesão"), &gs->adhesion, 0.0f, 1.0f, "%.2f");
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O material gruda nos objetos que entram e saem dele e cai aos poucos (lama, terra molhada)"));
    float grain = gs->cell * 50.0f; // the grain (half the cell) in cm
    if (ui_prop_float(TR("Tamanho do grão"), &grain, 0.05f, 0.25f, 10.0f, "%.2f cm")) gs->cell = grain / 50.0f;
    edited(app);
    g_float(app, TR("Profundidade ativa"), &gs->depth, 0.01f, 0.02f, 5.0f, "%.2f m");
    g_slider(app, TR("Respingos"), &gs->splash, 0.0f, 1.0f, "%.2f");
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O que cai no terreno joga material para cima e para os lados; os grãos caem de volta no chão"));
    if (gs->splash > 0.0f) g_float(app, TR("Velocidade mínima do respingo"), &gs->splash_speed, 0.05f, 0.0f, 20.0f, "%.2f m/s");
    g_float(app, TR("Limite de picos"), &gs->spike_limit, 0.01f, 0.0f, 5.0f, "%.2f m");
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("A superfície não sobe mais que isso acima da vizinhança: o material que sobe preso a um objeto ou voa aparece como grãos, sem esticar a malha (0: sem limite)"));
    if (gs->mode == GRAN_MODE_TRAILS) {
        g_slider(app, TR("Elasticidade"), &gs->elasticity, 0.0f, 1.0f, "%.2f");
        g_slider(app, TR("Compactação"), &gs->compaction, 0.0f, 1.0f, "%.2f");
    }
    igTextDisabled("%s", TR("Objetos com Colisão (ou corpos rígidos) afundam e empurram o terreno."));
    if (ui_button(TR("Colisão nos selecionados"), ICON_COLLIDE, 0.0f)) {
        int n = 0;
        for (int i = 0; i < s->object_count; i++) {
            Object* o = &s->objects[i];
            if (!o->selected || i == object || o->type != OBJ_MESH || o->collision.use) continue;
            mods_add(s, i, MOD_COLLISION);
            n++;
        }
        if (n) undo_push(app, N_("Adicionar colisão"));
    }
    if (panel("gran_adv", TR("Avançado"), false)) {
        float kpa = gs->stiffness / 1000.0f;
        if (ui_prop_float(TR("Rigidez"), &kpa, 1.0f, 1.0f, 100000.0f, "%.0f kPa")) gs->stiffness = kpa * 1000.0f;
        edited(app);
        g_float(app, TR("Densidade"), &gs->density, 10.0f, 50.0f, 5000.0f, "%.0f kg/m³");
        g_float(app, TR("Profundidade máxima"), &gs->max_depth, 0.05f, 0.05f, 20.0f, "%.2f m");
        g_float(app, TR("Margem"), &gs->margin, 0.01f, 0.0f, 2.0f, "%.2f m");
        g_float(app, TR("Velocidade para assentar"), &gs->settle_speed, 0.002f, 0.0f, 1.0f, "%.3f m/s");
        g_slider(app, TR("Amortecimento"), &gs->damping, 0.0f, 1.0f, "%.2f");
        g_float(app, TR("Qualidade"), &gs->quality, 0.05f, 0.25f, 8.0f, "%.2f");
        g_combo(app, TR("Dispositivo"), &gs->device, DEVICES, 2);
        if (gs->mode != GRAN_MODE_TRAILS) {
            g_slider(app, TR("Elasticidade"), &gs->elasticity, 0.0f, 1.0f, "%.2f");
            g_slider(app, TR("Compactação"), &gs->compaction, 0.0f, 1.0f, "%.2f");
        }
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        GranularModel m;
        granular_model(gs, &m);
        igTextDisabled(TR("%d subpassos por quadro; atrito efetivo %.1f°"), granular_substeps(gs, 1.0f / fps), TL_RAD2DEG(m.friction));
        ui_panel_end();
    }
    if (panel("gran_show", TR("Exibição"), false)) {
        g_combo(app, TR("Grãos"), &gs->show, SHOWS, 3);
        g_float(app, TR("Tamanho dos grãos"), &gs->grain_scale, 0.02f, 0.1f, 4.0f, "%.2f");
        if (ui_prop_color(TR("Cor"), gs->color)) undo_push(app, N_("Ajuste do terreno"));
        g_float(app, TR("Alcance do rastro"), &gs->trail_range, 0.01f, 0.01f, 10.0f, "%.2f m");
        char key[160];
        granular_attr_key(s, object, key, sizeof key);
        igTextDisabled(TR("Atributos para o material: %s (R perturbação, G profundidade, B idade, A umidade)"), key);
        ui_panel_end();
    }
    if (panel("gran_cache", TR("Cache"), true)) {
        ui_prop_int(TR("Início"), &gs->frame_start, 1.0f, -100000, 100000, "%d");
        edited(app);
        ui_prop_int(TR("Fim"), &gs->frame_end, 1.0f, -100000, 100000, "%d");
        edited(app);
        g_float(app, TR("Memória"), &gs->cache_mb, 16.0f, 16.0f, 65536.0f, "%.0f MB");
        const SimType* t = sim_type_find("GRANULAR");
        int idx = -1;
        for (int i = 0, k = 0; t && i < s->mods.count; i++)
            if (s->mods.items[i].type == MOD_GRANULAR_TERRAIN) {
                if (s->mods.items[i].object == object) idx = k;
                k++;
            }
        if (t && idx >= 0) {
            SimStats st;
            t->stats(s, idx, &st);
            igTextDisabled("%s · %d %s · %.1f MB · %.1f ms%s", st.info, st.frames_cached, TR("quadros"),
                           (double)st.memory / 1048576.0, st.ms_step, st.gpu ? " (GPU)" : "");
            float w = (igGetContentRegionAvail().x - 4.0f * app->ui_scale) * 0.5f;
            if (!st.baked) {
                if (ui_button(TR("Bake"), ICON_NONE, w)) app_defer(app, bake_deferred, (void*)(intptr_t)object);
            } else if (ui_button(TR("Liberar bake"), ICON_NONE, w)) {
                granular_free_bake(s, object);
            }
            igSameLine(0.0f, 4.0f * app->ui_scale);
            if (ui_button(TR("Limpar cache"), ICON_NONE, w)) granular_reset(s, object);
        }
        ui_panel_end();
    }
}

// The bake runs between UI frames (app_defer, never inside the ImGui frame), with the progress bar and Esc to cancel
static void bake_job(App* app, void* user) {
    int o = (int)(intptr_t)user;
    char err[256] = "";
    if (granular_bake(&app->scene, o, task_busy_id(), err, sizeof err)) app_set_status(app, TR("Bake do terreno pronto"));
    else app_set_status(app, "%s", err);
}
static void bake_deferred(App* app, void* user) {
    int o = (int)(intptr_t)user;
    if (o < 0 || o >= app->scene.object_count) return;
    app_busy_run(app, N_("Bake do terreno"), app->scene.objects[o].name, TASK_CANCELLABLE, bake_job, user);
}

// --- The Physics tab ---------------------------------------------------------------------------------------------------

static bool p_available(App* app, int object) { return app->scene.objects[object].type == OBJ_MESH; }
static bool p_enabled(App* app, int object) { return granular_terrain_settings(&app->scene, object) != NULL; }
static void p_toggle(App* app, int object) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_GRANULAR_TERRAIN && s->mods.items[i].object == object) {
            mods_remove(s, i);
            undo_push(app, N_("Remover terreno deformável"));
            return;
        }
    if (granular_add_terrain(s, object, GRAN_SAND) >= 0) undo_push(app, N_("Adicionar terreno deformável"));
}
static void p_draw(App* app, int object) {
    GranularSettings* gs = granular_terrain_settings(&app->scene, object);
    if (!gs) return;
    if (ui_panel_begin("granular", TR("Terreno deformável"), true, NULL)) ui_granular_settings(app, object, gs);
    ui_panel_end();
}

// --- Presets -----------------------------------------------------------------------------------------------------------

enum { PR_SAND, PR_SAND_WET, PR_EARTH, PR_MUD, PR_SNOW, PR_GRAVEL, PR_SNOW_TRAILS, PR_CREATURE, PR_QUICK, PR_COUNT };

static void preset_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    static const int mats[PR_COUNT] = { GRAN_SAND, GRAN_SAND_WET, GRAN_EARTH, GRAN_MUD, GRAN_SNOW, GRAN_GRAVEL, GRAN_SNOW, GRAN_SAND, GRAN_SAND };
    if (p->index == PR_QUICK) { // the selected meshes become terrains
        int n = 0;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].selected && s->objects[i].type == OBJ_MESH && !granular_terrain_settings(s, i))
                n += granular_add_terrain(s, i, GRAN_SAND) >= 0;
        if (n) undo_push(app, N_("Terreno deformável"));
        else app_set_status(app, TR("Selecione uma malha para virar terreno"));
        return;
    }
    vec3 size, at = app_sim_preset_anchor(app, &size); // under the selected object (or at the cursor)
    float side = fmaxf(6.0f, 2.0f * fmaxf(size.x, size.y)); // a ground around the object
    int res = (int)fminf(400.0f, 150.0f * side / 6.0f);
    int o = p->index == PR_CREATURE ? granular_add_creature(s, at, mats[p->index])
                                    : granular_add_terrain_plane(s, at, side, res, mats[p->index]);
    if (o < 0) {
        app_set_status(app, TR("Memória insuficiente para o objeto"));
        return;
    }
    GranularSettings* gs = granular_terrain_settings(s, o);
    if (gs && p->index == PR_SNOW_TRAILS) gs->mode = GRAN_MODE_TRAILS;
    if (gs) {
        gs->frame_start = s->frame_start;
        gs->frame_end = s->frame_end;
    }
    scene_select_only(s, o);
    undo_push(app, N_("Adicionar terreno deformável"));
}

void ui_granular_register(void) {
    SimPanel pn = { "granular", N_("Terreno deformável"), ICON_TERRAIN, 90, p_available, p_enabled, p_toggle, p_draw };
    app_sim_panel_register(&pn);
    static const struct {
        const char* name;
        const char* hint;
        int icon;
    } P[PR_COUNT] = {
        { N_("Areia"), N_("Um plano de 6 m de areia seca que afunda e escorre onde algo toca"), ICON_TERRAIN_SAND },
        { N_("Areia molhada"), N_("Areia coesa: guarda as formas e paredes mais altas"), ICON_TERRAIN_SAND },
        { N_("Terra"), N_("Solo coeso e atritado: torrões e montes íngremes"), ICON_TERRAIN },
        { N_("Lama"), N_("Viscoplástica: escorre devagar e guarda os sulcos"), ICON_TERRAIN_MUD },
        { N_("Neve"), N_("Elastoplástica: compacta sob o peso e se parte em blocos"), ICON_TERRAIN_SNOW },
        { N_("Cascalho"), N_("Grãos grossos e ângulo de repouso alto"), ICON_TERRAIN },
        { N_("Rastros na neve"), N_("Só o heightfield: pegadas, sulcos e bordas sem partículas (leve)"), ICON_TERRAIN_TRAIL },
        { N_("Criatura saindo da terra"), N_("Um terreno e uma criatura com esqueleto que sobe de dentro dele, empurrando a areia"),
          ICON_TERRAIN_CREATURE },
        { N_("Terreno deformável"), N_("As malhas selecionadas viram terreno deformável (areia)"), ICON_TERRAIN },
    };
    for (int i = 0; i < PR_COUNT; i++) {
        SimPreset sp = { N_("Terreno"), P[i].name, P[i].hint, P[i].icon, i == PR_QUICK, preset_apply, i };
        app_sim_preset_register(&sp);
    }
}
