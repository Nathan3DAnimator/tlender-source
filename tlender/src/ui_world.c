// The World tab's sky and weather (wave 0.11): the presets by group (the time of day, the weather), the Sky node's
// settings in sections (the sun, the atmosphere, the moon and the night, the clouds), the wind (the node's direction
// and speed, the storm's gusts and shear), the storm clouds and the lightning (storm.h). ui_sky.c calls these around
// its Sky and Rain panels.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "icons_raster.h"
#include "nodes.h"
#include "scene.h"
#include "sky.h"
#include "storm.h"
#include "ui.h"

#define V2(x, y) ((ImVec2_c){ (x), (y) })
#define RAD2DEG 57.2957795f

static void storm_changed(App* app) { storm_update_lamps(&app->scene, (float)app->scene.frame_current); }

static void edited(App* app, const char* undo_label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, undo_label);
}

// The views in Material Preview show the Scene World after a preset (their studio HDRI hid the new sky).
static void show_scene_world(App* app) {
    for (int i = -1; i < TL_MAX_VIEW3D; i++) {
        View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        if (v && v->shading == VP_MATERIAL) v->shade.scene_world = true;
    }
}

// --- Presets ------------------------------------------------------------------------------------------------------
static int preset_icon(int i) {
    switch (i) {
    case SKY_PRESET_NIGHT: case SKY_PRESET_FULL_MOON: case SKY_PRESET_STORM_NIGHT: return i == SKY_PRESET_STORM_NIGHT ? ICON_RAIN : ICON_SKY_MOON;
    case SKY_PRESET_CLOUDY: case SKY_PRESET_OVERCAST: case SKY_PRESET_SUPERCELL: return ICON_SKY_CLOUDS;
    case SKY_PRESET_STORM: case SKY_PRESET_RAIN: case SKY_PRESET_STORM_DAY: case SKY_PRESET_STORM_SUNSET: case SKY_PRESET_SQUALL: return ICON_RAIN;
    default: return ICON_SKY_SUN;
    }
}

void ui_world_presets_panel(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!ui_panel_begin("##wpresets", TR("Predefinições do céu e do clima"), true, NULL)) {
        ui_panel_end();
        return;
    }
    static const char* const GROUPS[2] = { N_("Hora do dia"), N_("Clima") };
    for (int g = 0; g < 2; g++) {
        igSeparatorText(TR(GROUPS[g]));
        float avail = igGetContentRegionAvail().x;
        int cols = avail > 360 * sc ? 3 : 2;
        float bw = (avail - (cols - 1) * 4 * sc) / cols;
        int k = 0;
        for (int i = 0; i < SKY_PRESET_COUNT; i++) {
            if (sky_preset_group(i) != g) continue;
            if (k++ % cols) igSameLine(0, 4 * sc);
            igPushID_Int(i);
            if (ui_button(TR(sky_preset_name(i)), preset_icon(i), bw) && sky_preset_apply(s, i)) {
                show_scene_world(app);
                undo_push(app, N_("Predefinição de céu"));
            }
            igSetItemTooltip("%s", TR(sky_preset_tip(i)));
            igPopID();
        }
    }
    ui_panel_end();
}

// --- The Sky node's settings --------------------------------------------------------------------------------------
// One input of the node as a property row: its label, a degrees field for angles, a checkbox, a slider for factors.
static bool node_field(App* app, Node* n, int i) {
    const NodeDef* d = node_def(n->type);
    if (!d || i >= d->nin) return false;
    const SocketDef* sd = &d->in[i];
    float* v = &n->in[i][0];
    bool ch = false;
    igPushID_Int(i);
    if (sd->flags & SOCKF_BOOL) {
        bool b = *v != 0.0f;
        if ((ch = ui_prop_check(TR(sd->label), &b))) {
            *v = b ? 1.0f : 0.0f;
            undo_push(app, N_("Céu"));
        }
    } else if (sd->flags & SOCKF_ANGLE) {
        float deg = *v * RAD2DEG;
        float lo = sd->min < -1e6f ? -1e6f : sd->min * RAD2DEG, hi = sd->max > 1e6f ? 1e6f : sd->max * RAD2DEG;
        if ((ch = ui_prop_float(TR(sd->label), &deg, 0.5f, lo, hi, "%.1f°"))) *v = deg / RAD2DEG;
        edited(app, N_("Céu"));
    } else if (sd->flags & SOCKF_FACTOR) {
        ch = ui_prop_slider_float(TR(sd->label), v, sd->min, sd->max, "%.3f");
        edited(app, N_("Céu"));
    } else {
        float speed = fmaxf(fabsf(*v) * 0.01f, 0.01f);
        ch = ui_prop_float(TR(sd->label), v, speed, sd->min, sd->max, fabsf(*v) >= 100.0f ? "%.0f" : "%.3g");
        edited(app, N_("Céu"));
    }
    igPopID();
    return ch;
}

