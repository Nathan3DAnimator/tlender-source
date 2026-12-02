// The liquids in the UI (app_sim.h): the Physics tab's Liquid button and panels (Blender's Fluid modifier of type
// Liquid: Domain, Flow, Effector), Add > Simulation > Liquids (liquid_presets.c) and Object > Quick Effects > Quick
// Liquid. Every change pushes an undo step and outdates the domain's cache (liquid_touch).
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "liquid.h"
#include "liquid_presets.h"
#include "ocean.h"
#include "modifier.h"
#include "rigidbody.h"
#include "platform.h"
#include "tasks.h"
#include "ui.h"

static void changed(App* app, int object) {
    liquid_touch(&app->scene, object);
}
static void edited(App* app, int object) {
    if (ui_prop_edited()) {
        undo_push(app, N_("Ajuste do líquido"));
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
        undo_push(app, N_("Ajuste do líquido"));
        changed(app, o);
    }
}
static void f_combo(App* app, int o, const char* label, uint8_t* v, const char* const* names, int n) {
    const char* lab[8];
    for (int i = 0; i < n && i < 8; i++) lab[i] = TR(names[i]);
    int x = *v;
    if (ui_prop_combo(label, &x, lab, n)) {
        *v = (uint8_t)x;
        undo_push(app, N_("Ajuste do líquido"));
        changed(app, o);
    }
}
static void f_vec3(App* app, int o, const char* label, float* v) {
    ui_prop_vec3(label, v, 0.05f, "%.2f m/s", 0);
    edited(app, o);
}

// ui_panel_begin wants its ui_panel_end also when closed
static bool panel(const char* id, const char* label, bool open) {
    if (ui_panel_begin(id, label, open, NULL)) return true;
    ui_panel_end();
    return false;
}

// --- the Physics tab button -----------------------------------------------------------------------------------------------
static bool available(App* app, int o) {
    const Object* ob = &app->scene.objects[o];
    return ob->type == OBJ_MESH;
}
static bool enabled(App* app, int o) { return liquid_modifier_of(&app->scene, o) >= 0; }
static void toggle(App* app, int o) {
    Scene* s = &app->scene;
    if (liquid_modifier_of(s, o) >= 0) {
        liquid_remove(s, o);
        undo_push(app, N_("Remover líquido"));
        return;
    }
    // the first one of the scene is the domain (where the liquid lives), the next ones its flows
    liquid_add(s, o, liquid_domain_count(s) ? LIQ_FLOW : LIQ_DOMAIN);
    undo_push(app, N_("Adicionar líquido"));
}

