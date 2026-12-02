// Properties > Particles (Blender's Particles tab: the systems of the active mesh, their settings by panels, the module
// stack and the expression), Properties > Physics (force field and collision of the active object, the scene's
// gravity), and the Add menu's force fields and particle effects (presets on a new emitter).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "kernel/particle_kernel.h"
#include "modifier_types.h"
#include "particles.h"
#include "physics.h"
#include "tasks.h"
#include "type_icons.h"
#include "ui.h"

static uint32_t s_active_uid; // the system shown in the tab

static void edited(App* app, const char* label) {
    if (ui_prop_edited()) undo_push(app, label);
}

static bool p_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    bool r = ui_prop_float(label, v, speed, lo, hi, fmt);
    edited(app, N_("Ajuste de partículas"));
    return r;
}
static bool p_int(App* app, const char* label, int* v, float speed, int lo, int hi) {
    bool r = ui_prop_int(label, v, speed, lo, hi, "%d");
    edited(app, N_("Ajuste de partículas"));
    return r;
}
static bool p_check(App* app, const char* label, bool* v) {
    bool r = ui_prop_check(label, v);
    if (r) undo_push(app, N_("Ajuste de partículas"));
    return r;
}
static bool p_combo_u8(App* app, const char* label, uint8_t* v, const char* const* items, int count) {
    int x = *v;
    const char* lab[16];
    for (int i = 0; i < count && i < 16; i++) lab[i] = TR(items[i]);
    bool r = ui_prop_combo(label, &x, lab, count);
    if (r) {
        *v = (uint8_t)x;
        undo_push(app, N_("Ajuste de partículas"));
    }
    return r;
}
static bool p_vec3(App* app, const char* label, vec3* v) {
    bool r = ui_prop_vec3(label, &v->x, 0.05f, "%.3f", 0);
    edited(app, N_("Ajuste de partículas"));
    return r;
}

// ui_panel_begin wants its ui_panel_end also when the panel is closed: this ends a closed one at once, so the open
// ones end inside their "if".
static bool panel(const char* id, const char* label, bool default_open, bool* header_toggle) {
    if (ui_panel_begin(id, label, default_open, header_toggle)) return true;
    ui_panel_end();
    return false;
}

// An object picker (meshes only when meshes, any other object otherwise); -1 is "none"
static bool object_combo(App* app, const char* label, int* obj, bool meshes, int skip) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    igSetNextItemWidth(-1.0f);
    char id[64];
    snprintf(id, sizeof id, "##obj_%s", label);
    bool changed = false;
    const char* cur = *obj >= 0 && *obj < s->object_count ? s->objects[*obj].name : TR("(nenhum)");
    if (igBeginCombo(id, cur, 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), *obj < 0, 0, V2(0, 0)) && *obj >= 0) {
            *obj = -1;
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            if (i == skip || (meshes && !object_has_mesh(&s->objects[i]))) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, *obj == i, 0, V2(0, 0)) && *obj != i) {
                *obj = i;
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    if (changed) undo_push(app, N_("Ajuste de partículas"));
    return changed;
}

// --- Modules --------------------------------------------------------------------------------------------------------
static void module_params(App* app, ParticleModule* m) {
    float* p = m->p;
    switch (m->type) {
    case PK_MOD_TURBULENCE:
        p_float(app, TR("Força"), &p[0], 0.05f, -1e4f, 1e4f, "%.3f");
        p_float(app, TR("Escala"), &p[1], 0.02f, 0.001f, 1e4f, "%.3f m");
        p_float(app, TR("Velocidade"), &p[2], 0.02f, -1e3f, 1e3f, "%.3f");
        {
            int oct = (int)p[3];
            if (p_int(app, TR("Oitavas"), &oct, 0.05f, 1, 6)) p[3] = (float)oct;
            int seed = (int)p[4];
            if (p_int(app, TR("Semente"), &seed, 0.2f, 0, 100000)) p[4] = (float)seed;
        }
        break;
    case PK_MOD_VORTEX:
        p_float(app, TR("Força"), &p[0], 0.05f, -1e4f, 1e4f, "%.3f");
        p_float(app, TR("Puxar ao eixo"), &p[1], 0.05f, -1e4f, 1e4f, "%.3f");
        p_vec3(app, TR("Eixo"), (vec3*)&p[2]);
        p_vec3(app, TR("Centro"), (vec3*)&p[5]);
        break;
    case PK_MOD_ATTRACTOR:
        p_float(app, TR("Força"), &p[0], 0.05f, -1e4f, 1e4f, "%.3f");
        p_float(app, TR("Raio"), &p[1], 0.05f, 0.0f, 1e5f, "%.3f m");
        p_vec3(app, TR("Centro"), (vec3*)&p[3]);
        break;
    case PK_MOD_WIND:
        p_float(app, TR("Velocidade"), &p[0], 0.05f, -1e4f, 1e4f, "%.3f m/s");
        p_vec3(app, TR("Direção"), (vec3*)&p[1]);
        p_float(app, TR("Rajadas"), &p[4], 0.02f, 0.0f, 10.0f, "%.3f");
        p_float(app, TR("Escala das rajadas"), &p[5], 0.05f, 0.01f, 1e4f, "%.3f m");
        break;
    case PK_MOD_DRAG:
        p_float(app, TR("Linear"), &p[0], 0.01f, 0.0f, 1e3f, "%.3f");
        p_float(app, TR("Quadrático"), &p[1], 0.01f, 0.0f, 1e3f, "%.3f");
        break;
    case PK_MOD_SPEED_LIMIT:
        p_float(app, TR("Máxima"), &p[0], 0.05f, 0.0f, 1e5f, "%.3f m/s");
        p_float(app, TR("Mínima"), &p[1], 0.05f, 0.0f, 1e5f, "%.3f m/s");
        break;
    case PK_MOD_GROUND: {
        p_float(app, TR("Altura"), &p[0], 0.05f, -1e5f, 1e5f, "%.3f m");
        p_float(app, TR("Quique"), &p[1], 0.01f, 0.0f, 1.0f, "%.3f");
        p_float(app, TR("Atrito"), &p[2], 0.01f, 0.0f, 1.0f, "%.3f");
        bool kill = p[3] != 0.0f;
        if (p_check(app, TR("Mata ao tocar"), &kill)) p[3] = kill ? 1.0f : 0.0f;
        break;
    }
    case PK_MOD_KILL_BOX: {
        bool inside = p[0] != 0.0f;
        if (p_check(app, TR("Mata dentro (senão fora)"), &inside)) p[0] = inside ? 1.0f : 0.0f;
        p_vec3(app, TR("Mínimo"), (vec3*)&p[1]);
        p_vec3(app, TR("Máximo"), (vec3*)&p[4]);
        break;
    }
    case PK_MOD_SIZE_LIFE:
        p_float(app, TR("No nascimento"), &p[0], 0.01f, 0.0f, 1e3f, "%.3f");
        p_float(app, TR("Na morte"), &p[1], 0.01f, 0.0f, 1e3f, "%.3f");
        break;
    case PK_MOD_COLOR_LIFE:
        if (ui_prop_color(TR("No nascimento"), &p[0])) undo_push(app, N_("Ajuste de partículas"));
        if (ui_prop_color(TR("Na morte"), &p[3])) undo_push(app, N_("Ajuste de partículas"));
        break;
    case PK_MOD_EXPRESSION:
        igTextDisabled("%s", TR("Usa o texto do painel Expressão (CPU)."));
        break;
    default: break;
    }
}

