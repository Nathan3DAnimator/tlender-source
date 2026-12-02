// The simulations' entry points in the UI (app_sim.h, sim.h): the Physics tab buttons and panels, the scene-wide
// Simulations panel, Add > Simulation, Object > Quick Effects and the timeline's cache bar.
#include <stdio.h>
#include <string.h>

#include "app_sim.h"
#include "sim.h"
#include "sim_bake.h"
#include "sim_sdf.h"
#include "simcache.h"
#include "ui.h"

void ui_sim_physics_buttons(App* app) {
    Scene* s = &app->scene;
    int o = s->active;
    if (o < 0 || o >= s->object_count) return;
    float sc = app->ui_scale;
    float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
    int shown = 0;
    for (int i = 0; i < app_sim_panel_count(); i++) {
        const SimPanel* p = app_sim_panel_at(i);
        if (p->available && !p->available(app, o)) continue;
        bool on = p->enabled && p->enabled(app, o);
        if (shown & 1) igSameLine(0.0f, 4.0f * sc);
        char label[160];
        snprintf(label, sizeof label, "%s%s##simbtn_%s", on ? "✕ " : "", TR(p->name), p->id);
        if (ui_button(label, (IconId)p->icon, w) && p->toggle) p->toggle(app, o);
        shown++;
    }
}

static void fmt_bytes(size_t b, char* out, int cap) {
    if (b >= (size_t)1 << 30) snprintf(out, (size_t)cap, "%.2f GB", (double)b / (double)(1u << 30));
    else snprintf(out, (size_t)cap, "%.1f MB", (double)b / (double)(1u << 20));
}