// --- bake -----------------------------------------------------------------------------------------------------------------
static void bake_now(App* app, void* user) {
    int o = (int)(intptr_t)user;
    char err[256] = "";
    if (liquid_bake(&app->scene, o, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake do líquido feito"));
    else app_set_status(app, TR("Bake falhou: %s"), err[0] ? TR(err) : TR("cancelado"));
}
static void bake_deferred(App* app, void* user) {
    int o = (int)(intptr_t)user;
    if (o < 0 || o >= app->scene.object_count) return;
    app_busy_run(app, N_("Bake do líquido"), app->scene.objects[o].name, TASK_CANCELLABLE, bake_now, user);
}

// The liquid's kind: viscosity and surface tension of the base liquid (sim-scale values, LiquiGen's *_viscous presets)
typedef struct LiquidKind {
    const char* name;
    float viscosity, tension, flip;
} LiquidKind;
static const LiquidKind KINDS[] = {
    { N_("Água"), 1e-6f, 0.0f, 0.97f },      { N_("Óleo"), 0.002f, 0.0f, 0.9f },
    { N_("Mel"), 0.05f, 0.0f, 0.5f },        { N_("Gosma"), 0.15f, 0.05f, 0.5f },
    { N_("Lava"), 0.3f, 0.0f, 0.3f },        { N_("Pasta de dente"), 5.0f, 0.0f, 0.1f },
    { N_("Mercúrio"), 1e-6f, 0.2f, 0.9f },
};
#define KIND_COUNT ((int)(sizeof KINDS / sizeof KINDS[0]))

static void kind_menu(App* app, int o, LiquidSettings* ls) {
    ui_prop_label(TR("Tipo de líquido"));
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##lqkind", TR("Escolher..."), 0)) {
        for (int k = 0; k < KIND_COUNT; k++)
            if (igSelectable_Bool(TR(KINDS[k].name), false, 0, V2(0, 0))) {
                ls->viscosity = KINDS[k].viscosity;
                ls->use_viscosity = KINDS[k].viscosity > 1e-4f;
                ls->surface_tension = KINDS[k].tension;
                ls->flip_ratio = KINDS[k].flip;
                undo_push(app, N_("Tipo de líquido"));
                changed(app, o);
            }
        igEndCombo();
    }
}

static void stats(App* app, int o) {
    LiquidStats st;
    if (!liquid_stats(&app->scene, o, &st)) {
        igTextDisabled("%s", TR("Toque a linha do tempo para simular"));
        return;
    }
    igTextDisabled(TR("%d partículas · %d whitewater · grade %d×%d×%d"), st.particles, st.whitewater, st.grid[0], st.grid[1], st.grid[2]);
    igTextDisabled(TR("%s · passo %.1f ms · superfície %.1f ms · %d subpassos"), st.gpu ? TR("GPU") : TR("CPU"), st.ms_step,
                   st.ms_surface, st.substeps);
    igTextDisabled(TR("Superfície: %d vértices, %d faces"), st.surface_verts, st.surface_faces);
    if (st.whitewater > 0 || st.ms_ww > 0.0)
        igTextDisabled(TR("Whitewater: %s, %.1f ms (resultado %.1f ms)"), st.ww_on_gpu ? TR("GPU") : TR("CPU"), st.ms_ww, st.ms_ww_read);
    igTextDisabled(TR("Cache: %d quadros, %d pontos de retomada, %.0f MB"), st.frames_cached, st.checkpoints,
                   (double)st.memory / 1048576.0);
    if (st.baked) igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), "%s", TR("Bake feito: o líquido está congelado"));
}

static void io_panel(App* app, int o);