static void modules_panel(App* app, ParticleSettings* ps) {
    if (!panel("pmods", TR("Módulos"), true, NULL)) return;
    igTextDisabled("%s", TR("Forças e regras locais deste sistema, em ordem (posições no espaço do emissor)."));
    int remove = -1, move_from = -1, move_dir = 0;
    for (int i = 0; i < ps->module_count; i++) {
        ParticleModule* m = &ps->modules[i];
        igPushID_Int(i);
        char label[96];
        snprintf(label, sizeof label, "%s##mod%d", TR(particle_module_name(m->type)), i);
        bool on = m->on;
        if (panel(label, TR(particle_module_name(m->type)), true, &on)) {
            module_params(app, m);
            float bw = 26.0f * app->ui_scale;
            if (ui_icon_button("up", ICON_TRIA_UP, false, TR("Subir"))) move_from = i, move_dir = -1;
            igSameLine(0.0f, 2.0f);
            if (ui_icon_button("down", ICON_TRIA_DOWN, false, TR("Descer"))) move_from = i, move_dir = 1;
            igSameLine(0.0f, 2.0f);
            if (ui_icon_button("del", ICON_TRASH, false, TR("Remover módulo"))) remove = i;
            (void)bw;
            ui_panel_end();
        }
        if (on != m->on) {
            m->on = on;
            undo_push(app, N_("Ajuste de partículas"));
        }
        igPopID();
    }
    if (remove >= 0) {
        memmove(&ps->modules[remove], &ps->modules[remove + 1], sizeof ps->modules[0] * (size_t)(ps->module_count - remove - 1));
        ps->module_count--;
        undo_push(app, N_("Remover módulo"));
    }
    if (move_from >= 0) {
        int to = move_from + move_dir;
        if (to >= 0 && to < ps->module_count) {
            ParticleModule t = ps->modules[move_from];
            ps->modules[move_from] = ps->modules[to];
            ps->modules[to] = t;
            undo_push(app, N_("Mover módulo"));
        }
    }
    if (ps->module_count < TL_PART_MAX_MODULES && ui_dropdown_button("##addmod", ICON_ADD, TR("Adicionar módulo"), -1.0f))
        igOpenPopup_Str("##addmodpop", 0);
    if (igBeginPopup("##addmodpop", 0)) {
        for (int t = 1; t < PK_MOD_TYPES; t++)
            if (ui_menu_item(ICON_NONE, TR(particle_module_name(t)), -1, false, true)) {
                particle_module_defaults(&ps->modules[ps->module_count++], t);
                undo_push(app, N_("Adicionar módulo"));
            }
        igEndPopup();
    }
    ui_panel_end();
}

// --- Particles tab -------------------------------------------------------------------------------------------------

// --- Collection render and collisions between particles --------------------------------------------------------------
static void collection_combo(App* app, const char* label, int* coll) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    igSetNextItemWidth(-1.0f);
    const char* cur = *coll >= 0 && *coll < s->colls.count ? scene_coll_name(s, *coll) : TR("(nenhuma)");
    bool changed = false;
    if (igBeginCombo("##pcoll", cur, 0)) {
        if (igSelectable_Bool(TR("(nenhuma)"), *coll < 0, 0, V2(0, 0)) && *coll >= 0) {
            *coll = -1;
            changed = true;
        }
        for (int c = 1; c < s->colls.count; c++) {
            igPushID_Int(c);
            igIndent((float)(scene_coll_depth(s, c) - 1) * 10.0f);
            if (igSelectable_Bool(scene_coll_name(s, c), *coll == c, 0, V2(0, 0)) && *coll != c) {
                *coll = c;
                changed = true;
            }
            igUnindent((float)(scene_coll_depth(s, c) - 1) * 10.0f);
            igPopID();
        }
        igEndCombo();
    }
    if (changed) undo_push(app, N_("Ajuste de partículas"));
}

// Blender's Render > Collection panel: the collection, Whole Collection, Pick Random, Use Count with a count per object
static void collection_panel(App* app, ParticleSettings* ps) {
    Scene* s = &app->scene;
    collection_combo(app, TR("Coleção da instância"), &ps->instance_collection);
    if (ps->instance_collection < 0) return;
    p_check(app, TR("Coleção inteira"), &ps->use_whole_collection);
    ui_tooltip(TR("Cada partícula mostra todos os objetos da coleção, nos lugares deles"), -1);
    if (ps->use_whole_collection) return;
    p_check(app, TR("Escolher aleatoriamente"), &ps->use_collection_pick_random);
    ui_tooltip(TR("Sem isso, os objetos vêm em sequência"), -1);
    p_check(app, TR("Usar contagem"), &ps->use_collection_count);
    int objs[TL_PART_MAX_PICK], counts[TL_PART_MAX_PICK];
    int n = particles_collection_objects(s, ps, objs, counts, TL_PART_MAX_PICK);
    if (n == 0) {
        igTextDisabled("%s", TR("A coleção não tem malhas."));
        return;
    }
    if (!ps->use_collection_count) return;
    for (int i = 0; i < n; i++) {
        int k = -1;
        for (int j = 0; j < ps->inst_weight_count; j++)
            if (ps->inst_weights[j].object == objs[i]) k = j;
        int c = counts[i];
        igPushID_Int(objs[i]);
        if (p_int(app, s->objects[objs[i]].name, &c, 0.05f, 0, 1000)) {
            if (k < 0 && ps->inst_weight_count < TL_PART_MAX_WEIGHTS) {
                k = ps->inst_weight_count++;
                ps->inst_weights[k].object = objs[i];
            }
            if (k >= 0) ps->inst_weights[k].count = c;
        }
        igPopID();
    }
}