static void node_fields(App* app, Node* n, int from, int to) {
    for (int i = from; i <= to; i++)
        if (node_input_available(n, i)) node_field(app, n, i);
}

static Node* world_sky(Scene* s) {
    int node = sky_world_node(s->world.tree);
    return node >= 0 && s->world.tree->nodes[node].type == NODE_SKY ? &s->world.tree->nodes[node] : NULL;
}

// Inside the Sky panel (ui_sky.c): the sun's position, the atmosphere, the moon and the night.
void ui_world_sky_fields(App* app, Node* n) {
    if (n->type != NODE_SKY) return;
    static const char* const SCAT[2] = { N_("Único"), N_("Múltiplo") };
    static const char* const SUN[3] = { N_("Manual"), N_("Hora do dia"), N_("Objeto") };
    igSeparatorText(TR("Sol"));
    const char* sun_items[3] = { TR(SUN[0]), TR(SUN[1]), TR(SUN[2]) };
    if (ui_prop_combo(TR("Posição do sol"), &n->prop[1], sun_items, 3)) undo_push(app, N_("Céu"));
    node_fields(app, n, SKYIN_SUN_ELEVATION, SKYIN_SUN_INTENSITY);
    igSeparatorText(TR("Atmosfera"));
    const char* scat_items[2] = { TR(SCAT[0]), TR(SCAT[1]) };
    if (ui_prop_combo(TR("Espalhamento"), &n->prop[0], scat_items, 2)) undo_push(app, N_("Céu"));
    node_fields(app, n, SKYIN_ALTITUDE, SKYIN_OZONE);
    igSeparatorText(TR("Lua e noite"));
    node_fields(app, n, SKYIN_MOON, SKYIN_NIGHT);
}

// --- Clouds, wind, storm, lightning -------------------------------------------------------------------------------
static bool sfloat(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt, const char* tip) {
    bool ch = ui_prop_float(label, v, speed, lo, hi, fmt);
    if (tip) igSetItemTooltip("%s", tip);
    if (ch) storm_changed(app);
    edited(app, N_("Tempestade"));
    return ch;
}
// A distance kept in m, shown in km.
static bool skm(App* app, const char* label, float* m, float lo_km, float hi_km, const char* tip) {
    float km = *m / 1000.0f;
    bool ch = sfloat(app, label, &km, 0.05f, lo_km, hi_km, "%.2f km", tip);
    if (ch) *m = km * 1000.0f;
    return ch;
}
static bool sangle(App* app, const char* label, float* rad, const char* tip) {
    float deg = *rad * RAD2DEG;
    bool ch = sfloat(app, label, &deg, 1.0f, -36000.0f, 36000.0f, "%.0f°", tip);
    if (ch) *rad = deg / RAD2DEG;
    return ch;
}
static bool sslider(App* app, const char* label, float* v, float lo, float hi, const char* tip) {
    bool ch = ui_prop_slider_float(label, v, lo, hi, "%.2f");
    if (tip) igSetItemTooltip("%s", tip);
    if (ch) storm_changed(app);
    edited(app, N_("Tempestade"));
    return ch;
}
static bool scheck(App* app, const char* label, bool* v, const char* tip) {
    bool ch = ui_prop_check(label, v);
    if (tip) igSetItemTooltip("%s", tip);
    if (ch) {
        storm_changed(app);
        undo_push(app, N_("Tempestade"));
    }
    return ch;
}
static bool sint(App* app, const char* label, int* v, int lo, int hi, const char* tip) {
    bool ch = ui_prop_int(label, v, 0.1f, lo, hi, "%d");
    if (tip) igSetItemTooltip("%s", tip);
    if (ch) storm_changed(app);
    edited(app, N_("Tempestade"));
    return ch;
}