static void domain_panels(App* app, int o, LiquidSettings* ls) {
    float sc = app->ui_scale;
    if (panel("lq_settings", TR("Configurações"), true)) {
        f_int(app, o, TR("Resolução"), &ls->resolution, 1.0f, 8, 1024);
        kind_menu(app, o, ls);
        f_check(app, o, TR("Simular na GPU"), &ls->use_gpu);
        f_float(app, o, TR("Escala de tempo"), &ls->time_scale, 0.01f, 0.0f, 10.0f, "%.2f");
        f_check(app, o, TR("Viscosidade"), &ls->use_viscosity);
        if (ls->use_viscosity) f_float(app, o, TR("Viscosidade (m²/s)"), &ls->viscosity, 0.001f, 0.0f, 100.0f, "%.4g");
        f_float(app, o, TR("Tensão superficial"), &ls->surface_tension, 0.001f, 0.0f, 10.0f, "%.3f N/m");
        // walls: the six borders
        static const char* const SIDES[6] = { "-X", "+X", "-Y", "+Y", "-Z", "+Z" };
        ui_prop_label(TR("Paredes"));
        for (int b = 0; b < 6; b++) {
            if (b) igSameLine(0.0f, 2.0f * sc);
            bool on = (ls->borders >> b) & 1;
            char id[32];
            snprintf(id, sizeof id, "%s##lqwall%d", SIDES[b], b);
            if (igCheckbox(id, &on)) {
                ls->borders = (uint8_t)(on ? ls->borders | (1u << b) : ls->borders & ~(1u << b));
                undo_push(app, N_("Ajuste do líquido"));
                changed(app, o);
            }
        }
        ui_panel_end();
    }
    if (panel("lq_mesh", TR("Malha"), true)) {
        f_check(app, o, TR("Superfície"), &ls->mesh_on);
        if (ls->mesh_on) {
            ui_next_limits(UI_HARD_RANGE); // liquid_surface.c: up to 4 (memory)
            f_int(app, o, TR("Escala da malha"), &ls->mesh_scale, 0.1f, 1, 4);
            f_float(app, o, TR("Raio das partículas"), &ls->mesh_radius, 0.01f, 0.5f, 4.0f, "%.2f");
            f_int(app, o, TR("Suavizar"), &ls->mesh_smooth, 0.1f, 0, 8);
            f_int(app, o, TR("Relaxar vértices"), &ls->mesh_smooth_vertices, 0.1f, 0, 8);
            f_float(app, o, TR("Dilatar"), &ls->mesh_dilate, 0.01f, -2.0f, 2.0f, "%.2f");
        }
        ui_panel_end();
    }
    if (panel("lq_ww", TR("Whitewater"), false)) {
        f_check(app, o, TR("Spray"), &ls->ww_spray);
        f_check(app, o, TR("Espuma"), &ls->ww_foam);
        f_check(app, o, TR("Bolhas"), &ls->ww_bubbles);
        if (ls->ww_spray || ls->ww_foam || ls->ww_bubbles) {
            f_float(app, o, TR("Ar preso: taxa"), &ls->ww_trapped_air_rate, 1.0f, 0.0f, 10000.0f, "%.0f");
            f_float(app, o, TR("Cristas: taxa"), &ls->ww_wave_crest_rate, 1.0f, 0.0f, 10000.0f, "%.0f");
            f_float(app, o, TR("Energia mínima"), &ls->ww_energy_min, 0.01f, 0.0f, 100.0f, "%.2f");
            f_float(app, o, TR("Energia máxima"), &ls->ww_energy_max, 0.01f, 0.0f, 100.0f, "%.2f");
            f_float(app, o, TR("Vida mínima"), &ls->ww_lifetime_min, 0.01f, 0.0f, 60.0f, "%.2f s");
            f_float(app, o, TR("Vida máxima"), &ls->ww_lifetime_max, 0.01f, 0.0f, 60.0f, "%.2f s");
            f_float(app, o, TR("Arrasto do spray"), &ls->ww_spray_drag, 0.01f, 0.0f, 10.0f, "%.2f");
            f_float(app, o, TR("Empuxo das bolhas"), &ls->ww_bubble_buoyancy, 0.01f, 0.0f, 10.0f, "%.2f");
            f_int(app, o, TR("Máximo"), &ls->ww_max, 10000.0f, 0, 50000000);
            // S16: made on the GPU from the solver's particles (nothing of the liquid read back)
            f_check(app, o, TR("Whitewater na GPU"), &ls->ww_gpu);
            if (igIsItemHovered(0)) ui_tooltip(TR("Faz o whitewater na GPU, onde as partículas do líquido já estão: nada do líquido volta para a CPU"), -1);
            if (ui_button(TR("Shader de espuma"), ICON_NONE, igGetContentRegionAvail().x)) {
                undo_push(app, N_("Shader de espuma"));
                liquid_foam_shader(&app->scene, o);
                changed(app, o);
            }
        }
        ui_panel_end();
    }
    if (panel("lq_display", TR("Exibição"), false)) {
        static const char* const DISPLAY[3] = { N_("Malha"), N_("Partículas"), N_("Malha e partículas") };
        static const char* const COLOR[4] = { N_("Velocidade"), N_("Viscosidade"), N_("Idade"), N_("Única") };
        f_combo(app, o, TR("Mostrar"), &ls->display, DISPLAY, 3);
        f_combo(app, o, TR("Cor"), &ls->color_by, COLOR, 4);
        f_int(app, o, TR("Pontos no máximo"), &ls->display_max, 10000.0f, 1000, 20000000);
        ui_panel_end();
    }
    if (panel("lq_adv", TR("Avançado"), false)) {
        f_float(app, o, TR("CFL"), &ls->cfl, 0.05f, 0.5f, 16.0f, "%.2f");
        f_int(app, o, TR("Subpassos mín."), &ls->substeps_min, 0.1f, 1, 64);
        f_int(app, o, TR("Subpassos máx."), &ls->substeps_max, 0.1f, 1, 64);
        f_slider(app, o, TR("FLIP / APIC"), &ls->flip_ratio, 0.0f, 1.0f, "%.2f");
        ui_next_limits(UI_HARD_RANGE); // up to 4 (memory)
        f_int(app, o, TR("Partículas por eixo"), &ls->particles_per_axis, 0.05f, 1, 4);
        f_slider(app, o, TR("Compressão"), &ls->compression, 0.0f, 1.0f, "%.2f");
        f_slider(app, o, TR("Descompressão"), &ls->decompression, 0.0f, 1.0f, "%.2f");
        f_int(app, o, TR("Iterações da pressão"), &ls->pressure_iterations, 1.0f, 4, 1000);
        f_check(app, o, TR("Tanque no oceano"), &ls->tank_in_ocean); // S15
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Um tanque achatado de FLIP dentro de um oceano: o oceano em volta abre um buraco para ele e fica plano perto das bordas"));
        f_float(app, o, TR("Tolerância da pressão"), &ls->pressure_tolerance, 1e-5f, 1e-6f, 0.1f, "%.0e");
        f_int(app, o, TR("Iterações da viscosidade"), &ls->viscosity_iterations, 1.0f, 1, 500);
        ui_panel_end();
    }
    if (panel("lq_cache", TR("Cache"), true)) {
        f_int(app, o, TR("Quadro inicial"), &ls->frame_start, 1.0f, -100000, 100000);
        f_int(app, o, TR("Quadro final"), &ls->frame_end, 1.0f, -100000, 100000);
        if (ls->frame_end < ls->frame_start) ls->frame_end = ls->frame_start;
        f_int(app, o, TR("Memória (MB)"), &ls->cache_mb, 16.0f, 64, 65536);
        f_check(app, o, TR("Bake no disco"), &ls->bake_to_disk);
        if (ls->bake_to_disk) {
            ui_prop_text(TR("Pasta"), ls->cache_dir, (int)sizeof ls->cache_dir);
            if (!ls->cache_dir[0]) {
                char dir[512];
                liquid_bake_dir(&app->scene, o, dir, sizeof dir);
                igTextDisabled("%s", dir);
            }
        }
        LiquidStats st;
        bool baked = liquid_stats(&app->scene, o, &st) && st.baked;
        float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
        if (!baked) {
            if (ui_button(TR("Bake"), ICON_REC, w)) app_defer(app, bake_deferred, (void*)(intptr_t)o);
        } else if (ui_button(TR("Liberar bake"), ICON_NONE, w)) {
            liquid_free_bake(&app->scene, o);
            app_set_status(app, "%s", TR("Bake do líquido liberado"));
        }
        igSameLine(0.0f, 4.0f * sc);
        if (ui_button(TR("Limpar cache"), ICON_NONE, w)) liquid_reset(&app->scene, o);
        stats(app, o);
        ui_panel_end();
    }
    io_panel(app, o);
}