static void collision_panel(App* app, Scene* s, ParticleSystem* sys, ParticleSettings* ps) {
    if (!panel("pselfcol", TR("Colisão entre partículas"), false, &ps->use_self_collision)) return;
    igTextDisabled("%s", TR("As partículas se empurram umas às outras (contatos por posição numa grade)."));
    static const char* const shapes[2] = { N_("Esfera"), N_("Forma do objeto") };
    p_combo_u8(app, TR("Forma"), &ps->pcol_shape, shapes, 2);
    if (ps->pcol_shape == PCOL_SHAPE_SPHERE) {
        static const char* const modes[2] = { N_("Tamanho da partícula"), N_("Raio personalizado") };
        p_combo_u8(app, TR("Raio"), &ps->pcol_radius_mode, modes, 2);
        if (ps->pcol_radius_mode == PCOL_RADIUS_CUSTOM)
            p_float(app, TR("Raio da esfera"), &ps->pcol_radius, 0.005f, 0.0001f, 1e3f, "%.4f m");
        else
            p_float(app, TR("Fator do tamanho"), &ps->pcol_radius_factor, 0.01f, 0.0f, 100.0f, "%.3f");
    } else {
        object_combo(app, TR("Objeto da forma"), &ps->pcol_object, true, -1);
        ui_tooltip(TR("Nenhum: o objeto da instância (ou o de cada partícula, numa coleção)"), -1);
        p_int(app, TR("Esferas por forma"), &ps->pcol_spheres, 0.1f, 1, 64);
        ui_tooltip(TR("A forma vira um conjunto de esferas: mais esferas = mais exata e mais lenta"), -1);
        const ParticleRuntime* rt = particles_runtime_peek(s, (int)(sys - s->particles.systems));
        if (rt && rt->shape_count > 0)
            igTextDisabled(TR("%d formas, erro médio %.1f%% do tamanho"), rt->shape_count, rt->shape_err * 100.0f);
    }
    p_float(app, TR("Elasticidade"), &ps->pcol_restitution, 0.01f, 0.0f, 1.0f, "%.3f");
    p_float(app, TR("Atrito"), &ps->pcol_friction, 0.01f, 0.0f, 1.0f, "%.3f");
    p_float(app, TR("Amortecimento"), &ps->pcol_damping, 0.01f, 0.0f, 1.0f, "%.3f");
    p_float(app, TR("Grudar"), &ps->pcol_stickiness, 0.01f, 0.0f, 100.0f, "%.3f m/s");
    ui_tooltip(TR("Velocidade tirada dos contatos que se separam: as partículas ficam juntas"), -1);
    p_int(app, TR("Iterações"), &ps->pcol_iterations, 0.05f, 1, 32);
    // the other systems (earlier ones, as one-way obstacles)
    int self = (int)(sys - s->particles.systems);
    bool header = false;
    for (int i = 0; i < self; i++) {
        ParticleSystem* o = &s->particles.systems[i];
        if (!header) {
            igSeparatorText(TR("Colidir com os sistemas"));
            header = true;
        }
        int at = -1;
        for (int k = 0; k < sys->collide_with_count; k++)
            if (sys->collide_with[k] == o->uid) at = k;
        bool on = at >= 0;
        char label[160];
        snprintf(label, sizeof label, "%s (%s)##cw%u", o->name,
                 o->object >= 0 && o->object < s->object_count ? s->objects[o->object].name : "", o->uid);
        if (igCheckbox(label, &on)) {
            if (on && at < 0 && sys->collide_with_count < TL_PART_MAX_COLLIDE) sys->collide_with[sys->collide_with_count++] = o->uid;
            else if (!on && at >= 0) {
                for (int k = at; k + 1 < sys->collide_with_count; k++) sys->collide_with[k] = sys->collide_with[k + 1];
                sys->collide_with_count--;
            }
            undo_push(app, N_("Ajuste de partículas"));
        }
    }
    if (header) igTextDisabled("%s", TR("Os sistemas anteriores são obstáculos (só na CPU)."));
    ui_panel_end();
}

static void stats_line(App* app, int sys) {
    Scene* s = &app->scene;
    const ParticleRuntime* rt = particles_runtime_peek(s, sys);
    const ParticleSystem* ps = &s->particles.systems[sys];
    if (!rt) return;
    char where[64];
    if (rt->on_gpu) snprintf(where, sizeof where, "%s", TR("GPU"));
    else snprintf(where, sizeof where, "%s", TR("CPU"));
    if (rt->on_gpu)
        igTextDisabled(TR("%s · quadro %.0f · cache na GPU"), where, rt->gpu_frame > -1e29f ? rt->gpu_frame : 0.0f);
    else
        igTextDisabled(TR("%s · %d vivas · quadro %.0f · passo %.1f ms · cache %.0f MB (a cada %d)"), where, rt->alive,
                       rt->frame > -1e29f ? rt->frame : 0.0f, rt->sim_ms, (double)rt->cache_bytes / 1048576.0, rt->cache_every);
    if (ps->cache.baked) igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), "%s", TR("Bake feito: o sistema está congelado"));
    if (rt->error[0]) igTextColored(V4(1.0f, 0.5f, 0.4f, 1.0f), "%s", rt->error);
}

static void bake_progress(void* user, float f) {
    (void)user;
    task_step(f);
}
static void bake_now(App* app, void* user) {
    int sys = (int)(intptr_t)user;
    char err[256] = "";
    if (particles_bake(&app->scene, sys, bake_progress, NULL, err, sizeof err)) app_set_status(app, "%s", TR("Bake das partículas feito"));
    else app_set_status(app, TR("Bake falhou: %s"), err);
}
static void bake_deferred(App* app, void* user) {
    int sys = (int)(intptr_t)user;
    if (sys < 0 || sys >= app->scene.particles.count) return;
    app_busy_run(app, N_("Bake das partículas"), app->scene.particles.systems[sys].name, 0, bake_now, user);
}

