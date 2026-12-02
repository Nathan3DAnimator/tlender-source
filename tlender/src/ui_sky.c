// The sky and the rain in the interface (sky.h, rain.h): the World tab's Sky panel (presets, the sun object, the
// bake's numbers) and Rain panel, and the Add > Simulation presets (Sky and Weather).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_sim.h"
#include "i18n.h"
#include "icons_raster.h"
#include "nodes.h"
#include "rain.h"
#include "rain_gpu.h"
#include "rain_obj.h"
#include "scene.h"
#include "sky.h"
#include "ui.h"

#define V2(x, y) ((ImVec2_c){ (x), (y) })

// ui_world.c (wave 0.11)
void ui_world_presets_panel(App* app);
void ui_world_sky_fields(App* app, Node* n);
void ui_world_weather_panels(App* app);

static void after_edit(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

// A sun lamp's rotation so that its +Z (the direction it shines from, sky.h) points along d.
static void lamp_rotation_towards(vec3 d, vec3* rot) {
    float a = acosf(fminf(fmaxf(d.z, -1.0f), 1.0f));
    float g = atan2f(d.x, -d.y);
    *rot = v3(a, 0.0f, g);
}

// A sun lamp that the World's Sky follows (its Sun Position: Object), placed where the sky's sun is now.
static void make_sun(App* app, int node) {
    Scene* s = &app->scene;
    Node* n = &s->world.tree->nodes[node];
    SkyParams p;
    sky_context_set(s);
    sky_params_from_node(n, &p);
    sky_context_clear();
    int o = scene_add_light_type(s, v3(0, 0, 8.0f), LIGHT_SUN);
    if (o < 0) return;
    Object* ob = &s->objects[o];
    snprintf(ob->name, sizeof ob->name, "%s", "Sol");
    lamp_rotation_towards(sky_dir_from_angles(p.sun_elevation, p.sun_rotation), &ob->rot);
    ob->light_power_w = 5.0f;
    ob->light_angle = p.sun_size;
    snprintf(n->image, sizeof n->image, "%s", ob->name);
    n->prop[1] = SKY_SUN_OBJECT;
    scene_update_world(s);
    undo_push(app, N_("Sol que segue o céu"));
}

// The views in Material Preview show the Scene World after a sky preset (their studio HDRI hid the new sky: the preset
// seemed to do nothing there).
static void show_scene_world(App* app) {
    for (int i = -1; i < TL_MAX_VIEW3D; i++) {
        View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        if (v && v->shading == VP_MATERIAL) v->shade.scene_world = true;
    }
}

static void sky_panel(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!ui_panel_begin("##r3sky", TR("Céu"), true, NULL)) {
        ui_panel_end();
        return;
    }
    (void)sc; // the presets moved to their own panel (ui_world.c, wave 0.11)
    int node = sky_world_node(s->world.tree);
    if (node < 0) {
        igTextDisabled(TR("O mundo não tem um node Céu: escolha uma predefinição."));
        ui_panel_end();
        return;
    }
    Node* n = &s->world.tree->nodes[node];
    if (n->type == NODE_SKY) {
        if (n->prop[1] == SKY_SUN_OBJECT) {
            ui_prop_label(TR("Objeto do sol"));
            igSetNextItemWidth(-1);
            if (igBeginCombo("##skysunobj", n->image[0] ? n->image : TR("(nenhum)"), 0)) {
                for (int i = 0; i < s->object_count; i++) {
                    const Object* o = &s->objects[i];
                    if (o->type != OBJ_LIGHT) continue;
                    if (igSelectable_Bool(o->name, strcmp(o->name, n->image) == 0, 0, V2(0, 0))) {
                        snprintf(n->image, sizeof n->image, "%s", o->name);
                        undo_push(app, N_("Objeto do sol"));
                    }
                }
                igEndCombo();
            }
            igSetItemTooltip(TR("Girar esta luz move o sol do céu (anime a rotação dela para um ciclo de dia e noite). A cor e a "
                                "força dela seguem a atmosfera; o disco do sol só aparece para a câmera."));
        }
        if (ui_button(TR("Criar sol que segue o céu"), ICON_SKY_SUN, -1)) make_sun(app, node);
        igSetItemTooltip(TR("Uma luz Sol na direção do sol do céu, que passa a controlar o céu (posição do sol: Objeto)"));
        ui_world_sky_fields(app, n); // the sun, the atmosphere, the moon and the night (ui_world.c)
    }
    SkyStats st = sky_stats();
    if (st.bakes)
        igTextDisabled(TR("Último céu: %d x %d%s, %.0f ms"), st.last_width, st.last_height, st.last_clouds ? TR(" com nuvens") : "",
                       st.last_seconds * 1000.0);
    ui_panel_end();
}