void ui_sim_physics_panels(App* app) {
    Scene* s = &app->scene;
    int o = s->active;
    if (o >= 0 && o < s->object_count)
        for (int i = 0; i < app_sim_panel_count(); i++) {
            const SimPanel* p = app_sim_panel_at(i);
            if (p->available && !p->available(app, o)) continue;
            if (p->enabled && p->enabled(app, o) && p->draw) {
                igPushID_Str(p->id);
                p->draw(app, o);
                igPopID();
            }
        }
    // Scene-wide: every simulation's cache, Bake all.
    int instances = 0;
    for (int t = 0; t < sim_type_count(); t++) {
        const SimType* st = sim_type_at(t);
        if (st->count) instances += st->count(s);
    }
    if (!instances) return;
    if (ui_panel_begin("sim_all", TR("Simulações da cena"), false, NULL)) {
        for (int t = 0; t < sim_type_count(); t++) {
            const SimType* st = sim_type_at(t);
            int n = st->count ? st->count(s) : 0;
            for (int k = 0; k < n; k++) {
                char name[96] = "";
                int obj = -1;
                if (st->instance) st->instance(s, k, name, sizeof name, &obj);
                SimStats stats;
                memset(&stats, 0, sizeof stats);
                if (st->stats) st->stats(s, k, &stats);
                char mem[32];
                fmt_bytes(stats.memory, mem, sizeof mem);
                igText("%s: %s", TR(st->name), name[0] ? name : "-");
                if (st->bake || sim_type_stepped(st)) { // this one's bake into the queue (runs between UI frames)
                    igSameLine(igGetContentRegionAvail().x - 70.0f * app->ui_scale + igGetCursorPosX(), 0.0f);
                    char b[64];
                    snprintf(b, sizeof b, "%s##q%d_%d", TR("Na fila"), t, k);
                    if (igSmallButton(b)) app_sim_queue_one(app, st->id, name);
                    if (igIsItemHovered(0))
                        igSetTooltip("%s", sim_type_stepped(st) ? TR("Põe o bake desta simulação na fila. Roda em segundo plano, grava cada quadro no disco (.tlsim) e, se for interrompido, continua de onde parou.")
                                                                : TR("Põe o bake desta simulação na fila. Este tipo ainda faz o bake de uma vez só, com a barra de progresso."));
                }
                igTextDisabled("  %s%s%d %s, %s, %.2f ms%s", stats.info, stats.info[0] ? " · " : "", stats.frames_cached,
                               TR("quadros"), mem, stats.ms_step, stats.gpu ? " (GPU)" : "");
            }
        }
        float w = (igGetContentRegionAvail().x - 8.0f * app->ui_scale) / 3.0f;
        if (ui_button(TR("Bake de tudo"), ICON_NONE, w)) app_sim_bake_all(app);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Liberar bakes"), ICON_NONE, w)) app_sim_free_all_bakes(app);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Limpar caches"), ICON_NONE, w)) app_sim_reset_all(app);
        { // S2: the colliders as signed distance grids made on the GPU from the skinning (sim_sdf.h)
            igBeginDisabled(!simcol_available());
            bool on = s->sim_gpu_colliders;
            if (igCheckbox(TR("Colisores por SDF na GPU"), &on)) {
                s->sim_gpu_colliders = on;
                undo_push(app, TR("Colisores por SDF na GPU"));
                app_sim_reset_all(app);
            }
            igEndDisabled();
            if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                igSetTooltip("%s", TR("Fumaça, líquido e hair (solvers da GPU) recebem os colisores como grades de distância feitas na GPU. Um personagem com esqueleto sai do skinning da GPU direto para a grade, sem a malha deformada passar pela CPU. Desligado, cada simulação voxeliza os colisores na CPU, como antes."));
        }
        // The bake queue: in the background, a slice per UI frame
        bool active = sim_queue_active();
        float w2 = (igGetContentRegionAvail().x - 4.0f * app->ui_scale) * 0.5f;
        if (ui_button(TR("Bake em segundo plano"), ICON_NONE, w2)) app_sim_queue_all(app);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Põe o bake de todas as simulações na fila. A janela continua respondendo; cada quadro vai para o disco assim que termina."));
        igSameLine(0.0f, 4.0f * app->ui_scale);
        igBeginDisabled(!active);
        if (ui_button(TR("Parar a fila"), ICON_NONE, w2)) app_sim_queue_stop(app);
        igEndDisabled();
        for (int i = 0; i < sim_queue_count(); i++) {
            const SimBakeItem* it = sim_queue_item(i);
            const SimType* st = sim_type_find(it->type);
            char what[96];
            if (it->state == SIM_BAKE_WAITING) snprintf(what, sizeof what, "%s", TR("esperando"));
            else if (it->state == SIM_BAKE_RUNNING && it->stepped) snprintf(what, sizeof what, TR("quadro %d de %d"), it->next - 1, it->end);
            else if (it->state == SIM_BAKE_RUNNING) snprintf(what, sizeof what, "%s", TR("fazendo"));
            else if (it->state == SIM_BAKE_DONE) snprintf(what, sizeof what, "%s", TR("pronto"));
            else if (it->state == SIM_BAKE_STOPPED) snprintf(what, sizeof what, "%s", TR("interrompido"));
            else snprintf(what, sizeof what, "%s: %s", TR("falhou"), TR(it->msg));
            igTextDisabled("  %d. %s: %s · %s", i + 1, st ? TR(st->name) : it->type, it->name, what);
        }
        char used[32], budget[32];
        fmt_bytes(simcache_memory(), used, sizeof used);
        fmt_bytes(simcache_budget(), budget, sizeof budget);
        igTextDisabled(TR("Bakes na memória: %s de %s"), used, budget);
    }
    ui_panel_end();
}