void ui_particles_tab(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return;
    Object* o = &s->objects[s->active];
    if (o->type != OBJ_MESH) {
        igTextDisabled("%s", TR("Só objetos malha emitem partículas."));
        return;
    }
    int list[64];
    int n = particles_systems_of(s, s->active, list, 64);
    int cur = -1;
    for (int k = 0; k < n; k++)
        if (s->particles.systems[list[k]].uid == s_active_uid) cur = list[k];
    if (cur < 0 && n) cur = list[0];
    // the list of systems
    float sc = app->ui_scale;
    igBeginChild_Str("##psys_list", V2(-34.0f * sc, igGetFrameHeightWithSpacing() * (float)(n > 3 ? n : 3) + 6.0f * sc), ImGuiChildFlags_Borders, 0);
    for (int k = 0; k < n; k++) {
        ParticleSystem* sys = &s->particles.systems[list[k]];
        igPushID_Int((int)sys->uid);
        ui_icon(ICON_PARTICLES, g_theme.icon_modifier);
        igSameLine(0.0f, 4.0f * sc);
        if (igSelectable_Bool(sys->name, list[k] == cur, 0, V2(0, 0))) cur = list[k];
        igPopID();
    }
    igEndChild();
    igSameLine(0.0f, 4.0f * sc);
    igBeginGroup();
    if (ui_icon_button("##padd", ICON_ADD, false, TR("Novo sistema de partículas"))) {
        int k = particles_add_system(s, s->active);
        if (k >= 0) {
            cur = k;
            undo_push(app, N_("Adicionar sistema de partículas"));
        }
    }
    if (cur >= 0 && ui_icon_button("##pdel", ICON_TRASH, false, TR("Remover o sistema"))) {
        particles_remove_system(s, cur);
        undo_push(app, N_("Remover sistema de partículas"));
        cur = -1;
    }
    igEndGroup();
    if (cur < 0 || cur >= s->particles.count) {
        s_active_uid = 0;
        igTextDisabled("%s", TR("Sem sistemas: + cria um (ou Adicionar > Partículas)."));
        return;
    }
    ParticleSystem* sys = &s->particles.systems[cur];
    s_active_uid = sys->uid;
    ParticleSettings* ps = &s->particles.settings[sys->settings];
    // name of the system, the settings datablock, presets
    if (ui_prop_text(TR("Nome"), sys->name, sizeof sys->name)) {
        for (int i = 0; i < s->mods.count; i++)
            if (s->mods.items[i].type == MOD_PARTICLE_SYSTEM && s->mods.items[i].psys.uid == sys->uid)
                snprintf(s->mods.items[i].name, sizeof s->mods.items[i].name, "%s", sys->name);
    }
    ui_prop_label(TR("Ajustes"));
    igSetNextItemWidth(-60.0f * sc);
    if (igBeginCombo("##psettings", ps->name, 0)) {
        for (int i = 0; i < s->particles.settings_cap; i++) {
            if (!s->particles.settings[i].used) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->particles.settings[i].name, i == sys->settings, 0, V2(0, 0)) && i != sys->settings) {
                sys->settings = i;
                particles_count_users(s);
                undo_push(app, N_("Trocar ajustes de partículas"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0.0f, 2.0f);
    char users[16];
    snprintf(users, sizeof users, "%d##pusers", ps->users);
    if (igButton(users, V2(26.0f * sc, 0)) && ps->users > 1) { // single user: a copy of the settings
        int k = particles_copy_settings(s, sys->settings);
        if (k >= 0) {
            sys->settings = k;
            particles_count_users(s);
            undo_push(app, N_("Ajustes de partículas próprios"));
        }
    }
    ui_tooltip(TR("Sistemas que usam estes ajustes (clique: uma cópia só deste)"), -1);
    ps = &s->particles.settings[sys->settings];
    ui_prop_label(TR("Predefinição"));
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##ppreset", TR("Aplicar..."), 0)) {
        for (int p = 0; p < PART_PRESET_COUNT; p++)
            if (igSelectable_Bool(TR(particle_preset_name(p)), false, 0, V2(0, 0))) {
                particles_apply_preset(s, cur, p);
                undo_push(app, N_("Predefinição de partículas"));
            }
        igEndCombo();
    }
    stats_line(app, cur);
    igSpacing();

    if (panel("pemit", TR("Emissão"), true, NULL)) {
        p_int(app, TR("Número"), &ps->count, 50.0f, 0, 100000000);
        p_int(app, TR("Semente"), &sys->seed, 0.2f, 0, 1000000);
        p_float(app, TR("Início do quadro"), &ps->frame_start, 0.5f, -1e5f, 1e5f, "%.1f");
        p_float(app, TR("Fim"), &ps->frame_end, 0.5f, -1e5f, 1e5f, "%.1f");
        p_float(app, TR("Vida"), &ps->lifetime, 0.5f, 0.01f, 1e6f, "%.1f");
        p_float(app, TR("Vida aleatória"), &ps->lifetime_random, 0.01f, 0.0f, 1.0f, "%.3f");
        if (panel("psource", TR("Fonte"), false, NULL)) {
            static const char* const from[3] = { N_("Vértices"), N_("Faces"), N_("Volume") };
            p_combo_u8(app, TR("Emitir de"), &ps->emit_from, from, 3);
            static const char* const distr[2] = { N_("Jittered"), N_("Aleatória") };
            if (ps->emit_from != PART_FROM_VOLUME) p_combo_u8(app, TR("Distribuição"), &ps->distribution, distr, 2);
            p_check(app, TR("Ordem aleatória"), &ps->use_emit_random);
            p_check(app, TR("Distribuição uniforme (pela área)"), &ps->use_even_distribution);
            ui_panel_end();
        }
        ui_panel_end();
    }
    if (panel("pcache", TR("Cache"), false, NULL)) {
        ParticleCacheSettings* c = &sys->cache;
        p_int(app, TR("Início do cache"), &c->frame_start, 0.5f, -100000, 100000);
        p_int(app, TR("Fim do cache"), &c->frame_end, 0.5f, -100000, 100000);
        if (c->frame_end < c->frame_start) c->frame_end = c->frame_start;
        p_int(app, TR("Memória (MB)"), &c->budget_mb, 4.0f, 16, 1 << 20);
        p_check(app, TR("Cache em disco"), &c->use_disk_cache);
        if (c->use_disk_cache) ui_prop_text(TR("Pasta (vazio: ao lado do arquivo)"), c->path, sizeof c->path);
        float w = (igGetContentRegionAvail().x - ui_panel_right_pad() - 4.0f * sc) * 0.5f;
        if (ui_button(TR("Bake"), ICON_REC, w)) app_defer(app, bake_deferred, (void*)(intptr_t)cur);
        igSameLine(0.0f, 4.0f * sc);
        if (ui_button(TR("Liberar bake"), ICON_TRASH, w) && c->baked) {
            particles_bake_free(s, cur);
            undo_push(app, N_("Liberar bake"));
        }
        if (ui_button(TR("Limpar o cache"), ICON_LOOP, -1.0f)) particles_cache_clear(s, cur);
        ui_panel_end();
    }
    if (panel("pvel", TR("Velocidade"), true, NULL)) {
        p_float(app, TR("Normal"), &ps->normal_factor, 0.05f, -1e4f, 1e4f, "%.3f m/s");
        p_float(app, TR("Tangente"), &ps->tangent_factor, 0.05f, -1e4f, 1e4f, "%.3f m/s");
        p_float(app, TR("Fase da tangente"), &ps->tangent_phase, 0.01f, -1.0f, 1.0f, "%.3f");
        p_vec3(app, TR("Alinhar ao objeto"), &ps->object_align_factor);
        p_float(app, TR("Velocidade do objeto"), &ps->object_factor, 0.01f, -1e3f, 1e3f, "%.3f");
        p_float(app, TR("Aleatória"), &ps->factor_random, 0.05f, 0.0f, 1e4f, "%.3f m/s");
        ui_panel_end();
    }
    bool rot = ps->use_rotations;
    if (panel("prot", TR("Rotação"), false, &rot)) {
        static const char* const modes[9] = { N_("Nenhum"),   N_("Normal"),   N_("Velocidade"), N_("X global"), N_("Y global"),
                                              N_("Z global"), N_("X objeto"), N_("Y objeto"),   N_("Z objeto") };
        p_combo_u8(app, TR("Orientação"), &ps->rotation_mode, modes, 9);
        p_float(app, TR("Aleatória"), &ps->rotation_factor_random, 0.01f, 0.0f, 1.0f, "%.3f");
        p_float(app, TR("Fase"), &ps->phase_factor, 0.01f, -1.0f, 1.0f, "%.3f");
        p_float(app, TR("Fase aleatória"), &ps->phase_factor_random, 0.01f, 0.0f, 2.0f, "%.3f");
        static const char* const ave[8] = { N_("Nenhuma"),  N_("Velocidade"), N_("Horizontal"), N_("Vertical"),
                                             N_("X global"), N_("Y global"),   N_("Z global"),   N_("Aleatória") };
        p_combo_u8(app, TR("Velocidade angular"), &ps->angular_velocity_mode, ave, 8);
        p_float(app, TR("Quantidade"), &ps->angular_velocity_factor, 0.05f, -1e3f, 1e3f, "%.3f");
        ui_panel_end();
    }
    if (rot != ps->use_rotations) {
        ps->use_rotations = rot;
        undo_push(app, N_("Ajuste de partículas"));
    }
    if (panel("pphys", TR("Física"), true, NULL)) {
        static const char* const phys[3] = { N_("Nenhuma"), N_("Newtoniana"), N_("Enxame (boids)") };
        int pt = ps->physics_type == PART_PHYS_BOIDS ? 2 : (ps->physics_type == PART_PHYS_NEWTON ? 1 : 0);
        const char* lab3[3] = { TR(phys[0]), TR(phys[1]), TR(phys[2]) };
        if (ui_prop_combo(TR("Tipo"), &pt, lab3, 3)) {
            ps->physics_type = (uint8_t)(pt == 2 ? PART_PHYS_BOIDS : pt == 1 ? PART_PHYS_NEWTON : PART_PHYS_NONE);
            undo_push(app, N_("Ajuste de partículas"));
        }
        if (ps->physics_type != PART_PHYS_NONE) {
            p_float(app, TR("Massa"), &ps->mass, 0.01f, 0.001f, 1e5f, "%.3f kg");
            p_check(app, TR("Massa vezes o tamanho"), &ps->use_multiply_size_mass);
        }
        p_float(app, TR("Tamanho"), &ps->particle_size, 0.001f, 0.0001f, 1e4f, "%.4f m");
        p_float(app, TR("Tamanho aleatório"), &ps->size_random, 0.01f, 0.0f, 1.0f, "%.3f");
        if (ps->physics_type == PART_PHYS_NEWTON) {
            p_float(app, TR("Browniano"), &ps->brownian_factor, 0.01f, 0.0f, 1e3f, "%.3f");
            p_float(app, TR("Arrasto"), &ps->drag_factor, 0.01f, 0.0f, 1e3f, "%.3f");
            p_float(app, TR("Amortecimento"), &ps->damping, 0.005f, 0.0f, 1.0f, "%.3f");
            p_float(app, TR("Carga"), &ps->charge, 0.05f, -1e4f, 1e4f, "%.3f");
            static const char* const ints[4] = { "Euler", N_("Ponto médio"), "RK4", "Verlet" };
            p_combo_u8(app, TR("Integrador"), &ps->integrator, ints, 4);
        }
        if (ps->physics_type == PART_PHYS_BOIDS && panel("pboids", TR("Enxame"), true, NULL)) {
            BoidSettings* b = &ps->boids;
            p_float(app, TR("Velocidade máxima"), &b->air_speed_max, 0.05f, 0.0f, 1e4f, "%.3f m/s");
            p_float(app, TR("Velocidade mínima"), &b->air_speed_min, 0.05f, 0.0f, 1e4f, "%.3f m/s");
            p_float(app, TR("Aceleração máxima"), &b->air_acc_max, 0.01f, 0.0f, 1.0f, "%.3f");
            p_float(app, TR("Alcance dos vizinhos"), &b->range, 0.05f, 0.01f, 1e4f, "%.3f m");
            p_float(app, TR("Separação"), &b->separate, 0.05f, 0.0f, 100.0f, "%.3f");
            p_float(app, TR("Alinhamento"), &b->flock, 0.05f, 0.0f, 100.0f, "%.3f");
            p_float(app, TR("Coesão"), &b->cohesion, 0.05f, 0.0f, 100.0f, "%.3f");
            p_float(app, TR("Evitar colisões"), &b->avoid_collision, 0.05f, 0.0f, 100.0f, "%.3f");
            p_float(app, TR("Nivelar"), &b->level, 0.05f, 0.0f, 100.0f, "%.3f");
            object_combo(app, TR("Objetivo"), &b->goal_object, false, -1);
            if (b->goal_object >= 0) p_float(app, TR("Peso do objetivo"), &b->goal, 0.05f, 0.0f, 100.0f, "%.3f");
            object_combo(app, TR("Predador (evitar)"), &b->avoid_object, false, -1);
            if (b->avoid_object >= 0) p_float(app, TR("Peso do predador"), &b->avoid, 0.05f, 0.0f, 100.0f, "%.3f");
            ui_panel_end();
        }
        if (ps->physics_type != PART_PHYS_NONE && panel("pint", TR("Integração e colisão"), false, NULL)) {
            p_float(app, TR("Passo de tempo"), &ps->timestep, 0.001f, 0.0001f, 100.0f, "%.4f s");
            p_int(app, TR("Subquadros"), &ps->subframes, 0.1f, 0, 1000);
            p_check(app, TR("Colidir com os objetos de colisão"), &ps->use_collision);
            p_check(app, TR("Colidir pelo tamanho"), &ps->use_size_deflect);
            p_check(app, TR("Morrer ao colidir"), &ps->use_die_on_collision);
            ui_panel_end();
        }
        ui_panel_end();
    }
    modules_panel(app, ps);
    if (panel("pexpr", TR("Expressão"), false, NULL)) {
        igTextDisabled("%s", TR("Como o POP Wrangle do Houdini: \"nome = valor\" por linha (px py pz vx vy vz size;"));
        igTextDisabled("%s", TR("lê também age life id t rand). Ative com o módulo Expressão (roda na CPU)."));
        igSetNextItemWidth(-1.0f);
        if (igInputTextMultiline("##pexprtext", ps->expression, sizeof ps->expression, V2(-1.0f, 80.0f * sc), 0, NULL, NULL))
            ;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Expressão de partículas"));
        char err[160];
        if (ps->expression[0] && !particles_expression_check(ps->expression, err, sizeof err))
            igTextColored(V4(1.0f, 0.5f, 0.4f, 1.0f), "%s", err);
        ui_panel_end();
    }
    if (panel("prender", TR("Render"), true, NULL)) {
        static const char* const ren[PART_RENDER_COUNT] = { N_("Nenhum"), N_("Esferas (Halo)"), N_("Objeto"), N_("Coleção") };
        p_combo_u8(app, TR("Renderizar como"), &ps->render_type, ren, PART_RENDER_COUNT);
        if (ps->render_type == PART_RENDER_HALO) {
            ui_next_limits(UI_HARD_RANGE); // a material slot
            p_int(app, TR("Slot de material"), &ps->material_slot, 0.05f, 1, TL_MAX_SLOTS);
        }
        if (ps->render_type == PART_RENDER_OBJECT) object_combo(app, TR("Objeto da instância"), &ps->instance_object, true, s->active);
        if (ps->render_type == PART_RENDER_COLLECTION) collection_panel(app, ps);
        if (ps->render_type == PART_RENDER_OBJECT || ps->render_type == PART_RENDER_COLLECTION) {
            p_float(app, TR("Escala"), &ps->instance_scale, 0.01f, 0.0f, 1e4f, "%.3f");
            p_check(app, TR("Rotação do objeto"), &ps->use_rotation_instance);
            ui_tooltip(TR("A instância mantém a rotação do próprio objeto (a da partícula vale sempre)"), -1);
            p_check(app, TR("Escala do objeto"), &ps->use_scale_instance);
            ui_tooltip(TR("A instância mantém a escala do próprio objeto (o tamanho da partícula vale sempre)"), -1);
        }
        p_check(app, TR("Renderizar"), &sys->show_render);
        bool show_emitter = !o->hide_render; // Blender's Show Emitter
        if (p_check(app, TR("Mostrar o emissor"), &show_emitter)) o->hide_render = !show_emitter;
        ui_panel_end();
    }
    if (panel("pdisplay", TR("Exibição na viewport"), true, NULL)) {
        static const char* const disp[PART_DISPLAY_COUNT] = { N_("Nenhum"), N_("Renderizado"), N_("Ponto"), N_("Círculo"),
                                                              N_("Cruz"),   N_("Eixos"),       N_("Esfera"), N_("Objeto") };
        p_combo_u8(app, TR("Exibir como"), &ps->display_method, disp, PART_DISPLAY_COUNT);
        ui_tooltip(TR("Objeto: mostra o objeto ou a coleção do render, qualquer que seja o render (instanciado na GPU)"), -1);
        static const char* const cols[3] = { N_("Material"), N_("Velocidade"), N_("Idade") };
        p_combo_u8(app, TR("Cor"), &ps->display_color, cols, 3);
        if (ps->display_color == PART_COLOR_MATERIAL && ui_prop_color(TR("Cor sem material"), ps->color))
            undo_push(app, N_("Ajuste de partículas"));
        if (ps->display_method >= PART_DISPLAY_CIRCLE && ps->display_method <= PART_DISPLAY_AXIS)
            p_float(app, TR("Tamanho de exibição"), &ps->display_size, 0.005f, 0.0f, 1e3f, "%.3f m");
        bool objects = ps->display_method == PART_DISPLAY_OBJECT ||
                       (ps->display_method == PART_DISPLAY_RENDER && (ps->render_type == PART_RENDER_OBJECT || ps->render_type == PART_RENDER_COLLECTION));
        if (ps->display_method == PART_DISPLAY_OBJECT && ps->render_type != PART_RENDER_OBJECT && ps->render_type != PART_RENDER_COLLECTION) {
            if (ps->instance_collection >= 0) collection_panel(app, ps);
            else object_combo(app, TR("Objeto da instância"), &ps->instance_object, true, s->active);
        }
        ui_next_limits(UI_HARD_RANGE); // a percentage
        p_int(app, TR("Porcentagem exibida"), &ps->display_percentage, 0.5f, 1, 100);
        if (objects) {
            p_float(app, TR("Limite de triângulos (milhões)"), &ps->display_tri_budget, 0.5f, 0.1f, 1000.0f, "%.1f");
            ui_tooltip(TR("Com mais triângulos que isso, a viewport mostra uma parte menor das partículas (LOD)"), -1);
        }
        p_check(app, TR("Mostrar não nascidas"), &ps->show_unborn);
        p_check(app, TR("Mostrar mortas"), &ps->use_dead);
        p_check(app, TR("Na viewport"), &sys->show_viewport);
        p_check(app, TR("Simular na GPU"), &sys->use_gpu);
        if (sys->use_gpu && !particles_gpu_capable(ps))
            igTextDisabled("%s", TR("Enxame e expressão rodam na CPU."));
        else if (sys->use_gpu && sys->collide_with_count > 0)
            igTextDisabled("%s", TR("Colisão com outros sistemas roda na CPU."));
        ui_panel_end();
    }
    collision_panel(app, s, sys, ps);
    if (panel("pweights", TR("Pesos dos campos"), false, NULL)) {
        PhysWeights* w = &ps->weights;
        p_float(app, TR("Gravidade"), &w->gravity, 0.01f, -100.0f, 100.0f, "%.3f");
        p_float(app, TR("Todos"), &w->all, 0.01f, -100.0f, 100.0f, "%.3f");
        static const int types[] = { FIELD_FORCE, FIELD_WIND, FIELD_VORTEX, FIELD_MAGNET, FIELD_HARMONIC, FIELD_CHARGE,
                                     FIELD_LENNARDJ, FIELD_TURBULENCE, FIELD_DRAG };
        for (int k = 0; k < (int)(sizeof types / sizeof types[0]); k++)
            p_float(app, TR(phys_field_type_name(types[k])), &w->type[types[k]], 0.01f, -100.0f, 100.0f, "%.3f");
        ui_panel_end();
    }
}

// --- Physics tab ---------------------------------------------------------------------------------------------------
static bool f_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    bool r = ui_prop_float(label, v, speed, lo, hi, fmt);
    if (ui_prop_edited()) undo_push(app, N_("Ajuste de física"));
    return r;
}
static bool f_check(App* app, const char* label, bool* v) {
    bool r = ui_prop_check(label, v);
    if (r) undo_push(app, N_("Ajuste de física"));
    return r;
}
static bool f_combo(App* app, const char* label, uint8_t* v, const int* values, const char* const* names, int n) {
    int at = 0;
    const char* lab[16];
    for (int i = 0; i < n; i++) {
        lab[i] = TR(names[i]);
        if (values[i] == *v) at = i;
    }
    bool r = ui_prop_combo(label, &at, lab, n);
    if (r) {
        *v = (uint8_t)values[at];
        undo_push(app, N_("Ajuste de física"));
    }
    return r;
}