// --- export / import ------------------------------------------------------------------------------------------------------
static char s_io_path[1024];
static int s_io_kind, s_io_object;

static void export_now(App* app, void* user) {
    (void)user;
    char err[256] = "";
    if (liquid_export_sequence(&app->scene, s_io_object, s_io_path, s_io_kind, task_busy_id(), err, sizeof err))
        app_set_status(app, TR("Líquido exportado: %s"), s_io_path);
    else app_set_status(app, TR("Exportar falhou: %s"), TR(err));
}
static void export_deferred(App* app, void* user) {
    (void)user;
    app_busy_run(app, N_("Exportar o líquido"), s_io_path, TASK_CANCELLABLE, export_now, NULL);
}

static void export_button(App* app, int o, const char* label, int kind, const char* ext, const char* def, float w) {
    if (!ui_button(label, ICON_EXPORT, w)) return;
    snprintf(s_io_path, sizeof s_io_path, "%s", def);
    if (!platform_file_dialog_ext(app->window, true, label, ext, s_io_path, sizeof s_io_path)) return;
    // a sequence: the frame goes where the '#' are (or before the extension)
    if (!strchr(s_io_path, '#')) {
        char* dot = strrchr(s_io_path, '.');
        char tail[64] = "";
        if (dot) snprintf(tail, sizeof tail, "%s", dot), *dot = 0;
        size_t n = strlen(s_io_path);
        snprintf(s_io_path + n, sizeof s_io_path - n, "_####%s", tail);
    }
    s_io_kind = kind, s_io_object = o;
    app_defer(app, export_deferred, NULL);
}