static bool fprop(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt, const char* tip) {
    bool ch = ui_prop_float(label, v, speed, lo, hi, fmt);
    if (tip) igSetItemTooltip("%s", tip);
    after_edit(app, N_("Chuva"));
    return ch;
}

static void rain_panel(App* app) {
    Scene* s = &app->scene;
    RainSettings* r = &s->rain;
    float sc = app->ui_scale;
    bool on = r->enabled;
    bool open = ui_panel_begin("##r3rain", TR("Chuva"), true, &on);
    if (on != r->enabled) {
        if (on && r->intensity <= 0.0f) {
            rain_settings_default(r);
            r->start_frame = (float)s->frame_start;
        }
        r->enabled = on;
        rain_map_invalidate(s);
        undo_push(app, on ? N_("Ligar a chuva") : N_("Desligar a chuva"));
    }
    if (!open) {
        ui_panel_end();
        return;
    }
    igTextDisabled(TR("Predefinições"));
    float avail = igGetContentRegionAvail().x;
    float bw = (avail - 2 * 4 * sc) / 3;
    for (int i = 0; i < RAIN_PRESET_COUNT; i++) {
        if (i % 3) igSameLine(0, 4 * sc);
        igPushID_Int(100 + i);
        if (ui_button(TR(rain_preset_name(i)), ICON_RAIN, bw)) {
            if (rain_preset_apply(s, i)) undo_push(app, N_("Predefinição de chuva"));
        }
        igSetItemTooltip("%s", TR(rain_preset_tip(i)));
        igPopID();
    }
    if (!r->enabled) {
        igTextDisabled(TR("Ligue a chuva no cabeçalho do painel."));
        ui_panel_end();
        return;
    }
    static const char* const KINDS[] = { N_("Chuva"), N_("Neve") };
    const char* kinds[2] = { TR(KINDS[0]), TR(KINDS[1]) };
    int kind = r->kind;
    if (ui_prop_combo(TR("Tipo"), &kind, kinds, 2)) {
        r->kind = kind;
        rain_map_invalidate(s);
        undo_push(app, N_("Chuva"));
    }
    bool snow = r->kind == RAIN_KIND_SNOW;
    igSeparatorText(snow ? TR("Flocos") : TR("Gotas"));
    fprop(app, TR("Intensidade (mm/h)"), &r->intensity, 0.5f, 0.0f, 300.0f, "%.1f",
          snow ? TR("Água equivalente: 0,5 fraca, 2 moderada, 5 ou mais nevasca. Quantos flocos caem e quão rápido a neve junta")
               : TR("1 garoa, 5 fraca, 20 moderada, 50 forte, 100 tempestade: quantas gotas caem e quão rápido tudo molha"));
    if (snow) {
        if (fprop(app, TR("Tamanho dos flocos (mm)"), &r->flake_size, 0.1f, 1.0f, 30.0f, "%.1f",
                  TR("Flocos maiores (agregados de cristais) caem um pouco mais rápido: ~1 m/s")))
            rain_map_invalidate(s);
        fprop(app, TR("Oscilação"), &r->sway, 0.01f, 0.0f, 1.0f, "%.2f", TR("O vaivém dos flocos enquanto caem"));
    }
    if (!snow) fprop(app, TR("Tamanho das gotas (mm)"), &r->drop_size, 0.05f, 0.3f, 6.0f, "%.2f", TR("Gotas maiores caem mais rápido"));
    float deg = r->wind_dir * 57.29578f;
    if (ui_prop_float(TR("Direção do vento"), &deg, 1.0f, -360.0f, 360.0f, "%.0f°")) r->wind_dir = deg / 57.29578f, rain_map_invalidate(s);
    after_edit(app, N_("Chuva"));
    if (fprop(app, TR("Vento (m/s)"), &r->wind_speed, 0.1f, 0.0f, 40.0f, "%.1f", TR("Inclina a chuva: paredes do lado do vento molham")))
        rain_map_invalidate(s);
    fprop(app, TR("Raio das gotas (m)"), &r->radius, 0.5f, 2.0f, 200.0f, "%.1f", TR("As gotas são desenhadas até esta distância da câmera"));
    fprop(app, TR("Brilho das gotas"), &r->brightness, 0.02f, 0.0f, 10.0f, "%.2f", NULL);
    fprop(app, TR("Comprimento dos rastros"), &r->streak_length, 0.02f, 0.0f, 10.0f, "%.2f", TR("O desfoque de movimento das gotas"));
    bool uf = r->use_fields;
    if (ui_prop_check(TR("Campos de força"), &uf)) {
        r->use_fields = uf;
        undo_push(app, N_("Chuva"));
    }
    igSetItemTooltip(TR("A chuva e a neve seguem os campos de força da cena (vento, turbulência, vórtice...): o empurrão de cada "
                        "campo em 1 s vira o vento que leva as gotas, integrado ao longo da queda"));
    if (r->use_fields)
        fprop(app, TR("Peso dos campos"), &r->field_weight, 0.01f, 0.0f, 20.0f, "%.2f", TR("O quanto os campos de força levam as gotas"));
    if (!snow) {
        fprop(app, TR("Respingos"), &r->splashes, 0.01f, 0.0f, 1.0f, "%.2f",
              TR("Coroas de água onde as gotas batem: redondas onde a gota cai reta, esticadas e jogadas para a frente onde cai "
                 "inclinada (um telhado, uma parede no vento), maiores na água"));
        fprop(app, TR("Tamanho dos respingos"), &r->splash_scale, 0.01f, 0.0f, 5.0f, "%.2f", NULL);
        fprop(app, TR("Goteiras"), &r->drips, 0.01f, 0.0f, 1.0f, "%.2f",
              TR("Gotas que caem das beiradas onde a água escorre (as calhas de um telhado ondulado)"));
    }
    if (snow) {
        igSeparatorText(TR("Neve nas superfícies"));
        fprop(app, TR("Acúmulo"), &r->snow_cover, 0.01f, 0.0f, 1.0f, "%.2f",
              TR("A neve que junta nas superfícies que ela alcança, viradas para cima (0: só caem flocos)"));
        fprop(app, TR("Tempo para cobrir (s)"), &r->cover_time, 1.0f, 0.0f, 36000.0f, "%.0f",
              TR("Quanto a neve leva para cobrir tudo numa neve moderada (mais rápido numa nevasca)"));
        float ang = r->cover_angle * 57.29578f;
        if (ui_prop_float(TR("Ângulo máximo"), &ang, 0.5f, 0.0f, 90.0f, "%.0f°")) r->cover_angle = ang / 57.29578f;
        igSetItemTooltip(TR("Superfícies mais inclinadas que isto não guardam neve"));
        after_edit(app, N_("Chuva"));
        fprop(app, TR("Altura mínima (m)"), &r->cover_height, 0.1f, -10000.0f, 10000.0f, "%.1f", TR("Abaixo desta altura não junta neve"));
        bool sa = r->snow_all;
        if (ui_prop_check(TR("Nevar em todos os materiais"), &sa)) {
            r->snow_all = sa;
            undo_push(app, N_("Chuva"));
        }
        igSetItemTooltip(TR("Todo material ganha a neve por cima onde ela junta. Desligado: só os materiais com o node Shader com neve"));
    }
    igSeparatorText(TR("Superfícies"));
    bool wa = r->wet_all;
    if (ui_prop_check(TR("Molhar todos os materiais"), &wa)) {
        r->wet_all = wa;
        undo_push(app, N_("Chuva"));
    }
    igSetItemTooltip(TR("Todo material escurece, fica brilhante e ganha poças onde a chuva alcança. Desligado: só os materiais com "
                        "os nodes Superfície molhada ou Informações da chuva"));
    fprop(app, TR("Molhado"), &r->wetness, 0.01f, 0.0f, 1.0f, "%.2f", NULL);
    fprop(app, TR("Tempo para molhar (s)"), &r->wet_time, 0.1f, 0.0f, 600.0f, "%.1f", NULL);
    fprop(app, TR("Poças"), &r->puddles, 0.01f, 0.0f, 1.0f, "%.2f", TR("Quanta água as poças guardam (onde a água realmente junta)"));
    fprop(app, TR("Tempo para encher (s)"), &r->puddle_time, 0.1f, 0.0f, 600.0f, "%.1f", NULL);
    if (fprop(app, TR("Profundidade das poças (m)"), &r->puddle_depth, 0.001f, 0.001f, 0.5f, "%.3f",
              TR("A altura do relevo miúdo do chão: poças maiores e mais espalhadas")))
        rain_map_invalidate(s);
    if (fprop(app, TR("Escala do relevo (m)"), &r->puddle_scale, 0.05f, 0.05f, 50.0f, "%.2f", TR("O tamanho das poças em chão plano")))
        rain_map_invalidate(s);
    fprop(app, TR("Tempo para secar (s)"), &r->dry_time, 0.1f, 0.0f, 3600.0f, "%.1f",
          TR("Quanto uma superfície que a chuva deixou de alcançar (um telhado movido sobre ela durante a reprodução) leva para secar"));
    fprop(app, TR("Água escorrendo"), &r->streaks, 0.01f, 0.0f, 1.0f, "%.2f", TR("Filetes de água descendo nas rampas e paredes"));
    fprop(app, TR("Gotas nas paredes e janelas"), &r->drops, 0.01f, 0.0f, 1.0f, "%.2f",
          TR("Gotas que ficam e gotas que escorrem deixando um rastro, nos vidros e paredes que a chuva alcança (com Molhar todos os "
             "materiais; sem a chuva, use o node Gotas escorrendo)"));
    fprop(app, TR("Tamanho das gotas nas paredes (m)"), &r->drop_scale, 0.0005f, 0.001f, 0.2f, "%.4f", NULL);
    fprop(app, TR("Ondulações"), &r->ripples, 0.01f, 0.0f, 3.0f, "%.2f", TR("Anéis nas poças onde as gotas caem"));
    fprop(app, TR("Quadro inicial"), &r->start_frame, 1.0f, -100000.0f, 100000.0f, "%.0f", TR("Antes dele tudo está seco"));
    igSeparatorText(TR("Objetos que se movem"));
    bool ow = r->own_wet;
    if (ui_prop_check(TR("Molhado próprio"), &ow)) {
        r->own_wet = ow;
        undo_push(app, N_("Chuva"));
    }
    igSetItemTooltip(TR("Um objeto que se move (um personagem com armature, algo animado) leva o próprio molhado: molha onde a "
                        "chuva o alcança, sai da chuva molhado e pingando e seca aos poucos. Simulado quadro a quadro (pular na "
                        "timeline simula os quadros do meio)"));
    if (r->own_wet && !snow)
        fprop(app, TR("Gotas com física"), &r->drop_physics, 0.01f, 0.0f, 1.0f, "%.2f",
              TR("Gotas que grudam e escorrem nos objetos que se movem: a gravidade e a aceleração do objeto (a inércia: quem "
                 "começa a correr deixa as gotas para trás, quem para joga as gotas para a frente); as que soltam caem"));
    if (s->active >= 0 && s->active < s->object_count && object_has_mesh(&s->objects[s->active])) {
        Object* o = &s->objects[s->active];
        igTextDisabled(TR("Objeto ativo: %s"), o->name);
        static const char* const MODES[] = { N_("Automático"), N_("Molhado próprio"), N_("Pelo mapa"), N_("Nunca molha") };
        const char* modes[4] = { TR(MODES[0]), TR(MODES[1]), TR(MODES[2]), TR(MODES[3]) };
        int md = o->rain.mode;
        if (ui_prop_combo(TR("Na chuva"), &md, modes, 4)) {
            o->rain.mode = (uint8_t)md;
            rain_map_invalidate(s);
            undo_push(app, N_("Chuva no objeto"));
        }
        igSetItemTooltip(TR("Automático: o molhado próprio se ele se move (armature ou muda com a timeline), o do mapa se fica "
                            "parado. Nunca molha: algo abrigado"));
        ui_prop_float(TR("Secagem do objeto (s)"), &o->rain.dry_time, 0.5f, 0.0f, 36000.0f, "%.1f");
        igSetItemTooltip(TR("Quanto ele leva para secar fora da chuva (0: o Tempo para secar da chuva)"));
        after_edit(app, N_("Chuva no objeto"));
        ui_prop_float(TR("Porosidade"), &o->rain.porosity, 0.01f, 0.0f, 1.0f, "%.2f");
        igSetItemTooltip(TR("Quanto ele absorve a água: molha mais rápido, seca mais devagar e escurece mais (tecido, madeira, "
                            "pelo); 0: vidro, metal, plástico"));
        after_edit(app, N_("Chuva no objeto"));
        RainObjInfo info[64];
        int n = rain_obj_info(s, info, 64);
        for (int k = 0; k < n; k++)
            if (info[k].object == s->active)
                igTextDisabled(TR("Molhado %.0f%% (máx. %.0f%%), %d gotas (%d escorrendo), %d caindo, %.1f ms"), info[k].wet_avg * 100.0f,
                               info[k].wet_max * 100.0f, info[k].drops, info[k].running, info[k].falling, info[k].ms);
    }
    igSeparatorText(TR("Mapa"));
    if (fprop(app, TR("Área (m)"), &r->area, 0.5f, 0.0f, 4000.0f, "%.1f", TR("Lado do quadrado coberto pelo mapa (0: as malhas visíveis)")))
        rain_map_invalidate(s);
    ui_next_limits(UI_HARD_RANGE); // rain.c: the map up to 4096 (memory)
    if (ui_prop_int(TR("Resolução"), &r->resolution, 8.0f, 64, 4096, "%d")) rain_map_invalidate(s);
    after_edit(app, N_("Chuva"));
    bool st = r->static_map;
    if (ui_prop_check(TR("Mapa estático"), &st)) {
        r->static_map = st;
        undo_push(app, N_("Chuva"));
    }
    igSetItemTooltip(TR("Não refaz o mapa a cada quadro em cenas animadas (só ao pedir)"));
    if (ui_button(TR("Refazer o mapa"), ICON_RAIN_PUDDLE, -1)) rain_map_invalidate(s);
    RainStats rs = rain_stats(s);
    if (rs.map_w)
        igTextDisabled(TR("Mapa %d x %d (célula de %.1f cm), %d triângulos, %d goteiras, %.0f ms"), rs.map_w, rs.map_h,
                       rain_map_peek(s) ? rain_map_peek(s)->cell * 100.0f : 0.0f, rs.triangles, rs.drips, rs.map_ms);
    if (rs.updates) igTextDisabled(TR("Atualizado no lugar %d vezes (a última em %.1f ms)"), rs.updates, rs.update_ms);
    if (rs.building) igTextDisabled(TR("Refazendo o mapa em segundo plano..."));
    igTextDisabled(TR("%d gotas em volta da câmera"), rain_drop_count(r));
    ui_panel_end();
}