// Add > Simulation: one submenu per category, in registration order.
void ui_sim_add_menu(App* app) {
    const char* done[64];
    int ndone = 0;
    for (int i = 0; i < app_sim_preset_count(); i++) {
        const char* cat = app_sim_preset_at(i)->category;
        bool seen = false;
        for (int k = 0; k < ndone; k++) seen |= strcmp(done[k], cat) == 0;
        if (seen || ndone >= 64) continue;
        done[ndone++] = cat;
        if (!ui_begin_menu((IconId)app_sim_preset_at(i)->icon, TR(cat), true)) continue;
        for (int j = i; j < app_sim_preset_count(); j++) {
            const SimPreset* p = app_sim_preset_at(j);
            if (strcmp(p->category, cat) != 0) continue;
            if (ui_menu_item((IconId)p->icon, TR(p->name), -1, false, true)) p->apply(app, p);
            if (p->hint && igIsItemHovered(0)) igSetTooltip("%s", TR(p->hint));
        }
        ui_end_menu();
    }
}

bool ui_sim_has_presets(void) { return app_sim_preset_count() > 0; }

void ui_sim_add_search(App* app, UiSearch* sr) {
    char text[256];
    for (int i = 0; i < app_sim_preset_count(); i++) {
        const SimPreset* p = app_sim_preset_at(i);
        snprintf(text, sizeof text, "%s %s", TR(p->name), TR(p->category));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, (IconId)p->icon, TR(p->name), TR(p->category))) {
            p->apply(app, p);
            igCloseCurrentPopup();
        }
    }
}

// Object > Quick Effects (Blender's): the presets marked quick, applied to the selected objects.
void ui_sim_quick_effects_menu(App* app) {
    bool any_quick = false;
    for (int i = 0; i < app_sim_preset_count(); i++) any_quick |= app_sim_preset_at(i)->quick;
    if (!any_quick) return;
    bool sel = scene_selected_count(&app->scene) > 0;
    if (!ui_begin_menu(ICON_PHYSICS, TR("Efeitos rápidos"), sel)) return;
    for (int i = 0; i < app_sim_preset_count(); i++) {
        const SimPreset* p = app_sim_preset_at(i);
        if (!p->quick) continue;
        if (ui_menu_item((IconId)p->icon, TR(p->name), -1, false, true)) p->apply(app, p);
        if (p->hint && igIsItemHovered(0)) igSetTooltip("%s", TR(p->hint));
    }
    ui_end_menu();
}

// The timeline's cache bar (Blender's Cache display): one thin strip per simulation instance above y_bottom, each
// frame in the colour of its state.
float ui_sim_timeline_cache(App* app, ImDrawList* dl, float x0, float x1, float f0, float ppf, float y_bottom) {
    Scene* s = &app->scene;
    float sc = app->ui_scale, h = 3.0f * sc, y = y_bottom;
    int first = (int)f0, last = (int)(f0 + (x1 - x0) / (ppf > 1e-6f ? ppf : 1e-6f)) + 1;
    if (last - first > 4096) last = first + 4096;
    uint8_t states[4097];
    float used = 0.0f;
    for (int t = 0; t < sim_type_count(); t++) {
        const SimType* st = sim_type_at(t);
        int n = st->count && st->frame_states ? st->count(s) : 0;
        for (int k = 0; k < n; k++) {
            int cnt = st->frame_states(s, k, first, last - first + 1, states);
            y -= h + 1.0f * sc;
            used += h + 1.0f * sc;
            ImDrawList_AddRectFilled(dl, V2(x0, y), V2(x1, y + h), COL32(0, 0, 0, 60), 0, 0);
            for (int f = 0; f < cnt; f++) {
                if (states[f] == SIM_FRAME_NONE) continue;
                ImU32 c = states[f] == SIM_FRAME_BAKED      ? COL32(240, 160, 60, 230)
                          : states[f] == SIM_FRAME_OUTDATED ? COL32(140, 120, 90, 200)
                                                            : COL32(110, 170, 230, 220);
                float a = x0 + ((float)(first + f) - f0 - 0.5f) * ppf, b = a + ppf;
                if (b < x0 || a > x1) continue;
                ImDrawList_AddRectFilled(dl, V2(a < x0 ? x0 : a, y), V2(b > x1 ? x1 : b, y + h), c, 0, 0);
            }
        }
    }
    return used;
}