void ui_physics_tab(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return;
    Object* o = &s->objects[s->active];
    float sc = app->ui_scale;
    float w = (igGetContentRegionAvail().x - 4.0f * sc) * 0.5f;
    bool has_field = o->field.type != FIELD_NONE;
    if (ui_button(has_field ? TR("Sem campo de força") : TR("Campo de força"), ICON_FORCE_FIELD, w)) {
        phys_field_defaults(&o->field, has_field ? FIELD_NONE : FIELD_FORCE);
        undo_push(app, N_("Campo de força"));
    }
    igSameLine(0.0f, 4.0f * sc);
    bool can_collide = o->type == OBJ_MESH;
    if (can_collide && ui_button(o->collision.use ? TR("Sem colisão") : TR("Colisão"), ICON_PHYSICS, w)) {
        if (o->collision.use) {
            int mi = mods_find(s, s->active, MOD_COLLISION);
            if (mi >= 0) mods_remove(s, mi);
            o->collision.use = false;
        } else {
            mods_add(s, s->active, MOD_COLLISION);
        }
        undo_push(app, N_("Colisão"));
    }
    ui_sim_physics_buttons(app); // Rigid Body, Cloth, Fluid... (app_sim.h)
    igSpacing();
    if (o->field.type != FIELD_NONE && panel("ffield", TR("Campo de força"), true, NULL)) {
        PhysField* f = &o->field;
        static const int types[] = { FIELD_FORCE, FIELD_WIND, FIELD_VORTEX, FIELD_MAGNET, FIELD_HARMONIC, FIELD_CHARGE,
                                     FIELD_LENNARDJ, FIELD_TURBULENCE, FIELD_DRAG };
        const char* tnames[9];
        for (int k = 0; k < 9; k++) tnames[k] = phys_field_type_name(types[k]);
        f_combo(app, TR("Tipo"), &f->type, types, tnames, 9);
        static const int shapes[] = { FIELD_SHAPE_POINT, FIELD_SHAPE_LINE, FIELD_SHAPE_PLANE };
        static const char* const snames[] = { N_("Ponto"), N_("Linha"), N_("Plano") };
        f_combo(app, TR("Forma"), &f->shape, shapes, snames, 3);
        if (f->type == FIELD_DRAG) {
            f_float(app, TR("Linear"), &f->strength, 0.01f, -2.0f, 2.0f, "%.3f");
            f_float(app, TR("Quadrático"), &f->damping, 0.01f, -2.0f, 2.0f, "%.3f");
        } else {
            f_float(app, TR("Força"), &f->strength, 0.05f, -1e5f, 1e5f, "%.3f");
        }
        if (f->type == FIELD_HARMONIC) {
            f_float(app, TR("Amortecimento"), &f->damping, 0.01f, 0.0f, 10.0f, "%.3f");
            f_float(app, TR("Comprimento em repouso"), &f->size, 0.01f, 0.0f, 1e4f, "%.3f m");
        }
        if (f->type == FIELD_TURBULENCE) {
            f_float(app, TR("Tamanho"), &f->size, 0.01f, 0.0f, 1e4f, "%.3f");
            f_check(app, TR("Coordenadas globais"), &f->use_global_coords);
        }
        if (f->type == FIELD_FORCE) f_check(app, TR("Queda pela gravitação (1/r²)"), &f->use_gravitation);
        if (f->type != FIELD_HARMONIC && f->type != FIELD_DRAG) f_float(app, TR("Fluxo"), &f->flow, 0.01f, -1e3f, 1e3f, "%.3f");
        f_float(app, TR("Ruído"), &f->noise, 0.01f, 0.0f, 1e3f, "%.3f");
        int seed = f->seed;
        if (ui_prop_int(TR("Semente"), &seed, 0.2f, 1, 128, "%d")) f->seed = seed;
        if (ui_prop_edited()) undo_push(app, N_("Ajuste de física"));
        f_check(app, TR("Afeta a posição"), &f->apply_to_location);
        if (panel("ffall", TR("Queda"), false, NULL)) {
            static const int falls[] = { FIELD_FALL_SPHERE, FIELD_FALL_TUBE, FIELD_FALL_CONE };
            static const char* const fnames[] = { N_("Esfera"), N_("Tubo"), N_("Cone") };
            f_combo(app, TR("Forma da queda"), &f->falloff, falls, fnames, 3);
            static const int zd[] = { FIELD_Z_BOTH, FIELD_Z_POS, FIELD_Z_NEG };
            static const char* const znames[] = { N_("Ambos"), "+Z", "-Z" };
            f_combo(app, TR("Direção Z"), &f->z_dir, zd, znames, 3);
            f_float(app, TR("Potência"), &f->falloff_power, 0.05f, 0.0f, 10.0f, "%.3f");
            f_check(app, TR("Distância mínima"), &f->use_min_distance);
            if (f->use_min_distance) f_float(app, TR("Mínima"), &f->distance_min, 0.05f, 0.0f, 1e5f, "%.3f m");
            f_check(app, TR("Distância máxima"), &f->use_max_distance);
            if (f->use_max_distance) f_float(app, TR("Máxima"), &f->distance_max, 0.05f, 0.0f, 1e5f, "%.3f m");
            if (f->falloff != FIELD_FALL_SPHERE) {
                f_float(app, TR("Potência radial"), &f->radial_falloff, 0.05f, 0.0f, 10.0f, "%.3f");
                f_check(app, TR("Raio mínimo"), &f->use_radial_min);
                if (f->use_radial_min) f_float(app, TR("Raio mín."), &f->radial_min, 0.05f, 0.0f, 1e5f, "%.3f");
                f_check(app, TR("Raio máximo"), &f->use_radial_max);
                if (f->use_radial_max) f_float(app, TR("Raio máx."), &f->radial_max, 0.05f, 0.0f, 1e5f, "%.3f");
            }
            ui_panel_end();
        }
        ui_panel_end();
    }
    if (o->collision.use && panel("fcoll", TR("Colisão"), true, NULL)) {
        PhysCollision* c = &o->collision;
        f_float(app, TR("Amortecimento"), &c->damping, 0.01f, 0.0f, 1.0f, "%.3f");
        f_float(app, TR("Amortecimento aleatório"), &c->damping_random, 0.01f, 0.0f, 1.0f, "%.3f");
        f_float(app, TR("Atrito"), &c->friction, 0.01f, 0.0f, 1.0f, "%.3f");
        f_float(app, TR("Atrito aleatório"), &c->friction_random, 0.01f, 0.0f, 1.0f, "%.3f");
        f_float(app, TR("Permeabilidade"), &c->permeability, 0.01f, 0.0f, 1.0f, "%.3f");
        f_float(app, TR("Aderência"), &c->stickiness, 0.01f, 0.0f, 10.0f, "%.3f");
        f_check(app, TR("Mata as partículas"), &c->kill);
        f_check(app, TR("Só o lado das normais"), &c->cull);
        igSeparatorText(TR("Tecidos e corpos macios")); // Blender's Softbody & Cloth (cloth.c reads them)
        f_float(app, TR("Espessura externa"), &c->thickness_outer, 0.001f, 0.001f, 1.0f, "%.3f m");
        f_float(app, TR("Espessura interna"), &c->thickness_inner, 0.001f, 0.001f, 1.0f, "%.3f m");
        f_float(app, TR("Atrito##cloth"), &c->cloth_friction, 0.05f, 0.0f, 80.0f, "%.3f");
        f_float(app, TR("Amortecimento##cloth"), &c->cloth_damping, 0.01f, 0.0f, 1.0f, "%.3f");
        f_check(app, TR("Um lado só"), &c->use_normal);
        ui_panel_end();
    }
    if (panel("fgrav", TR("Gravidade da cena"), false, NULL)) {
        f_check(app, TR("Gravidade"), &s->use_gravity);
        if (ui_prop_vec3(TR("Vetor"), &s->gravity.x, 0.05f, "%.3f", 0)) {
        }
        if (ui_prop_edited()) undo_push(app, N_("Gravidade"));
        ui_panel_end();
    }
    // the systems on this object, a shortcut to the Particles tab
    int list[8];
    int n = o->type == OBJ_MESH ? particles_systems_of(s, s->active, list, 8) : 0;
    if (n) igTextDisabled(TR("%d sistema(s) de partículas: aba Partículas"), n);
    ui_sim_physics_panels(app); // the simulations of the physics wave (app_sim.h)
}