static void io_panel(App* app, int o) {
    if (!panel("lq_io", TR("Exportar e importar"), false)) return;
    float sc = app->ui_scale;
    float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
    export_button(app, o, TR("Partículas (PLY)"), LIQ_EXPORT_PLY, "ply", "liquido_####.ply", w);
    igSameLine(0.0f, 4.0f * sc);
    export_button(app, o, TR("Whitewater (PLY)"), LIQ_EXPORT_PLY_WW, "ply", "whitewater_####.ply", w);
    export_button(app, o, TR("Superfície (VDB)"), LIQ_EXPORT_VDB, "vdb", "liquido_####.vdb", w);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Importar partículas"), ICON_IMPORT, w)) {
        char path[1024] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Partículas (PLY)"), "ply", path, sizeof path)) {
            char err[256] = "";
            int n = liquid_import_points_ply(&app->scene, o, path, err, sizeof err);
            if (n >= 0) app_set_status(app, TR("%d partículas importadas como o líquido inicial"), n);
            else app_set_status(app, TR("Importar falhou: %s"), TR(err));
        }
    }
    if (ui_button(TR("Importar VDB como malha"), ICON_IMPORT, -1.0f)) {
        char path[1024] = "";
        if (platform_file_dialog_ext(app->window, false, TR("OpenVDB"), "vdb", path, sizeof path)) {
            char err[256] = "";
            int ob = liquid_import_vdb_mesh(&app->scene, path, err, sizeof err);
            if (ob >= 0) {
                undo_push(app, N_("Importar VDB"));
                app_set_status(app, "%s", TR("VDB importado como malha"));
            } else app_set_status(app, TR("Importar falhou: %s"), TR(err));
        }
    }
    igTextDisabled("%s", TR("A superfície de cada quadro sai em Arquivo > Exportar > Alembic."));
    ui_panel_end();
}

static void flow_panels(App* app, int o, LiquidSettings* ls) {
    if (!panel("lq_flow", TR("Fluxo"), true)) return;
    static const char* const BEHAVIOR[3] = { N_("Entrada"), N_("Saída"), N_("Geometria") };
    static const char* const SOURCE[2] = { N_("Volume"), N_("Superfície") };
    f_combo(app, o, TR("Comportamento"), &ls->flow_behavior, BEHAVIOR, 3);
    f_check(app, o, TR("Emitir"), &ls->flow_use);
    if (ls->flow_behavior != LIQ_FLOW_OUTFLOW) {
        f_combo(app, o, TR("Fonte"), &ls->flow_source, SOURCE, 2);
        if (ls->flow_source == LIQ_SOURCE_SURFACE) f_float(app, o, TR("Espessura"), &ls->surface_distance, 0.01f, 0.0f, 10.0f, "%.2f m");
        f_check(app, o, TR("Velocidade inicial"), &ls->use_initial_velocity);
        if (ls->use_initial_velocity) {
            f_vec3(app, o, TR("Velocidade"), ls->initial_velocity);
            f_float(app, o, TR("Pela normal"), &ls->normal_factor, 0.05f, -100.0f, 100.0f, "%.2f m/s");
            f_float(app, o, TR("Do objeto"), &ls->source_factor, 0.05f, -10.0f, 10.0f, "%.2f");
        }
        f_float(app, o, TR("Viscosidade (m²/s)"), &ls->flow_viscosity, 0.001f, 0.0f, 100.0f, "%.4g");
        f_float(app, o, TR("Vida"), &ls->flow_lifetime, 0.05f, 0.0f, 1000.0f, "%.2f s");
    }
    ui_panel_end();
}