static void clouds_panel(App* app, Node* n) {
    bool on = n->in[SKYIN_CLOUDS][0] != 0.0f;
    bool open = ui_panel_begin("##wclouds", TR("Nuvens"), true, &on);
    if (on != (n->in[SKYIN_CLOUDS][0] != 0.0f)) {
        n->in[SKYIN_CLOUDS][0] = on ? 1.0f : 0.0f;
        undo_push(app, on ? N_("Ligar as nuvens") : N_("Desligar as nuvens"));
    }
    if (open) {
        static const char* const Q[4] = { N_("Baixa"), N_("Média"), N_("Alta"), N_("Ultra") };
        const char* qi[4] = { TR(Q[0]), TR(Q[1]), TR(Q[2]), TR(Q[3]) };
        if (ui_prop_combo(TR("Qualidade das nuvens"), &n->prop[2], qi, 4)) undo_push(app, N_("Céu"));
        igSetItemTooltip(TR("Passos da marcha e o tamanho da imagem assada: Alta e Ultra para o render final"));
        if (!on) igBeginDisabled(true);
        node_field(app, n, SKYIN_COVERAGE);
        node_field(app, n, SKYIN_CLOUD_DENSITY);
        node_field(app, n, SKYIN_CLOUD_ALBEDO);
        node_field(app, n, SKYIN_CLOUD_ALTITUDE);
        node_field(app, n, SKYIN_CLOUD_THICKNESS);
        node_field(app, n, SKYIN_CLOUD_SCALE);
        node_field(app, n, SKYIN_CLOUD_DETAIL);
        if (!on) igEndDisabled();
    }
    ui_panel_end();
}

static void wind_panel(App* app, Node* n, StormSettings* st) {
    if (!ui_panel_begin("##wwind", TR("Vento"), true, NULL)) {
        ui_panel_end();
        return;
    }
    node_field(app, n, SKYIN_WIND_DIR);
    igSetItemTooltip(TR("Para onde o vento sopra (0°: +X): move as nuvens, as tempestades e inclina a chuva"));
    node_field(app, n, SKYIN_WIND_SPEED);
    sslider(app, TR("Rajadas"), &st->gusts, 0.0f, 1.0f, TR("A força das rajadas perto do chão (uma fração da velocidade)"));
    sfloat(app, TR("Intervalo das rajadas (s)"), &st->gust_period, 0.1f, 0.5f, 120.0f, "%.1f", NULL);
    sfloat(app, TR("Cisalhamento"), &st->shear, 0.02f, -0.9f, 10.0f, "%.2f",
           TR("Quanto mais forte o vento é a 10 km (0: igual ao do chão): as camadas altas andam mais rápido, as torres das "
              "tempestades se inclinam e as bigornas se espalham na direção do vento de cima"));
    sangle(app, TR("Giro com a altura"), &st->veer, TR("Quanto o vento gira do chão até 10 km"));
    WeatherState w;
    if (storm_weather(&app->scene, &w))
        igTextDisabled(TR("Agora: %.1f m/s para %.0f° (rajada %.2f×)"), w.wind_speed, w.wind_dir * RAD2DEG, w.gust);
    ui_panel_end();
}

