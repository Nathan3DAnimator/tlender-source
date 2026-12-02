// Destruction and foliage in the Physics tab (app_sim.h panels): Fracture, Glue and connections, Foliage.
#include <stdio.h>
#include <string.h>

#include "app_destruction.h"
#include "app_sim.h"
#include "sim.h"
#include "ui.h"

void ui_destruction_presets_register(void); // app_destruction.c

// The fracture settings being edited for an object that is not fractured yet (one at a time, like an operator's
// last-used settings).
static FractureSettings g_fs;
static DestrGlue g_glue;
static bool g_init;

static void init_defaults(void) {
    if (g_init) return;
    fracture_settings_defaults(&g_fs);
    fracture_settings_pattern(&g_fs, FRAC_PAT_STONE);
    destr_glue_defaults(&g_glue);
    g_init = true;
}

static bool is_mesh(App* app, int o) { return o >= 0 && o < app->scene.object_count && app->scene.objects[o].type == OBJ_MESH; }

// --- Fracture ---------------------------------------------------------------------------------------------------------

static bool frac_available(App* app, int o) {
    if (!is_mesh(app, o)) return false;
    // the debris object and the plants don't fracture
    int d = destruction_find_object(&app->scene, o);
    if (d >= 0) return true;
    return foliage_find(&app->scene, o) < 0;
}

static bool frac_enabled(App* app, int o) { return destruction_find_object(&app->scene, o) >= 0; }

static void frac_toggle(App* app, int o) {
    init_defaults();
    int d = destruction_find_object(&app->scene, o);
    if (d >= 0) {
        app_destruction_remove(app, d, false);
        return;
    }
    app_destruction_fracture(app, o, &g_fs, &g_glue);
}

static void pattern_changed(FractureSettings* fs, DestrGlue* gl, int pattern) {
    int src = fs->source;
    fracture_settings_pattern(fs, pattern);
    fs->source = (uint8_t)src;
    destr_glue_pattern(gl, pattern);
}