static void effector_panels(App* app, int o, LiquidSettings* ls) {
    if (!panel("lq_effector", TR("Efetor"), true)) return;
    f_check(app, o, TR("Ativo"), &ls->effector_use);
    f_check(app, o, TR("Inverter (recipiente)"), &ls->effector_invert);
    f_check(app, o, TR("Plano"), &ls->effector_planar);
    f_float(app, o, TR("Espessura da superfície"), &ls->surface_thickness, 0.005f, 0.0f, 10.0f, "%.3f m");
    f_slider(app, o, TR("Atrito"), &ls->effector_friction, 0.0f, 1.0f, "%.2f");
    f_slider(app, o, TR("Adesão"), &ls->effector_adhesion, 0.0f, 1.0f, "%.2f");
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O líquido gruda no objeto e escorre devagar; o objeto ganha o atributo \"wetness\" onde molhou"));
    if (ls->effector_adhesion > 0.0f) f_float(app, o, TR("Tempo para secar"), &ls->effector_dry_time, 0.5f, 0.1f, 3600.0f, "%.1f s");
    f_check(app, o, TR("Flutua (corpo rígido)"), &ls->effector_buoyancy);
    if (ls->effector_buoyancy && app->scene.objects[o].rigid.type != RB_ACTIVE)
        igTextColored(V4(1.0f, 0.7f, 0.3f, 1.0f), "%s", TR("Para flutuar, o objeto precisa de um corpo rígido ativo (aba Física)"));
    ui_panel_end();
}