// --- Add menu -----------------------------------------------------------------------------------------------------
static const int FIELD_ORDER[] = { FIELD_FORCE, FIELD_WIND, FIELD_VORTEX, FIELD_MAGNET, FIELD_HARMONIC, FIELD_CHARGE,
                                   FIELD_LENNARDJ, FIELD_TURBULENCE, FIELD_DRAG };
// Blender's object names for Add > Force Field
static const char* field_object_name(int type) {
    switch (type) {
    case FIELD_FORCE: return "Force";
    case FIELD_WIND: return "Wind";
    case FIELD_VORTEX: return "Vortex";
    case FIELD_MAGNET: return "Magnet";
    case FIELD_HARMONIC: return "Harmonic";
    case FIELD_CHARGE: return "Charge";
    case FIELD_LENNARDJ: return "Lennard-Jones";
    case FIELD_TURBULENCE: return "Turbulence";
    case FIELD_DRAG: return "Drag";
    default: return "Field";
    }
}

static void add_field(App* app, int type) {
    Scene* s = &app->scene;
    Object* o = scene_new_object(s, OBJ_EMPTY, field_object_name(type), s->cursor);
    if (!o) return;
    o->empty_size = 1.0f;
    phys_field_defaults(&o->field, type);
    scene_select_only(s, s->object_count - 1);
    undo_push(app, N_("Adicionar campo de força"));
}