// The fracture settings; returns true when one changed.
static bool fracture_settings_ui(FractureSettings* fs, DestrGlue* gl) {
    bool ch = false;
    const char* pats[FRAC_PAT_COUNT];
    for (int i = 0; i < FRAC_PAT_COUNT; i++) pats[i] = TR(fracture_pattern_name(i));
    int pat = fs->pattern;
    if (ui_prop_combo(TR("Material"), &pat, pats, FRAC_PAT_COUNT)) {
        pattern_changed(fs, gl, pat);
        ch = true;
    }
    if (fs->pattern != FRAC_PAT_GLASS) {
        const char* srcs[FRAC_SRC_COUNT - 1];
        for (int i = 0; i < FRAC_SRC_COUNT - 1; i++) srcs[i] = TR(fracture_source_name(i));
        int src = fs->source < FRAC_SRC_POINTS ? fs->source : 0;
        if (ui_prop_combo(TR("Pontos"), &src, srcs, FRAC_SRC_COUNT - 1)) {
            fs->source = (uint8_t)src;
            ch = true;
        }
        ch |= ui_prop_int(TR("Peças"), &fs->count, 0.5f, 2, 20000, "%d");
    } else {
        ch |= ui_prop_int(TR("Raios"), &fs->glass_rays, 0.2f, 3, 64, "%d");
        ch |= ui_prop_int(TR("Anéis"), &fs->glass_rings, 0.2f, 1, 32, "%d");
    }
    ch |= ui_prop_int(TR("Semente"), &fs->seed, 0.2f, 0, 1000000, "%d");
    ch |= ui_prop_slider_float(TR("Ruído dos pontos"), &fs->point_noise, 0.0f, 1.0f, "%.2f");
    ch |= ui_prop_float(TR("Margem"), &fs->margin, 0.0005f, 0.0f, 0.1f, "%.4f m");
    ch |= ui_prop_check(TR("Separar ilhas"), &fs->split_islands);
    if (ui_panel_begin("frac_interior", TR("Faces internas"), false, NULL)) {
        ch |= ui_prop_slider_float(TR("Ruído"), &fs->noise, 0.0f, 0.3f, "%.3f");
        ch |= ui_prop_float(TR("Escala do ruído"), &fs->noise_scale, 0.05f, 0.1f, 20.0f, "%.2f");
        ch |= ui_prop_slider_float(TR("Ruído das arestas"), &fs->edge_noise, 0.0f, 0.2f, "%.3f");
        ch |= ui_prop_slider_float(TR("Detalhe"), &fs->detail, 0.05f, 1.0f, "%.2f");
        ch |= ui_prop_float(TR("Escala do UV"), &fs->uv_scale, 0.05f, 0.01f, 100.0f, "%.2f");
    }
    ui_panel_end();
    if (fs->pattern == FRAC_PAT_WOOD && ui_panel_begin("frac_wood", TR("Fibra da madeira"), true, NULL)) {
        ch |= ui_prop_vec3(TR("Direção"), &fs->grain.x, 0.01f, "%.2f", 0);
        ch |= ui_prop_float(TR("Alongamento"), &fs->grain_stretch, 0.05f, 1.0f, 30.0f, "%.1f");
    }
    if (fs->pattern == FRAC_PAT_WOOD) ui_panel_end();
    if (ui_panel_begin("frac_impact", TR("Impacto"), fs->pattern == FRAC_PAT_GLASS || fs->pattern == FRAC_PAT_METAL, NULL)) {
        ch |= ui_prop_check(TR("Usar o ponto de impacto"), &fs->use_impact);
        ch |= ui_prop_vec3(TR("Ponto"), &fs->impact.x, 0.01f, "%.3f m", 0);
        ch |= ui_prop_vec3(TR("Normal"), &fs->impact_normal.x, 0.01f, "%.2f", 0);
        ch |= ui_prop_float(TR("Raio"), &fs->impact_radius, 0.01f, 0.0f, 100.0f, "%.2f m");
        if (fs->source == FRAC_SRC_IMPACT) ch |= ui_prop_float(TR("Concentração"), &fs->impact_power, 0.05f, 0.1f, 8.0f, "%.2f");
        if (fs->pattern == FRAC_PAT_METAL) ch |= ui_prop_float(TR("Amassado"), &fs->dent_depth, 0.002f, 0.0f, 1.0f, "%.3f m");
    }
    ui_panel_end();
    if (ui_panel_begin("frac_rec", TR("Recursão"), false, NULL)) {
        ch |= ui_prop_int(TR("Níveis"), &fs->recursion, 0.05f, 0, 4, "%d");
        ch |= ui_prop_int(TR("Pontos por peça"), &fs->recursion_count, 0.2f, 2, 200, "%d");
        ch |= ui_prop_slider_float(TR("Chance"), &fs->recursion_chance, 0.0f, 1.0f, "%.2f");
        const char* sel[4] = { TR("Aleatória"), TR("As maiores"), TR("As menores"), TR("Perto do impacto") };
        int rs = fs->recursion_select;
        if (ui_prop_combo(TR("Quebrar"), &rs, sel, 4)) {
            fs->recursion_select = (uint8_t)rs;
            ch = true;
        }
        ch |= ui_prop_int(TR("Limite de peças"), &fs->recursion_clamp, 5.0f, 0, 100000, "%d");
    }
    ui_panel_end();
    return ch;
}