// --- S15: the ocean ------------------------------------------------------------------------------------------------------
static void ocean_panels(App* app, int o, LiquidSettings* ls) {
    if (panel("lq_ocean", TR("Oceano"), true)) {
        const char* sp[OCEAN_SPECTRUM_COUNT];
        for (int i = 0; i < OCEAN_SPECTRUM_COUNT; i++) sp[i] = ocean_spectrum_name(i);
        f_combo(app, o, TR("Espectro"), &ls->ocean_spectrum, sp, OCEAN_SPECTRUM_COUNT);
        f_float(app, o, TR("Vento"), &ls->ocean_wind, 0.1f, 0.1f, 40.0f, "%.1f m/s");
        f_float(app, o, TR("Direção do vento"), &ls->ocean_direction, 1.0f, -360.0f, 360.0f, "%.0f°");
        if (ls->ocean_spectrum == OCEAN_JONSWAP) f_float(app, o, TR("Pista do vento"), &ls->ocean_fetch, 1.0f, 0.1f, 2000.0f, "%.0f km");
        f_float(app, o, TR("Profundidade"), &ls->ocean_depth, 0.5f, 0.1f, 10000.0f, "%.1f m");
        f_float(app, o, TR("Ondas encrespadas"), &ls->ocean_choppiness, 0.01f, 0.0f, 3.0f, "%.2f");
        f_float(app, o, TR("Amplitude"), &ls->ocean_amplitude, 0.01f, 0.0f, 10.0f, "%.2f");
        f_float(app, o, TR("Cortar ondas menores que"), &ls->ocean_small, 0.01f, 0.0f, 10.0f, "%.2f m");
        f_slider(app, o, TR("Espuma"), &ls->ocean_foam, 0.0f, 1.0f, "%.2f");
        f_slider(app, o, TR("Cobertura da espuma"), &ls->ocean_foam_coverage, 0.0f, 1.0f, "%.2f");
        f_float(app, o, TR("Repetir a cada"), &ls->ocean_loop, 0.1f, 0.0f, 3600.0f, "%.1f s");
        f_int(app, o, TR("Semente"), &ls->ocean_seed, 1.0f, 0, 1000000);
        ui_panel_end();
    }
    if (panel("lq_ocean_tile", TR("Bloco e horizonte"), false)) {
        f_float(app, o, TR("Tamanho do bloco"), &ls->ocean_size, 1.0f, 10.0f, 5000.0f, "%.0f m");
        ui_next_limits(UI_HARD_RANGE);
        f_int(app, o, TR("Resolução"), &ls->ocean_resolution, 1.0f, 16, 1024);
        f_float(app, o, TR("Raio até o horizonte"), &ls->ocean_radius, 10.0f, 10.0f, 100000.0f, "%.0f m");
        f_int(app, o, TR("Anéis"), &ls->ocean_rings, 1.0f, 8, 2048);
        f_int(app, o, TR("Segmentos"), &ls->ocean_segments, 1.0f, 8, 4096);
        f_check(app, o, TR("Seguir a câmera"), &ls->ocean_follow_camera);
        ui_panel_end();
    }
    if (panel("lq_ocean_wake", TR("Rastro"), false)) {
        f_float(app, o, TR("Altura do rastro"), &ls->ocean_wake, 0.01f, 0.0f, 5.0f, "%.2f m");
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Os colisores do líquido que andam na altura do mar deixam o rastro de Kelvin e espuma (0 desliga)"));
        f_float(app, o, TR("Duração do rastro"), &ls->ocean_wake_time, 0.1f, 0.5f, 25.0f, "%.1f s");
        ui_panel_end();
    }
    OceanStats st;
    if (ocean_stats(&app->scene, o, &st))
        igTextDisabled(TR("Altura significativa %.2f m · %d vértices · FFT %.1f ms · vértices e rastro %.1f ms · malha %.1f ms · %d rastro(s), %d tanque(s)"),
                       st.hs, st.verts, st.ms_fft, st.ms_wake, st.ms_mesh, st.wakes, st.tanks);
}

static void draw(App* app, int o) {
    Scene* s = &app->scene;
    LiquidSettings* ls = liquid_settings_of(s, o);
    if (!ls) return;
    if (ui_panel_begin("lq_main", TR("Líquido"), true, NULL)) {
        static const char* const ROLES[4] = { N_("Domínio"), N_("Fluxo"), N_("Efetor"), N_("Oceano") };
        int role = ls->role;
        const char* lab[4] = { TR(ROLES[0]), TR(ROLES[1]), TR(ROLES[2]), TR(ROLES[3]) };
        if (ui_prop_combo(TR("Tipo"), &role, lab, 4) && role != ls->role) {
            LiquidSettings keep = *ls;
            liquid_settings_defaults(ls, role);
            ls->uid = keep.uid; // the runtime stays the same object's
            undo_push(app, N_("Tipo do líquido"));
            changed(app, o);
        }
    }
    ui_panel_end();
    if (ls->role == LIQ_DOMAIN) domain_panels(app, o, ls);
    else if (ls->role == LIQ_OCEAN) ocean_panels(app, o, ls);
    else if (ls->role == LIQ_FLOW) flow_panels(app, o, ls);
    else effector_panels(app, o, ls);
}

// --- presets ----------------------------------------------------------------------------------------------------------------
static void apply_preset(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    int d = liquid_preset_build(s, p->index, app_sim_preset_anchor(app, NULL)); // at the selected object (or the cursor)
    if (d < 0) {
        app_set_status(app, "%s", TR("Sem memória para o líquido"));
        return;
    }
    undo_push(app, N_("Adicionar líquido"));
    app_set_status(app, TR("%s: toque a linha do tempo (Espaço) para simular"), TR(p->name));
}