static void storm_panel(App* app, StormSettings* st) {
    bool on = st->cells;
    bool open = ui_panel_begin("##wstorm", TR("Tempestade"), false, &on);
    if (on != st->cells) {
        if (on && st->radius <= 0.0f) { // never set (an old scene): the defaults, keeping the wind's
            float g = st->gusts, gp = st->gust_period, sh = st->shear, ve = st->veer;
            storm_settings_default(st);
            st->gusts = g, st->gust_period = gp, st->shear = sh, st->veer = ve;
        }
        st->cells = on;
        storm_changed(app);
        undo_push(app, on ? N_("Ligar a tempestade") : N_("Desligar a tempestade"));
    }
    if (!open) {
        ui_panel_end();
        return;
    }
    if (!st->cells) igTextDisabled(TR("Ligue no cabeçalho: cumulonimbos com bigorna, nuvem prateleira, mammatus e cortinas de chuva."));
    igBeginDisabled(!st->cells);
    igSeparatorText(TR("Células"));
    skm(app, TR("Distância"), &st->distance, 0.0f, 150.0f, TR("Da origem do mundo até a célula principal"));
    sangle(app, TR("Direção"), &st->azimuth, TR("Onde a célula principal está (0°: +X, 90°: +Y)"));
    sint(app, TR("Células"), &st->cell_count, 1, STORM_MAX_CELLS, TR("Mais de uma: uma linha de tempestades atravessada ao movimento"));
    if (st->cell_count > 1) skm(app, TR("Espaço entre as células"), &st->spread, 1.0f, 60.0f, NULL);
    sint(app, TR("Semente"), &st->seed, 0, 1000000, NULL);
    sslider(app, TR("Intensidade"), &st->intensity, 0.0f, 1.0f, TR("Uma tempestade madura: mais alta, mais densa, mais chuva"));
    sslider(app, TR("Movimento"), &st->motion, 0.0f, 1.5f, TR("Quanto do vento de condução as células acompanham (0: paradas)"));
    igSeparatorText(TR("Forma"));
    skm(app, TR("Raio da torre"), &st->radius, 0.3f, 30.0f, NULL);
    sfloat(app, TR("Base (m)"), &st->base, 10.0f, 50.0f, 6000.0f, "%.0f", TR("A base reta e escura da nuvem"));
    sfloat(app, TR("Topo (m)"), &st->top, 50.0f, 2000.0f, 20000.0f, "%.0f", TR("A tropopausa: onde a torre se espalha na bigorna"));
    sslider(app, TR("Escuridão da base"), &st->darkness, 0.0f, 1.0f, NULL);
    sslider(app, TR("Definição"), &st->definition, 0.0f, 1.0f, TR("Bordas nítidas e definidas (0: macias, esgarçadas)"));
    bool was_anvil = st->anvil;
    bool open_anvil = ui_panel_begin("##wanvil", TR("Bigorna"), true, &st->anvil);
    if (was_anvil != st->anvil) storm_changed(app), undo_push(app, N_("Tempestade"));
    if (open_anvil) {
        skm(app, TR("Alcance"), &st->anvil_size, 1.0f, 150.0f, TR("Até onde ela se espalha na direção do vento de cima"));
        sfloat(app, TR("Espessura (m)"), &st->anvil_thickness, 10.0f, 100.0f, 6000.0f, "%.0f", NULL);
        scheck(app, TR("Topo saliente"), &st->overshoot, TR("O domo acima da bigorna sobre a corrente ascendente"));
    }
    ui_panel_end();
    bool was_shelf = st->shelf;
    bool open_shelf = ui_panel_begin("##wshelf", TR("Nuvem prateleira"), false, &st->shelf);
    if (was_shelf != st->shelf) storm_changed(app), undo_push(app, N_("Tempestade"));
    if (open_shelf) {
        sfloat(app, TR("Comprimento"), &st->shelf_size, 0.02f, 0.2f, 6.0f, "%.2f", TR("Ao longo da frente de rajada, vezes o raio da torre"));
        sfloat(app, TR("Altura da borda (m)"), &st->shelf_height, 5.0f, 20.0f, 3000.0f, "%.0f", NULL);
    }
    ui_panel_end();
    bool was_mammatus = st->mammatus;
    bool open_mammatus = ui_panel_begin("##wmamma", TR("Mammatus"), false, &st->mammatus);
    if (was_mammatus != st->mammatus) storm_changed(app), undo_push(app, N_("Tempestade"));
    if (open_mammatus) {
        sfloat(app, TR("Tamanho das bolsas (m)"), &st->mammatus_size, 10.0f, 100.0f, 10000.0f, "%.0f", NULL);
        sfloat(app, TR("Profundidade (m)"), &st->mammatus_depth, 5.0f, 0.0f, 3000.0f, "%.0f", NULL);
    }
    ui_panel_end();
    bool was_shafts = st->shafts;
    bool open_shafts = ui_panel_begin("##wshafts", TR("Cortinas de chuva"), true, &st->shafts);
    if (was_shafts != st->shafts) storm_changed(app), undo_push(app, N_("Tempestade"));
    if (open_shafts) {
        sfloat(app, TR("Densidade"), &st->shaft_density, 0.02f, 0.0f, 10.0f, "%.2f", TR("As cortinas de chuva sob a base, vistas ao longe"));
        sfloat(app, TR("Largura"), &st->shaft_width, 0.02f, 0.05f, 3.0f, "%.2f", TR("Vezes o raio da torre"));
        sslider(app, TR("Virga"), &st->virga, 0.0f, 0.95f, TR("Quanto da altura a chuva evapora antes de chegar ao chão"));
    }
    ui_panel_end();
    igEndDisabled();
    ui_panel_end();
}