void ui_force_field_add_menu(App* app) {
    for (int k = 0; k < (int)(sizeof FIELD_ORDER / sizeof FIELD_ORDER[0]); k++)
        if (ui_menu_item(icon_force_field(FIELD_ORDER[k]), TR(phys_field_type_name(FIELD_ORDER[k])), -1,
                         false, true))
            add_field(app, FIELD_ORDER[k]);
}

// A new emitter at the 3D cursor with a system set up for an effect (presets that rain from above get a raised plane, a
// burst a small sphere, a swarm a cube to fill).
static void add_effect(App* app, int preset) {
    Scene* s = &app->scene;
    vec3 at = s->cursor;
    int prim = PRIM_PLANE;
    if (preset == PART_PRESET_EXPLOSION || preset == PART_PRESET_SPARKS) prim = PRIM_ICO_SPHERE;
    if (preset == PART_PRESET_SWARM || preset == PART_PRESET_DUST) prim = PRIM_CUBE;
    if (preset == PART_PRESET_RAIN || preset == PART_PRESET_SNOW) at.z += 5.0f;
    int o = scene_add_primitive(s, (PrimitiveType)prim, at);
    if (o < 0) return;
    Object* ob = &s->objects[o];
    if (preset == PART_PRESET_RAIN || preset == PART_PRESET_SNOW) ob->scale = v3(5.0f, 5.0f, 1.0f);
    if (preset == PART_PRESET_EXPLOSION || preset == PART_PRESET_SPARKS) ob->scale = v3(0.3f, 0.3f, 0.3f);
    if (preset == PART_PRESET_SMOKE || preset == PART_PRESET_FOUNTAIN) ob->scale = v3(0.3f, 0.3f, 1.0f);
    if (preset != PART_PRESET_DEFAULT) ob->display_type = DISPLAY_WIRE; // the emitter out of the way
    ob->hide_render = preset != PART_PRESET_DEFAULT;
    scene_rename_object(s, o, TR(particle_preset_name(preset)));
    int sys = particles_add_system(s, o);
    if (sys >= 0) particles_apply_preset(s, sys, preset);
    scene_select_only(s, o);
    s_active_uid = sys >= 0 ? s->particles.systems[sys].uid : 0;
    undo_push(app, N_("Adicionar partículas"));
}

void ui_particles_add_menu(App* app) {
    for (int p = 0; p < PART_PRESET_COUNT; p++)
        if (ui_menu_item(ICON_PARTICLES, TR(particle_preset_name(p)), -1, false, true)) add_effect(app, p);
}

void ui_physics_add_search(App* app, UiSearch* sr) {
    char text[160];
    for (int k = 0; k < (int)(sizeof FIELD_ORDER / sizeof FIELD_ORDER[0]); k++) {
        snprintf(text, sizeof text, "%s %s", TR(phys_field_type_name(FIELD_ORDER[k])), TR("Campo de força"));
        if (ui_search_match(text, sr->query) &&
            ui_search_item(sr, icon_force_field(FIELD_ORDER[k]), TR(phys_field_type_name(FIELD_ORDER[k])), TR("Campo de força"))) {
            add_field(app, FIELD_ORDER[k]);
            igCloseCurrentPopup();
        }
    }
    for (int p = 0; p < PART_PRESET_COUNT; p++) {
        snprintf(text, sizeof text, "%s %s", TR(particle_preset_name(p)), TR("Partículas"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_PARTICLES, TR(particle_preset_name(p)), TR("Partículas"))) {
            add_effect(app, p);
            igCloseCurrentPopup();
        }
    }
}
