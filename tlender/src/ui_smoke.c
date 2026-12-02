// Fire, smoke and explosions in the UI (app_sim.h): the Physics tab's Volume (a smoke domain's settings, or the
// OpenVDB file of a volume object), Smoke Emitter and Smoke Collider panels, the presets in Add > Simulation > Fire and
// smoke and the quick effects in Object > Quick Effects. The domain panel opens with EmberGen's simple panel (detail,
// combustion, turbulence, dissipation, the fire's color) over the full settings.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "fire_light.h"
#include "kernel/kernel_svm_types.h"
#include "nodes.h"
#include "platform.h"
#include "smoke_presets.h"
#include "smoke_sim.h"
#include "app_simbrush.h"
#include "tasks.h"
#include "ui.h"
#include "vdb.h"
#include "volume_object.h"

#define UNDO_DOMAIN N_("Ajuste da fumaça")

static bool panel(const char* id, const char* label, bool default_open) {
    if (ui_panel_begin(id, label, default_open, NULL)) return true;
    ui_panel_end();
    return false;
}

// Every edit of the settings: an undo step at the end of the drag, and the simulation's cache outdated.
static void edited(App* app, VolumeData* v, bool changed) {
    if (changed && v) v->revision++;
    if (ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
}
static void f_(App* app, VolumeData* v, const char* label, float* x, float speed, float lo, float hi, const char* fmt) {
    edited(app, v, ui_prop_float(label, x, speed, lo, hi, fmt));
}
static void i_(App* app, VolumeData* v, const char* label, int* x, float speed, int lo, int hi) {
    edited(app, v, ui_prop_int(label, x, speed, lo, hi, "%d"));
}
static void b_(App* app, VolumeData* v, const char* label, bool* x) {
    if (ui_prop_check(label, x)) {
        if (v) v->revision++;
        undo_push(app, UNDO_DOMAIN);
    }
}
static void c_(App* app, VolumeData* v, const char* label, uint8_t* x, const char* const* items, int count) {
    int k = *x;
    const char* lab[16];
    for (int i = 0; i < count && i < 16; i++) lab[i] = TR(items[i]);
    if (ui_prop_combo(label, &k, lab, count)) {
        *x = (uint8_t)k;
        if (v) v->revision++;
        undo_push(app, UNDO_DOMAIN);
    }
}

static const char* FIRE_COLORS[SMOKE_FIRE_COUNT] = { N_("Natural"), N_("Quente (gás)"), N_("Explosão"), N_("Azul"), N_("Verde"), N_("Roxo") };

// --- The domain (and the file of a volume object) -------------------------------------------------------------------

static bool vol_available(App* app, int o) { return app->scene.objects[o].type == OBJ_VOLUME; }
static bool vol_enabled(App* app, int o) {
    const VolumeData* v = object_volume_c(&app->scene, &app->scene.objects[o]);
    return v && v->source == VOL_SOURCE_SIM;
}
static void vol_toggle(App* app, int o) { // a simulation <-> an OpenVDB file
    VolumeData* v = object_volume(&app->scene, &app->scene.objects[o]);
    if (!v) return;
    v->source = v->source == VOL_SOURCE_SIM ? VOL_SOURCE_FILE : VOL_SOURCE_SIM;
    v->revision++;
    undo_push(app, N_("Origem do volume"));
}

static void bake_job(App* app, void* user) {
    int o = (int)(intptr_t)user;
    char err[256] = "";
    if (smoke_sim_bake(&app->scene, o, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake da fumaça concluído"));
    else app_set_status(app, "%s: %s", TR("Bake da fumaça"), err[0] ? TR(err) : TR("falhou"));
}

// Between UI frames (app_defer), never inside the ImGui frame: the bake evaluates the scene frame after frame
static void bake_deferred(App* app, void* user) {
    int o = (int)(intptr_t)user;
    if (o < 0 || o >= app->scene.object_count) return;
    app_busy_run(app, N_("Bake da fumaça"), app->scene.objects[o].name, TASK_CANCELLABLE, bake_job, user);
}

// S11: the volume's emission as lights of the Real-Time engine (fire_light.h); any Volume object.
static void draw_fire_light(App* app, SmokeDomain* d) {
    if (!panel("vol_fire_light", TR("Luz do fogo"), false)) return;
    if (ui_prop_float(TR("Iluminar a cena"), &d->fire_light, 0.01f, 0.0f, 1000.0f, "%.3f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
    igSetItemTooltip("%s", TR("No Tempo real, o que o volume emite (fogo, explosão) vira luzes que iluminam a cena, a névoa e a própria "
                              "fumaça. 0 desliga; 1 é o que o volume emite; acima disso, mais forte. O Ray Tracing e o Render X já são "
                              "iluminados pelo fogo sem isto."));
    if (d->fire_light > 0.0f) {
        if (ui_prop_float(TR("Luzes do fogo"), &d->fire_light_count, 0.05f, 1.0f, (float)FIRE_LIGHT_MAX, "%.0f") && ui_prop_edited())
            undo_push(app, UNDO_DOMAIN);
        igSetItemTooltip("%s", TR("Em quantas luzes a emissão é resumida: mais luzes seguem melhor a forma do fogo e custam mais"));
    }
    ui_panel_end();
}

static void draw_file(App* app, int o, VolumeData* v) {
    if (!panel("vol_file", TR("Arquivo OpenVDB"), true)) return;
    ui_prop_label(TR("Arquivo"));
    float w = igGetContentRegionAvail().x;
    igSetNextItemWidth(w - 30.0f * app->ui_scale);
    if (igInputText("##vdbpath", v->path, sizeof v->path, 0, NULL, NULL)) v->revision++;
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Arquivo do volume"));
    igSameLine(0.0f, 4.0f * app->ui_scale);
    if (igButton("...##vdbbrowse", V2(26.0f * app->ui_scale, 0))) {
        char path[TL_VOLUME_PATH_LEN];
        snprintf(path, sizeof path, "%s", v->path);
        if (platform_file_dialog_ext(app->window, false, TR("OpenVDB"), "vdb", path, sizeof path)) {
            snprintf(v->path, sizeof v->path, "%s", path);
            v->sequence = false;
            v->revision++;
            undo_push(app, N_("Arquivo do volume"));
        }
    }
    const char* err = volume_object_error(&app->scene, o);
    if (err[0]) igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", err);
    b_(app, v, TR("Sequência"), &v->sequence);
    if (v->sequence) {
        i_(app, v, TR("Quadro inicial"), &v->frame_start, 0.2f, -100000, 100000);
        i_(app, v, TR("Duração (0: auto)"), &v->frame_duration, 0.2f, 0, 100000);
        i_(app, v, TR("Deslocamento"), &v->frame_offset, 0.2f, -100000, 100000);
        static const char* modes[4] = { N_("Cortar"), N_("Estender"), N_("Repetir"), N_("Vai e volta") };
        c_(app, v, TR("Modo"), &v->sequence_mode, modes, 4);
    }
    f_(app, v, TR("Densidade na vista"), &v->display_density, 0.01f, 0.0f, 100.0f, "%.3f");
    const VolumeGridSet* set = volume_object_grids(&app->scene, o);
    if (set) {
        igTextDisabled("%s:", TR("Grades"));
        for (int i = 0; i < set->count; i++)
            igTextDisabled("  %s (%d %s)", set->grids[i].name, set->grids[i].leaf_count, TR("folhas"));
    }
    ui_panel_end();
}

// The fire's look in the render follows the panel: the Fire, Smoke and Explosion nodes of the domain's materials.
static void set_material_fire_color(Scene* s, int o, int color) {
    for (int k = 0; k < s->objects[o].slot_count; k++) {
        int m = object_material(&s->objects[o], k);
        if (m < 0) continue;
        NodeTree* t = s->materials[m].tree;
        for (int n = 0; n < t->node_count; n++)
            if (t->nodes[n].type == NODE_VOLUME_FIRE || t->nodes[n].type == NODE_VOLUME_SMOKE || t->nodes[n].type == NODE_VOLUME_EXPLOSION)
                t->nodes[n].prop[0] = color;
    }
}

static void draw_domain(App* app, int o) {
    Scene* s = &app->scene;
    VolumeData* v = object_volume(s, &s->objects[o]);
    if (!v) return;
    SmokeDomain* d = &v->smoke;
    vec3 size = v3_scale(s->objects[o].scale, 2.0f);
    float longest = fmaxf(fmaxf(size.x, size.y), size.z);
    if (panel("smoke_simple", TR("Fogo e fumaça"), true)) {
        // EmberGen's simple panel
        SmokeSimple sp;
        smoke_simple_get(d, &sp);
        bool ch = false;
        ch |= ui_prop_slider_float(TR("Detalhe"), &sp.detail, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_slider_float(TR("Combustão"), &sp.combustion, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_slider_float(TR("Turbulência"), &sp.turbulence, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_slider_float(TR("Dissipação"), &sp.dissipation, 0.0f, 1.0f, "%.2f");
        if (ch) smoke_simple_set(d, &sp, longest);
        edited(app, v, ch);
        {
            int fc = d->fire_color;
            const char* lab[SMOKE_FIRE_COUNT];
            for (int i = 0; i < SMOKE_FIRE_COUNT; i++) lab[i] = TR(FIRE_COLORS[i]);
            if (ui_prop_combo(TR("Cor do fogo"), &fc, lab, SMOKE_FIRE_COUNT)) { // the view's and the render's look (no new simulation)
                d->fire_color = (uint8_t)fc;
                set_material_fire_color(s, o, fc);
                undo_push(app, UNDO_DOMAIN);
            }
        }
        if (ui_prop_color(TR("Cor da fumaça"), &d->smoke_color.x)) undo_push(app, UNDO_DOMAIN);
        int vres[3];
        float h;
        vec3 lo;
        smoke_domain_grid(d, size, vres, &h, &lo);
        igTextDisabled("%s: %d x %d x %d (%.1f mm)", TR("Resolução"), vres[0], vres[1], vres[2], h * 1000.0f);
        SimStats st;
        memset(&st, 0, sizeof st);
        smoke_sim_domain_stats(s, o, &st);
        if (st.frames_cached || st.info[0])
            igTextDisabled("%s · %d %s · %.1f MB · %.2f ms%s", st.info, st.frames_cached, TR("quadros"),
                           (double)st.memory / (1024.0 * 1024.0), st.ms_step, st.gpu ? " (GPU)" : "");
        ui_panel_end();
    }
    if (panel("smoke_domain", TR("Domínio"), false)) {
        f_(app, v, TR("Tamanho do voxel"), &d->voxel_size, 0.0005f, 0.0005f, 10.0f, "%.4f m");
        i_(app, v, TR("Resolução máxima"), &d->max_resolution, 1.0f, 8, 1024);
        b_(app, v, TR("Domínio adaptativo"), &d->adaptive);
        if (d->adaptive) {
            i_(app, v, TR("Margem"), &d->adapt_margin, 0.1f, 0, 64);
            f_(app, v, TR("Limiar"), &d->adapt_threshold, 0.0005f, 0.0f, 1.0f, "%.4f");
        }
        static const char* devices[3] = { N_("Automático"), N_("CPU"), N_("GPU") };
        c_(app, v, TR("Dispositivo"), &d->device, devices, 3);
        static const char* adv[3] = { N_("Semi-Lagrangiana"), N_("MacCormack"), N_("BFECC") };
        c_(app, v, TR("Advecção"), &d->advection, adv, 3);
        b_(app, v, TR("Velocidade em 16 bits"), &d->half_velocity);
        ui_next_hard_range(1, 32); // smoke_sim.c steps through a 32-entry array
        i_(app, v, TR("Subpassos"), &d->substeps, 0.05f, 1, 16);
        f_(app, v, TR("Escala do tempo"), &d->time_scale, 0.01f, 0.0f, 10.0f, "%.3f");
        i_(app, v, TR("Iterações da pressão"), &d->pressure_iterations, 0.05f, 1, 16);
        igTextDisabled("%s", TR("Paredes fechadas"));
        static const char* walls[6] = { "-X", "+X", "-Y", "+Y", "-Z", "+Z" };
        for (int k = 0; k < 6; k++) {
            if (k) igSameLine(0.0f, 4.0f * app->ui_scale);
            bool on = (d->closed_walls >> k) & 1;
            char lab[16];
            snprintf(lab, sizeof lab, "%s##wall%d", walls[k], k);
            if (igCheckbox(lab, &on)) {
                d->closed_walls = (uint8_t)(on ? d->closed_walls | (1 << k) : d->closed_walls & ~(1 << k));
                v->revision++;
                undo_push(app, UNDO_DOMAIN);
            }
        }
        ui_panel_end();
    }
    if (panel("smoke_combustion", TR("Combustão"), false)) {
        f_(app, v, TR("Temperatura de ignição"), &d->ignition_temperature, 0.01f, 0.0f, 10.0f, "%.3f");
        f_(app, v, TR("Queima do combustível"), &d->burn_rate, 0.05f, 0.0f, 100.0f, "%.3f");
        f_(app, v, TR("Calor liberado"), &d->heat_release, 0.02f, 0.0f, 50.0f, "%.3f");
        f_(app, v, TR("Ganho de chama"), &d->flame_gain, 0.05f, 0.0f, 100.0f, "%.3f");
        f_(app, v, TR("Ganho de fumaça"), &d->smoke_gain, 0.02f, 0.0f, 50.0f, "%.3f");
        f_(app, v, TR("Expansão do gás"), &d->expansion, 0.02f, 0.0f, 100.0f, "%.3f");
        ui_panel_end();
    }
    if (panel("smoke_forces", TR("Flutuação e decaimento"), false)) {
        f_(app, v, TR("Flutuação pelo calor"), &d->buoyancy_heat, 0.01f, -20.0f, 20.0f, "%.3f");
        f_(app, v, TR("Peso da fumaça"), &d->buoyancy_density, 0.01f, -20.0f, 20.0f, "%.3f");
        f_(app, v, TR("Gravidade"), &d->gravity_scale, 0.01f, -10.0f, 10.0f, "%.3f");
        f_(app, v, TR("Resfriamento"), &d->temperature_cooling, 0.01f, 0.0f, 50.0f, "%.3f");
        f_(app, v, TR("Dissipação da fumaça"), &d->smoke_dissipation, 0.005f, 0.0f, 50.0f, "%.3f");
        f_(app, v, TR("Dissipação da chama"), &d->flame_dissipation, 0.02f, 0.0f, 100.0f, "%.3f");
        f_(app, v, TR("Dissipação do combustível"), &d->fuel_dissipation, 0.01f, 0.0f, 50.0f, "%.3f");
        f_(app, v, TR("Amortecimento"), &d->velocity_damping, 0.01f, 0.0f, 50.0f, "%.3f");
        ui_panel_end();
    }
    if (panel("smoke_detail", TR("Turbulência"), false)) {
        f_(app, v, TR("Vorticidade"), &d->vorticity, 0.01f, 0.0f, 20.0f, "%.3f");
        f_(app, v, TR("Força do ruído"), &d->noise_strength, 0.02f, 0.0f, 200.0f, "%.3f");
        f_(app, v, TR("Escala do ruído"), &d->noise_scale, 0.005f, 0.001f, 100.0f, "%.3f m");
        f_(app, v, TR("Velocidade do ruído"), &d->noise_speed, 0.01f, 0.0f, 20.0f, "%.3f");
        i_(app, v, TR("Oitavas"), &d->noise_octaves, 0.05f, 1, 6);
        f_(app, v, TR("Máscara do ruído"), &d->noise_mask, 0.01f, 0.0f, 1.0f, "%.3f");
        edited(app, v, ui_prop_vec3(TR("Vento"), &d->wind.x, 0.02f, "%.3f", 0));
        // S9: shaping (off at 0)
        f_(app, v, TR("Perturbação"), &d->disturbance, 0.5f, 0.0f, 2000.0f, "%.2f");
        igSetItemTooltip("%s", TR("Empurrões aleatórios pequenos que quebram a superfície lisa do gás sem mudar para onde ele vai: a frente de "
                                  "uma explosão fica turbulenta (m/s²; 0 desliga)"));
        if (d->disturbance > 0.0f) {
            f_(app, v, TR("Tamanho da perturbação"), &d->disturbance_scale, 0.005f, 0.001f, 100.0f, "%.3f m");
            f_(app, v, TR("Só na frente"), &d->disturbance_front, 0.01f, 0.0f, 1.0f, "%.3f");
            igSetItemTooltip("%s", TR("1: só a borda do gás que avança para o ar limpo (a casca da explosão); 0: em todo o gás"));
        }
        f_(app, v, TR("Retalhamento"), &d->shredding, 0.25f, 0.0f, 2000.0f, "%.2f");
        igSetItemTooltip("%s", TR("Empurra o gás ao longo da variação de calor: junta onde a borda é nítida e estica onde é suave, puxando chamas "
                                  "e fumaça quente em línguas (m/s²; 0 desliga)"));
        ui_panel_end();
    }
    if (panel("smoke_look", TR("Look pós-simulação"), false)) {
        // S9: applied to the grids the renders read; the simulation is not run again
        igTextDisabled("%s", TR("Muda o render sem simular de novo"));
        if (ui_prop_float(TR("Ganho da fumaça"), &d->look_density, 0.01f, 0.0f, 100.0f, "%.3f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
        if (ui_prop_float(TR("Contraste da fumaça"), &d->look_contrast, 0.005f, 0.1f, 8.0f, "%.3f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
        igSetItemTooltip("%s", TR("Acima de 1 a fumaça rala some primeiro e o miolo denso fica; abaixo de 1 a fumaça rala ganha corpo"));
        if (ui_prop_float(TR("Ganho da chama"), &d->look_flame, 0.01f, 0.0f, 100.0f, "%.3f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
        if (ui_prop_float(TR("Erosão"), &d->look_erosion, 0.005f, 0.0f, 1.0f, "%.3f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
        igSetItemTooltip("%s", TR("Um ruído tira fumaça: as bordas ficam recortadas e os fios finos somem"));
        if (d->look_erosion > 0.0f)
            if (ui_prop_float(TR("Tamanho da erosão"), &d->look_erosion_scale, 0.005f, 0.005f, 100.0f, "%.3f m") && ui_prop_edited())
                undo_push(app, UNDO_DOMAIN);
        // S31: the toon look
        if (ui_prop_float(TR("Faixas toon"), &d->look_toon, 0.05f, 0.0f, 8.0f, "%.0f") && ui_prop_edited()) undo_push(app, UNDO_DOMAIN);
        igSetItemTooltip("%s", TR("Volume toon: a fumaça, a chama e a temperatura em faixas chapadas, como desenho animado. 0 desliga; de 2 a "
                                  "8 faixas. Vale na vista, no Tempo real e nos renders, sem simular de novo."));
        ui_panel_end();
    }
    if (panel("smoke_display", TR("Exibição"), false)) {
        if (ui_prop_float(TR("Densidade na vista"), &d->display_density, 0.01f, 0.0f, 100.0f, "%.3f") && ui_prop_edited())
            undo_push(app, UNDO_DOMAIN);
        if (ui_prop_float(TR("Brilho da chama"), &d->display_flame, 0.01f, 0.0f, 100.0f, "%.3f") && ui_prop_edited())
            undo_push(app, UNDO_DOMAIN);
        ui_panel_end();
    }
    draw_fire_light(app, d);
    if (panel("smoke_directed", TR("Simulação dirigida"), false)) {
        // S29: the shape target, "hold the frame" and the velocity brush
        igTextDisabled("%s", TR("Forma-alvo"));
        if (igBeginCombo("##smoke_target", d->target_object[0] ? d->target_object : TR("(nenhum)"), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), !d->target_object[0], 0, (ImVec2){ 0, 0 }) && d->target_object[0]) {
                d->target_object[0] = 0;
                v->revision++;
                undo_push(app, UNDO_DOMAIN);
            }
            for (int i = 0; i < s->object_count; i++) {
                const Object* t = &s->objects[i];
                if (i == o || t->type != OBJ_MESH || t->mesh < 0) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(t->name, !strcmp(t->name, d->target_object), 0, (ImVec2){ 0, 0 })) {
                    snprintf(d->target_object, sizeof d->target_object, "%s", t->name);
                    v->revision++;
                    undo_push(app, UNDO_DOMAIN);
                }
                igPopID();
            }
            igEndCombo();
        }
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("A fumaça é levada para dentro da forma desta malha e fica nela (solver da GPU). Uma letra, um rosto, um logotipo."));
        igBeginDisabled(!d->target_object[0]);
        f_(app, v, TR("Velocidade de juntar"), &d->target_strength, 0.02f, 0.0f, 20.0f, "%.2f m/s");
        f_(app, v, TR("Grudar na forma"), &d->target_stick, 0.005f, 0.0f, 1.0f, "%.2f");
        i_(app, v, TR("Começa no quadro"), &d->target_start, 0.2f, -100000, 100000);
        i_(app, v, TR("Peso cheio no quadro"), &d->target_full, 0.2f, -100000, 100000);
        i_(app, v, TR("Solta no quadro"), &d->target_release, 0.2f, 0, 100000);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("A partir deste quadro a forma deixa de segurar a fumaça. 0: nunca solta."));
        igEndDisabled();
        igSeparator();
        igTextDisabled("%s", TR("Segurar o quadro"));
        i_(app, v, TR("Segurar até o quadro"), &d->hold_frame, 0.2f, 0, 100000);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Até este quadro o movimento da fumaça fica travado; nele, ela é solta. 0: desligado."));
        igBeginDisabled(d->hold_frame <= 0);
        f_(app, v, TR("Quanto segura"), &d->hold_amount, 0.005f, 0.0f, 1.0f, "%.2f");
        igEndDisabled();
        igSeparator();
        igTextDisabled("%s", TR("Pincel de velocidade"));
        SimBrushSettings* sb = app_simbrush_settings();
        bool armed = app_simbrush_armed();
        if (ui_button(armed ? TR("Parar de pintar") : TR("Pintar o rumo na Vista 3D"), ICON_NONE, igGetContentRegionAvail().x))
            app_simbrush_arm(app, !armed, o);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Com a simulação tocando, arraste na Vista 3D: o traço vira uma força animada (um Empty com campo de vento e keys) e a simulação roda de novo seguindo o traço. Com a timeline parada, o traço é espalhado pelos quadros seguintes."));
        ui_prop_float(TR("Força do traço"), &sb->strength, 0.1f, 0.0f, 200.0f, "%.1f");
        ui_prop_float(TR("Alcance do traço"), &sb->radius, 0.01f, 0.01f, 100.0f, "%.2f m");
        ui_prop_int(TR("Quadros com a timeline parada"), &sb->still_frames, 0.2f, 1, 1000, "%d");
        ui_panel_end();
    }
    if (panel("smoke_cache", TR("Cache"), true)) {
        i_(app, v, TR("Quadro inicial"), &d->frame_start, 0.2f, -100000, 100000);
        i_(app, v, TR("Quadro final"), &d->frame_end, 0.2f, -100000, 100000);
        if (ui_prop_int(TR("Memória (MB)"), &d->cache_budget_mb, 4.0f, 16, 1 << 20, "%d") && ui_prop_edited())
            undo_push(app, UNDO_DOMAIN);
        b_(app, NULL, TR("VDB em 16 bits"), &d->bake_half);
        char dir[300];
        smoke_sim_bake_dir(s, o, dir, sizeof dir);
        igTextDisabled("%s: %s", TR("Pasta do bake"), dir);
        float w = (igGetContentRegionAvail().x - 4.0f * app->ui_scale) * 0.5f;
        bool baked = smoke_sim_is_baked(s, o);
        if (ui_button(baked ? TR("Bake (de novo)") : TR("Bake"), ICON_NONE, w))
            app_defer(app, bake_deferred, (void*)(intptr_t)o);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Liberar bake"), ICON_NONE, w)) {
            smoke_sim_free_bake(s, o);
            app_set_status(app, "%s", TR("Bake da fumaça liberado"));
        }
        if (ui_button(TR("Recomeçar a simulação"), ICON_NONE, -1.0f)) smoke_sim_reset(s, o);
        if (ui_button(TR("Exportar o quadro em VDB..."), ICON_NONE, -1.0f)) {
            char path[1024];
            snprintf(path, sizeof path, "%s_%04d.vdb", s->objects[o].name, s->frame_current);
            char err[256] = "";
            if (platform_file_dialog_ext(app->window, true, TR("OpenVDB"), "vdb", path, sizeof path)) {
                if (smoke_sim_export_vdb(s, o, path, d->bake_half, err, sizeof err)) app_set_status(app, "%s %s", TR("Salvo:"), path);
                else app_set_status(app, "%s", err[0] ? TR(err) : TR("Nada para exportar neste quadro"));
            }
        }
        ui_panel_end();
    }
}

static void vol_draw(App* app, int o) {
    VolumeData* v = object_volume(&app->scene, &app->scene.objects[o]);
    if (!v) return;
    draw_domain(app, o);
}

// The file panel of a volume object that is not a simulation (always shown: no button turns it on)
static bool file_available(App* app, int o) { return vol_available(app, o) && !vol_enabled(app, o); }
static bool file_enabled(App* app, int o) {
    const VolumeData* v = object_volume_c(&app->scene, &app->scene.objects[o]);
    return v && v->source == VOL_SOURCE_FILE;
}
static void file_draw(App* app, int o) {
    VolumeData* v = object_volume(&app->scene, &app->scene.objects[o]);
    if (v) {
        draw_file(app, o, v);
        draw_fire_light(app, &v->smoke); // S11: a VDB's fire lights the scene too
    }
}

// --- Emitters and colliders -----------------------------------------------------------------------------------------

static bool emitter_available(App* app, int o) {
    int t = app->scene.objects[o].type;
    return t == OBJ_MESH || t == OBJ_EMPTY || t == OBJ_CURVE;
}
static bool emitter_enabled(App* app, int o) { return app->scene.objects[o].smoke.emit; }
static void emitter_toggle(App* app, int o) {
    SmokeObject* so = &app->scene.objects[o].smoke;
    if (!so->emit && !so->collide) smoke_object_defaults(so);
    so->emit = !so->emit;
    if (so->emit && app->scene.objects[o].type == OBJ_EMPTY && so->shape == SMOKE_SHAPE_MESH) so->shape = SMOKE_SHAPE_SPHERE;
    if (so->emit && app->scene.objects[o].type == OBJ_CURVE) so->shape = SMOKE_SHAPE_CURVE;
    undo_push(app, N_("Emissor de fumaça"));
}
static bool collider_enabled(App* app, int o) { return app->scene.objects[o].smoke.collide; }
static void collider_toggle(App* app, int o) {
    SmokeObject* so = &app->scene.objects[o].smoke;
    if (!so->emit && !so->collide) smoke_object_defaults(so);
    so->collide = !so->collide;
    undo_push(app, N_("Colisor de fumaça"));
}

static void emitter_draw(App* app, int o) {
    SmokeObject* e = &app->scene.objects[o].smoke;
    if (!panel("smoke_emitter", TR("Emissor de fumaça"), true)) return;
    static const char* shapes[SMOKE_SHAPE_COUNT] = { N_("Malha"),   N_("Esfera"),   N_("Caixa"),     N_("Cilindro"), N_("Cone"),
                                                     N_("Toro"),    N_("Cápsula"),  N_("Partículas"), N_("Curva") };
    c_(app, NULL, TR("Forma"), &e->shape, shapes, SMOKE_SHAPE_COUNT);
    static const char* modes[3] = { N_("Somar"), N_("Máximo"), N_("Substituir") };
    c_(app, NULL, TR("Modo"), &e->mode, modes, 3);
    f_(app, NULL, TR("Densidade"), &e->density, 0.01f, 0.0f, 1000.0f, "%.3f");
    f_(app, NULL, TR("Temperatura"), &e->temperature, 0.01f, -100.0f, 100.0f, "%.3f");
    f_(app, NULL, TR("Combustível"), &e->fuel, 0.01f, 0.0f, 1000.0f, "%.3f");
    f_(app, NULL, TR("Chama"), &e->flame, 0.01f, 0.0f, 1000.0f, "%.3f");
    f_(app, NULL, TR("Expansão"), &e->expansion, 0.02f, 0.0f, 1000.0f, "%.3f");
    if (e->shape == SMOKE_SHAPE_MESH) f_(app, NULL, TR("Espessura da superfície"), &e->surface_thickness, 0.002f, 0.0f, 10.0f, "%.3f m");
    if (e->shape == SMOKE_SHAPE_PARTICLES) f_(app, NULL, TR("Raio das partículas"), &e->particle_radius, 0.002f, 0.0f, 10.0f, "%.3f m");
    igTextDisabled("%s", TR("Velocidade"));
    f_(app, NULL, TR("Pela normal"), &e->velocity_normal, 0.02f, -1000.0f, 1000.0f, "%.3f m/s");
    f_(app, NULL, TR("Do movimento"), &e->velocity_factor, 0.01f, -10.0f, 10.0f, "%.3f");
    edited(app, NULL, ui_prop_vec3(TR("Inicial"), &e->velocity.x, 0.05f, "%.3f", 0));
    f_(app, NULL, TR("Influência"), &e->velocity_influence, 0.01f, 0.0f, 1.0f, "%.3f");
    igTextDisabled("%s", TR("Variação"));
    f_(app, NULL, TR("Ruído"), &e->noise, 0.01f, 0.0f, 1.0f, "%.3f");
    f_(app, NULL, TR("Escala do ruído"), &e->noise_scale, 0.005f, 0.001f, 100.0f, "%.3f m");
    igTextDisabled("%s", TR("Quando"));
    i_(app, NULL, TR("Quadro inicial"), &e->frame_start, 0.2f, -100000, 100000);
    i_(app, NULL, TR("Quadro final"), &e->frame_end, 0.2f, -100000, 100000);
    f_(app, NULL, TR("Intervalo das rajadas"), &e->burst_interval, 0.01f, 0.0f, 1000.0f, "%.3f s");
    f_(app, NULL, TR("Duração da rajada"), &e->burst_duration, 0.005f, 0.0f, 1000.0f, "%.3f s");
    ui_panel_end();
}

static void collider_draw(App* app, int o) {
    SmokeObject* e = &app->scene.objects[o].smoke;
    if (!panel("smoke_collider", TR("Colisor de fumaça"), true)) return;
    f_(app, NULL, TR("Atrito"), &e->collider_friction, 0.01f, 0.0f, 1.0f, "%.3f");
    igTextDisabled("%s", TR("A malha (fechada) bloqueia o gás e o empurra quando se move."));
    ui_panel_end();
}

// --- Presets -----------------------------------------------------------------------------------------------------------

static void preset_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    int dom = smoke_preset_apply(s, p->index, app_sim_preset_anchor(app, NULL), NULL); // at the selected object (or the cursor)
    if (dom < 0) return;
    undo_push(app, N_("Adicionar efeito de fumaça"));
    app_set_status(app, "%s: %s", TR("Efeito adicionado"), TR(p->name));
}

static void quick_apply(App* app, const SimPreset* p) {
    Scene* s = &app->scene;
    int sel[256], n = 0;
    for (int i = 0; i < s->object_count && n < 256; i++)
        if (s->objects[i].selected) sel[n++] = i;
    int dom = p->index == 3 ? smoke_magic_trail(s, sel, n) : smoke_quick_effect(s, p->index, sel, n); // (3: S31's magic trail)
    if (dom < 0) {
        app_set_status(app, "%s", TR("Selecione malhas ou curvas para emitir"));
        return;
    }
    undo_push(app, p->name);
    app_set_status(app, "%s: %s", TR(p->name), s->objects[dom].name);
}

static int preset_icon(int kind) { return kind == SMOKE_KIND_FIRE ? ICON_SIM_FIRE : kind == SMOKE_KIND_EXPLOSION ? ICON_SIM_EXPLOSION : ICON_SIM_SMOKE; }

void ui_smoke_register(void) {
    SimPanel vol = { "smoke_domain", N_("Simular fumaça"), ICON_SMOKE_DOMAIN, 60, vol_available, vol_enabled, vol_toggle, vol_draw };
    SimPanel file = { "volume_file", N_("Arquivo OpenVDB"), ICON_VOLUME, 61, file_available, file_enabled, vol_toggle, file_draw };
    SimPanel em = { "smoke_emitter", N_("Emissor de fumaça"), ICON_SMOKE_EMITTER, 62, emitter_available, emitter_enabled,
                    emitter_toggle, emitter_draw };
    SimPanel co = { "smoke_collider", N_("Colisor de fumaça"), ICON_SMOKE_COLLIDER, 63, emitter_available, collider_enabled,
                    collider_toggle, collider_draw };
    app_sim_panel_register(&vol);
    app_sim_panel_register(&file);
    app_sim_panel_register(&em);
    app_sim_panel_register(&co);
    static const char* quick_names[4] = { N_("Fumaça rápida"), N_("Fogo rápido"), N_("Explosão rápida"), N_("Rastro mágico") };
    static const char* quick_hints[4] = { N_("Os objetos selecionados soltam fumaça (cria o domínio em volta)"),
                                          N_("Os objetos selecionados pegam fogo (cria o domínio em volta)"),
                                          N_("Os objetos selecionados explodem (cria o domínio em volta)"),
                                          N_("Os objetos selecionados deixam um rastro de fogo mágico por onde passam (cria o domínio em volta "
                                             "do caminho da animação)") };
    for (int k = 0; k < 4; k++) {
        SimPreset q = { N_("Fogo e fumaça"), quick_names[k], quick_hints[k], preset_icon(k == 3 ? SMOKE_KIND_FIRE : k), true, quick_apply, k };
        app_sim_preset_register(&q);
    }
    for (int i = 0; i < smoke_preset_count(); i++) {
        const SmokePresetDef* d = smoke_preset_at(i);
        SimPreset p = { N_("Fogo e fumaça"), d->name, d->hint, preset_icon(d->kind), false, preset_apply, i };
        app_sim_preset_register(&p);
    }
}