static void lightning_panel(App* app, StormSettings* st) {
    Scene* s = &app->scene;
    bool on = st->lightning;
    bool open = ui_panel_begin("##wlightning", TR("Raios da tempestade"), false, &on);
    if (on != st->lightning) {
        if (on && st->duration <= 0.0f) {
            StormSettings d;
            storm_settings_default(&d);
            StormSettings keep = *st;
            *st = d;
            st->cells = keep.cells; // the storm's other settings stay (an old scene: all zero)
            if (keep.radius > 0.0f) {
                st->gusts = keep.gusts, st->gust_period = keep.gust_period, st->shear = keep.shear, st->veer = keep.veer;
                st->distance = keep.distance, st->azimuth = keep.azimuth, st->radius = keep.radius, st->base = keep.base;
            }
        }
        st->lightning = on;
        storm_ensure_lamps(s);
        undo_push(app, on ? N_("Ligar os raios") : N_("Desligar os raios"));
    }
    if (!open) {
        ui_panel_end();
        return;
    }
    igBeginDisabled(!st->lightning);
    igSeparatorText(TR("Quando e onde"));
    scheck(app, TR("Aleatórios"), &st->random, TR("Raios ao acaso pela frequência e pela semente; os marcados abaixo caem sempre"));
    if (st->random) {
        sfloat(app, TR("Frequência (por minuto)"), &st->frequency, 0.1f, 0.0f, 600.0f, "%.1f", NULL);
        sint(app, TR("Semente dos raios"), &st->lseed, 0, 1000000, NULL);
    }
    sslider(app, TR("Dentro da nuvem"), &st->ic_share, 0.0f, 1.0f,
            TR("A parte dos raios que fica dentro da nuvem: só o clarão iluminando a nuvem por dentro, sem canal até o chão"));
    skm(app, TR("Área"), &st->area, 0.0f, 100.0f, TR("Em volta das células da tempestade (sem elas, em volta do ponto abaixo)"));
    if (!st->cells) {
        skm(app, TR("Distância da área"), &st->ldistance, 0.0f, 150.0f, NULL);
        sangle(app, TR("Direção da área"), &st->lazimuth, NULL);
    }
    igSeparatorText(TR("Aparência"));
    sfloat(app, TR("Intensidade"), &st->lintensity, 0.02f, 0.0f, 100.0f, "%.2f", NULL);
    if (ui_prop_color(TR("Cor"), st->color)) storm_changed(app);
    edited(app, N_("Raios da tempestade"));
    sslider(app, TR("Ramificação"), &st->branching, 0.0f, 1.0f, NULL);
    sfloat(app, TR("Duração (s)"), &st->duration, 0.01f, 0.02f, 3.0f, "%.2f", TR("O tempo de um clarão e dos seus retornos"));
    sint(app, TR("Retornos"), &st->strokes, 1, 6, TR("Descargas de retorno no mesmo canal: o pisca-pisca do raio"));
    sfloat(app, TR("Largura do canal (m)"), &st->width, 0.1f, 0.1f, 200.0f, "%.1f", NULL);
    sfloat(app, TR("Brilho nas nuvens"), &st->glow, 0.02f, 0.0f, 100.0f, "%.2f", TR("A luz do raio dentro e em volta das nuvens"));
    skm(app, TR("Tamanho do clarão"), &st->flash_radius, 0.05f, 30.0f, TR("A parte da nuvem que o raio ilumina"));
    igSeparatorText(TR("Luz na cena"));
    if (scheck(app, TR("Iluminar a cena"), &st->light_scene,
               TR("Luzes de verdade (Raio.1 a Raio.4) que acompanham os raios: iluminam os objetos e fazem sombras na direção do "
                  "raio, nos três renderizadores")))
        storm_ensure_lamps(s);
    if (st->light_scene)
        sfloat(app, TR("Brilho na cena (W/m²)"), &st->scene_light, 0.02f, 0.0f, 1000.0f, "%.2f",
               TR("A irradiância na origem no pico de um retorno, como a força de um sol"));
    igSeparatorText(TR("Raios marcados"));
    if (ui_button(TR("Raio no quadro atual"), ICON_ADD, -1) && st->key_count < STORM_MAX_KEYS) {
        StormKey* k = &st->keys[st->key_count++];
        memset(k, 0, sizeof *k);
        k->frame = (float)s->frame_current;
        k->azimuth = st->cells ? st->azimuth : st->lazimuth;
        k->distance = st->cells ? st->distance : st->ldistance;
        k->intensity = 1.0f;
        k->seed = st->key_count;
        storm_changed(app);
        undo_push(app, N_("Raio marcado"));
    }
    igSetItemTooltip(TR("Um raio que cai neste quadro, onde você escolher"));
    static const char* const KINDS[2] = { N_("Nuvem-solo"), N_("Dentro da nuvem") };
    const char* kinds[2] = { TR(KINDS[0]), TR(KINDS[1]) };
    for (int i = 0; i < st->key_count; i++) {
        StormKey* k = &st->keys[i];
        igPushID_Int(1000 + i);
        char title[64];
        snprintf(title, sizeof title, TR("Raio %d (quadro %.0f)"), i + 1, k->frame);
        igSeparatorText(title);
        sfloat(app, TR("Quadro"), &k->frame, 0.2f, -100000.0f, 100000.0f, "%.0f", NULL);
        sangle(app, TR("Direção"), &k->azimuth, NULL);
        skm(app, TR("Distância"), &k->distance, 0.1f, 150.0f, NULL);
        sfloat(app, TR("Intensidade"), &k->intensity, 0.02f, 0.0f, 100.0f, "%.2f", NULL);
        if (ui_prop_combo(TR("Tipo"), &k->kind, kinds, 2)) {
            storm_changed(app);
            undo_push(app, N_("Raio marcado"));
        }
        sint(app, TR("Forma"), &k->seed, 0, 1000000, TR("A semente do canal"));
        bool del = ui_button(TR("Remover"), ICON_TRASH, -1);
        igPopID();
        if (del) {
            memmove(st->keys + i, st->keys + i + 1, sizeof *k * (size_t)(st->key_count - i - 1));
            st->key_count--;
            storm_changed(app);
            undo_push(app, N_("Remover raio marcado"));
            break;
        }
    }
    igEndDisabled();
    WeatherState w;
    if (storm_weather(s, &w) && st->lightning) igTextDisabled(TR("Clarão agora: %.2f"), w.flash);
    ui_panel_end();
}

void ui_world_weather_panels(App* app) {
    Scene* s = &app->scene;
    Node* n = world_sky(s);
    if (!n) return; // the Sky panel says to pick a preset
    clouds_panel(app, n);
    wind_panel(app, n, &s->world.storm);
    storm_panel(app, &s->world.storm);
    lightning_panel(app, &s->world.storm);
}