static void frac_draw(App* app, int o) {
    init_defaults();
    Scene* s = &app->scene;
    int d = destruction_find_object(s, o);
    Destructible* t = destruction_get_mut(s, d);
    FractureSettings* fs = t ? &t->fracture : &g_fs;
    DestrGlue* gl = t ? &t->glue : &g_glue;
    float sc = app->ui_scale;
    if (ui_panel_begin("destr_fracture", TR("Fratura"), true, NULL)) {
        if (t) {
            DestrStats st;
            destruction_stats(s, d, &st);
            igTextDisabled(TR("%d peças, %d colas (%d quebradas), %.0f ms"), t->piece_count, t->glue_count, st.broken, t->fracture_ms);
            if (t->failed_faces) igTextColored((ImVec4){ 1.0f, 0.6f, 0.3f, 1.0f }, TR("%d faces internas não fecharam"), t->failed_faces);
        }
        fracture_settings_ui(fs, gl);
        float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
        if (ui_button(t ? TR("Fraturar de novo") : TR("Fraturar"), ICON_DS_FRACTURE, w)) {
            int src = o;
            if (t)
                for (int i = 0; i < s->object_count; i++)
                    if (strcmp(s->objects[i].name, t->object) == 0) src = i;
            FractureSettings f = *fs;
            DestrGlue g = *gl;
            app_destruction_fracture(app, src, &f, &g);
            ui_panel_end();
            return; // the destructible may have moved
        }
        igSameLine(0.0f, 4.0f * sc);
        bool armed = app_destruction_break_armed(app);
        if (ui_button(armed ? TR("Clique na superfície...") : TR("Quebrar aqui"), ICON_DS_BREAK_HERE, w)) app_destruction_break_here(app, o);
        if (igIsItemHovered(0)) ui_tooltip(TR("Clique num ponto da superfície: o impacto fica ali e o objeto fratura a partir dele"), -1);
        if (t) {
            if (ui_button(TR("Manter as peças, tirar a cola"), ICON_NONE, w)) {
                app_destruction_remove(app, d, true);
                ui_panel_end();
                return;
            }
            igSameLine(0.0f, 4.0f * sc);
            if (ui_button(TR("Remover a fratura"), ICON_TRASH, w)) {
                app_destruction_remove(app, d, false);
                ui_panel_end();
                return;
            }
        }
    }
    ui_panel_end();
    // Glue and connections
    if (ui_panel_begin("destr_glue", TR("Cola e conexões"), true, NULL)) {
        bool ch = false;
        ch |= ui_prop_float(TR("Resistência"), &gl->strength, 2.0f, 0.0f, 1e6f, "%.0f N·s/m²");
        if (igIsItemHovered(0)) ui_tooltip(TR("Impulso que quebra a cola por m² de contato (0: inquebrável)"), -1);
        ch |= ui_prop_int(TR("Clusters"), &gl->clusters, 0.1f, 0, 1000, "%d");
        ch |= ui_prop_float(TR("Força do cluster"), &gl->cluster_strength, 0.05f, 1.0f, 100.0f, "%.1f×");
        ch |= ui_prop_slider_float(TR("Dano que se propaga"), &gl->damage_spread, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_float(TR("Raio do dano"), &gl->damage_radius, 0.01f, 0.0f, 100.0f, "%.2f m");
        ch |= ui_prop_slider_float(TR("Dano do impacto"), &gl->impact_damage, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_check(TR("Dormir até o impacto"), &gl->activate_on_hit);
        if (gl->activate_on_hit) ch |= ui_prop_float(TR("Impulso que acorda"), &gl->activate_impulse, 0.05f, 0.0f, 1e5f, "%.2f N·s");
        ch |= ui_prop_float(TR("Âncora na base"), &gl->anchor_height, 0.01f, 0.0f, 100.0f, "%.2f m");
        ch |= ui_prop_check(TR("Fratura dinâmica"), &gl->dynamic);
        if (igIsItemHovered(0)) ui_tooltip(TR("Inteiro até um impacto acima do limite; então as peças entram no lugar dele"), -1);
        if (gl->dynamic) ch |= ui_prop_float(TR("Impulso que quebra"), &gl->dynamic_impulse, 0.1f, 0.0f, 1e6f, "%.1f N·s");
        ch |= ui_prop_float(TR("Explosão"), &gl->explode_speed, 0.1f, 0.0f, 200.0f, "%.1f m/s");
        ch |= ui_prop_float(TR("Densidade"), &gl->density, 10.0f, 1.0f, 50000.0f, "%.0f kg/m³");
        ch |= ui_prop_slider_float(TR("Atrito"), &gl->friction, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_slider_float(TR("Ricochete"), &gl->restitution, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_check(TR("Detritos"), &gl->debris);
        if (gl->debris) {
            ch |= ui_prop_int(TR("Por quebra"), &gl->debris_per_break, 0.2f, 0, 200, "%d");
            ch |= ui_prop_slider_float(TR("Tamanho"), &gl->debris_size, 0.01f, 1.0f, "%.2f");
            ch |= ui_prop_float(TR("Vida"), &gl->debris_life, 0.05f, 0.1f, 60.0f, "%.1f s");
        }
        if (t && ch) app_destruction_apply_glue(app, d);
    }
    ui_panel_end();
}

// --- Foliage -----------------------------------------------------------------------------------------------------------

static bool fol_available(App* app, int o) { return is_mesh(app, o) && destruction_find_object(&app->scene, o) < 0; }
static bool fol_enabled(App* app, int o) { return foliage_find(&app->scene, o) >= 0; }
static void fol_toggle(App* app, int o) {
    int p = foliage_find(&app->scene, o);
    if (p >= 0) app_foliage_remove(app, p);
    else app_foliage_make(app, o);
}

static void fol_draw(App* app, int o) {
    Scene* s = &app->scene;
    int pi = foliage_find(s, o);
    FoliagePlant* p = foliage_get_mut(s, pi);
    if (!p) return;
    float sc = app->ui_scale;
    if (ui_panel_begin("fol_plant", TR("Vegetação"), true, NULL)) {
        FoliageStats st;
        foliage_stats(s, pi, &st);
        igTextDisabled(TR("%s: %d segmentos, %d folhas"), TR(foliage_shape_name(p->gen.shape)), st.segments, st.leaves);
        if (st.broken || st.falling_leaves) igTextDisabled(TR("%d galhos quebrados, %d folhas caindo"), st.broken, st.falling_leaves);
        FoliagePhys* ph = &p->phys;
        bool ch = false;
        ch |= ui_prop_float(TR("Rigidez"), &ph->stiffness, 0.002f, 0.0001f, 100.0f, "%.3f");
        if (igIsItemHovered(0)) ui_tooltip(TR("Multiplica a rigidez da madeira (E·I/L de cada haste)"), -1);
        ch |= ui_prop_float(TR("Elasticidade"), &ph->elasticity, 0.1f, 0.01f, 50.0f, "%.1f GPa");
        ch |= ui_prop_slider_float(TR("Amortecimento"), &ph->damping, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_float(TR("Densidade"), &ph->density, 5.0f, 10.0f, 3000.0f, "%.0f kg/m³");
        ch |= ui_prop_float(TR("Resposta ao vento"), &ph->drag, 0.02f, 0.0f, 20.0f, "%.2f");
        ch |= ui_prop_float(TR("Rajadas"), &ph->gust, 0.02f, 0.0f, 5.0f, "%.2f");
        ch |= ui_prop_float(TR("Frequência das rajadas"), &ph->gust_freq, 0.01f, 0.01f, 5.0f, "%.2f Hz");
        ch |= ui_prop_float(TR("Tremulação das folhas"), &ph->flutter, 0.01f, 0.0f, 3.0f, "%.2f");
        ch |= ui_prop_float(TR("Frequência da tremulação"), &ph->flutter_freq, 0.05f, 0.1f, 20.0f, "%.1f Hz");
        ch |= ui_prop_check(TR("Colisores empurram"), &ph->collide);
        ch |= ui_prop_check(TR("Galhos quebram"), &ph->breakable);
        if (ph->breakable) ch |= ui_prop_float(TR("Resistência da madeira"), &ph->strength, 0.2f, 0.001f, 500.0f, "%.1f MPa");
        ch |= ui_prop_float(TR("Força que solta a folha"), &ph->leaf_hold, 0.02f, 0.0f, 100.0f, "%.2f N");
        ch |= ui_prop_float(TR("Impacto que destrói"), &ph->hit_impulse, 0.5f, 0.0f, 1e5f, "%.0f N·s");
        ch |= ui_prop_int(TR("Subpassos"), &ph->substeps, 0.05f, 1, 32, "%d");
        ch |= ui_prop_float(TR("Distância do LOD"), &ph->lod_distance, 0.5f, 0.0f, 10000.0f, "%.0f m");
        ch |= ui_prop_text(TR("Tronco destrutível"), p->trunk_object, sizeof p->trunk_object);
        if (ch) {
            s->foliage->revision++;
            sim_reset_all(s);
        }
        float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
        if (ui_button(TR("Destruir"), ICON_DS_EXPLODE, w)) app_foliage_destroy(app, pi);
        igSameLine(0.0f, 4.0f * sc);
        if (ui_button(TR("Remover"), ICON_TRASH, w)) {
            app_foliage_remove(app, pi);
            ui_panel_end();
            return;
        }
    }
    ui_panel_end();
    if (p->gen.shape != PLANT_MESH && ui_panel_begin("fol_gen", TR("Gerador"), false, NULL)) {
        FoliageGen* g = &p->gen;
        bool ch = false;
        ch |= ui_prop_int(TR("Semente"), &g->seed, 0.2f, 0, 1000000, "%d");
        ch |= ui_prop_float(TR("Altura"), &g->height, 0.02f, 0.01f, 100.0f, "%.2f m");
        ch |= ui_prop_float(TR("Raio"), &g->radius, 0.002f, 0.0005f, 5.0f, "%.3f m");
        if (g->shape != PLANT_GRASS) {
            ch |= ui_prop_int(TR("Níveis"), &g->levels, 0.05f, 0, 5, "%d");
            ch |= ui_prop_int(TR("Galhos"), &g->branches, 0.1f, 1, 20, "%d");
            ch |= ui_prop_float(TR("Ângulo"), &g->branch_angle, 0.01f, 0.0f, 3.0f, "%.2f rad");
            ch |= ui_prop_slider_float(TR("Comprimento"), &g->length_ratio, 0.05f, 1.5f, "%.2f");
            ch |= ui_prop_slider_float(TR("Afinamento"), &g->taper, 0.05f, 1.0f, "%.2f");
            ch |= ui_prop_slider_float(TR("Para cima"), &g->upward, 0.0f, 1.0f, "%.2f");
            ch |= ui_prop_int(TR("Folhas por galho"), &g->leaves, 0.2f, 0, 100, "%d");
            ch |= ui_prop_float(TR("Tamanho da folha"), &g->leaf_size, 0.002f, 0.0f, 2.0f, "%.3f m");
        }
        ch |= ui_prop_slider_float(TR("Tortuosidade"), &g->gnarl, 0.0f, 1.0f, "%.2f");
        ch |= ui_prop_int(TR("Segmentos"), &g->segments, 0.05f, 1, 30, "%d");
        if (g->shape != PLANT_TREE) {
            ch |= ui_prop_int(TR("Quantidade"), &g->count, 0.5f, 1, 100000, "%d");
            ch |= ui_prop_float(TR("Área"), &g->area, 0.02f, 0.01f, 1000.0f, "%.2f m");
        }
        if (ch) app_foliage_regenerate(app, pi);
    }
    if (p->gen.shape != PLANT_MESH) ui_panel_end();
}

void ui_destruction_register(void) {
    SimPanel f;
    memset(&f, 0, sizeof f);
    f.id = "destruction";
    f.name = N_("Fratura");
    f.icon = ICON_DS_FRACTURE;
    f.order = 20;
    f.available = frac_available;
    f.enabled = frac_enabled;
    f.toggle = frac_toggle;
    f.draw = frac_draw;
    app_sim_panel_register(&f);
    SimPanel v;
    memset(&v, 0, sizeof v);
    v.id = "foliage";
    v.name = N_("Vegetação");
    v.icon = ICON_FL_TREE;
    v.order = 30;
    v.available = fol_available;
    v.enabled = fol_enabled;
    v.toggle = fol_toggle;
    v.draw = fol_draw;
    app_sim_panel_register(&v);
    ui_destruction_presets_register();
}