void ui_sky_world_panels(App* app) {
    ui_world_presets_panel(app); // wave 0.11 (ui_world.c): the presets by group, then the sky, the clouds, the wind,
    sky_panel(app);              // the storm and the lightning
    ui_world_weather_panels(app);
    rain_panel(app);
}

// --- Add > Simulation ---
static void sky_preset(App* app, const SimPreset* p) {
    if (!sky_preset_apply(&app->scene, p->index)) return;
    show_scene_world(app);
    undo_push(app, N_("Predefinição de céu"));
}
static void rain_preset(App* app, const SimPreset* p) {
    if (!rain_preset_apply(&app->scene, p->index)) return;
    show_scene_world(app); // each rain preset brings its sky
    undo_push(app, N_("Predefinição de chuva"));
}

void ui_sky_register(void) {
    for (int i = 0; i < SKY_PRESET_COUNT; i++) {
        SimPreset sp = { N_("Céu"), sky_preset_name(i), sky_preset_tip(i), ICON_SKY, false, sky_preset, i };
        app_sim_preset_register(&sp);
    }
    for (int i = 0; i < RAIN_PRESET_COUNT; i++) {
        SimPreset sp = { N_("Clima"), rain_preset_name(i), rain_preset_tip(i), ICON_RAIN, false, rain_preset, i };
        app_sim_preset_register(&sp);
    }
}