// S15: Liquids > Ocean, Boat on the Ocean (with the FLIP tank)
static void apply_ocean(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    vec3 at = app_sim_preset_anchor(app, NULL);
    int o = p->index == 0 ? ocean_add(s, at) : ocean_boat_scene(s, at, p->index == 2);
    if (o < 0) {
        app_set_status(app, "%s", TR("Sem memória para o oceano"));
        return;
    }
    scene_select_only(s, o);
    undo_push(app, p->name);
    app_set_status(app, TR("%s: toque a linha do tempo (Espaço)"), TR(p->name));
}

static void apply_quick(App* app, const SimPreset* p) {
    (void)p;
    Scene* s = &app->scene;
    app_set_mode(app, MODE_OBJECT);
    if (liquid_quick(s) < 0) {
        app_set_status(app, "%s", TR("Líquido rápido: selecione as malhas que viram líquido"));
        return;
    }
    undo_push(app, N_("Líquido rápido"));
    app_set_status(app, "%s", TR("Líquido rápido: toque a linha do tempo (Espaço) para simular"));
}

void ui_liquid_register(void) {
    SimPanel p;
    memset(&p, 0, sizeof p);
    p.id = "liquid";
    p.name = N_("Líquido");
    p.icon = ICON_LIQUID;
    p.order = 70;
    p.available = available;
    p.enabled = enabled;
    p.toggle = toggle;
    p.draw = draw;
    app_sim_panel_register(&p);
    static const int ICONS[LQP_COUNT] = { ICON_LIQUID, ICON_LIQUID, ICON_LIQUID, ICON_LQ_FLOW, ICON_LQ_FLOW, ICON_LIQUID,
                                          ICON_LIQUID, ICON_LIQUID, ICON_LQ_FLOW, ICON_LIQUID, ICON_LQ_WAVE, ICON_LQ_WAVE,
                                          ICON_LQ_FLOW, ICON_LIQUID, ICON_LQ_FLOW, ICON_LQ_WAVE, ICON_RB_BODY };
    for (int i = 0; i < LQP_COUNT; i++) {
        SimPreset sp;
        memset(&sp, 0, sizeof sp);
        sp.category = N_("Líquidos");
        sp.name = liquid_preset_name(i);
        sp.hint = liquid_preset_tip(i);
        sp.icon = ICONS[i];
        sp.apply = apply_preset;
        sp.index = i;
        app_sim_preset_register(&sp);
    }
    static const char* const ON[3] = { N_("Oceano"), N_("Barco no oceano"), N_("Barco no oceano com tanque FLIP") };
    static const char* const OT[3] = {
        N_("Mar FFT até o horizonte, com espuma nas cristas"),
        N_("O oceano e um barco que o atravessa deixando o rastro"),
        N_("O barco passa por um tanque achatado de líquido FLIP dentro do oceano: a água espirra em volta do casco"),
    };
    for (int i = 0; i < 3; i++) {
        SimPreset sp;
        memset(&sp, 0, sizeof sp);
        sp.category = N_("Líquidos");
        sp.name = ON[i];
        sp.hint = OT[i];
        sp.icon = ICON_LQ_WAVE;
        sp.apply = apply_ocean;
        sp.index = i;
        app_sim_preset_register(&sp);
    }
    SimPreset q;
    memset(&q, 0, sizeof q);
    q.category = N_("Líquidos");
    q.name = N_("Líquido rápido");
    q.hint = N_("As malhas selecionadas viram água num domínio em volta delas");
    q.icon = ICON_LQ_DOMAIN;
    q.quick = true;
    q.apply = apply_quick;
    q.index = -1;
    app_sim_preset_register(&q);
}
