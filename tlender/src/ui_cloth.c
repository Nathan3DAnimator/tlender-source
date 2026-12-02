// The Physics tab panels of cloth, soft bodies and ropes (app_sim.h: registered by ui_cloth_register), laid out as
// Blender 5.1's Cloth and Soft Body properties, with the Tlender extras (presets, weft, iterations, GPU, statistics).
#include <stdio.h>
#include <string.h>

#include "app_cloth.h"
#include "app_sim.h"
#include "cloth.h"
#include "modifier_types.h"
#include "physics.h"
#include "ui.h"

// --- Fields (each edit is an undo step; the modifier's settings changed: the stack evaluates again) ---------------
static void edited(App* app) {
    if (ui_prop_edited()) {
        mods_touch(&app->scene);
        undo_push(app, N_("Ajuste de tecido"));
    }
}
static bool c_float(App* app, const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    bool r = ui_prop_float(label, v, speed, lo, hi, fmt);
    edited(app);
    return r;
}
static bool c_int(App* app, const char* label, int* v, float speed, int lo, int hi) {
    bool r = ui_prop_int(label, v, speed, lo, hi, "%d");
    edited(app);
    return r;
}
static bool c_check(App* app, const char* label, bool* v) {
    bool r = ui_prop_check(label, v);
    if (r) {
        mods_touch(&app->scene);
        undo_push(app, N_("Ajuste de tecido"));
    }
    return r;
}
static bool c_slider(App* app, const char* label, float* v, float lo, float hi, const char* fmt) {
    bool r = ui_prop_slider_float(label, v, lo, hi, fmt);
    edited(app);
    return r;
}
// ui_panel_begin wants its ui_panel_end also when the panel is closed
static bool panel(const char* id, const char* label, bool default_open, bool* header_toggle) {
    if (ui_panel_begin(id, label, default_open, header_toggle)) return true;
    ui_panel_end();
    return false;
}

// A vertex group of the object's mesh by name ("" = none)
static void c_group(App* app, int object, const char* label, char* name, int cap) {
    Scene* s = &app->scene;
    const Object* o = &s->objects[object];
    const Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
    ui_prop_label(label);
    igSetNextItemWidth(-1.0f);
    char id[96];
    snprintf(id, sizeof id, "##grp_%s", label);
    bool changed = false;
    if (igBeginCombo(id, name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0)) && name[0]) {
            name[0] = 0;
            changed = true;
        }
        for (int g = 0; m && g < m->vgroup_count; g++) {
            igPushID_Int(g);
            if (igSelectable_Bool(m->vgroups[g].name, strcmp(name, m->vgroups[g].name) == 0, 0, V2(0, 0)) &&
                strcmp(name, m->vgroups[g].name) != 0) {
                snprintf(name, (size_t)cap, "%s", m->vgroups[g].name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    if (changed) {
        mods_touch(s);
        undo_push(app, N_("Ajuste de tecido"));
    }
}

static void weights_panel(App* app, PhysWeights* w) {
    if (!panel("cl_weights", TR("Pesos dos campos"), false, NULL)) return;
    c_float(app, TR("Gravidade"), &w->gravity, 0.01f, -100.0f, 100.0f, "%.3f");
    c_float(app, TR("Todos"), &w->all, 0.01f, -100.0f, 100.0f, "%.3f");
    static const int types[] = { FIELD_FORCE, FIELD_WIND, FIELD_VORTEX, FIELD_MAGNET, FIELD_HARMONIC, FIELD_CHARGE,
                                 FIELD_LENNARDJ, FIELD_TURBULENCE, FIELD_DRAG };
    for (int k = 0; k < (int)(sizeof types / sizeof types[0]); k++)
        c_float(app, TR(phys_field_type_name(types[k])), &w->type[types[k]], 0.01f, -100.0f, 100.0f, "%.3f");
    ui_panel_end();
}

// The status of the simulation and the cache buttons (Blender's Cache panel)
static void cache_panel(App* app, int mi, int* start, int* end) {
    Scene* s = &app->scene;
    if (!panel("cl_cache", TR("Cache"), true, NULL)) return;
    bool baked = cloth_is_baked(s, mi);
    if (baked) igBeginDisabled(true);
    c_int(app, TR("Início da simulação"), start, 0.2f, -100000, 100000);
    c_int(app, TR("Fim"), end, 0.2f, -100000, 100000);
    if (baked) igEndDisabled();
    ClothInfo ci;
    cloth_info(s, mi, &ci);
    igTextDisabled(TR("%d quadros no cache, %.1f MB%s"), ci.frames_cached, (double)ci.memory / 1048576.0,
                   baked ? TR(" (bake)") : (ci.outdated ? TR(" (desatualizado)") : ""));
    if (ci.verts)
        igTextDisabled(TR("%d vértices, %d subpassos, %.2f ms/quadro%s"), ci.verts, ci.substeps, ci.ms_step,
                       ci.gpu ? " (GPU)" : " (CPU)");
    if (ci.contacts || ci.self_contacts) igTextDisabled(TR("%d contatos, %d de autocolisão"), ci.contacts, ci.self_contacts);
    float w = (igGetContentRegionAvail().x - 4.0f * app->ui_scale) * 0.5f;
    if (!baked) {
        if (ui_button(TR("Bake"), ICON_REC, w)) app_cloth_bake(app, mi);
        igSameLine(0.0f, 4.0f * app->ui_scale);
        if (ui_button(TR("Limpar cache"), ICON_TRASH, w)) {
            cloth_reset(s, mi);
            app_set_status(app, "%s", TR("Cache do tecido limpo"));
        }
    } else if (ui_button(TR("Liberar bake"), ICON_TRASH, -1.0f)) {
        cloth_free_bake(s, mi);
        undo_push(app, N_("Liberar bake"));
    }
    if (ui_button(TR("Aplicar a forma atual"), ICON_MESH, -1.0f)) app_cloth_apply_shape(app, mi);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("A forma simulada deste quadro vira a malha do objeto (congela a pose)"));
    ui_panel_end();
}

// --- Cloth ----------------------------------------------------------------------------------------------------------
static void draw_cloth(App* app, int object) {
    Scene* s = &app->scene;
    int mi = mods_find(s, object, MOD_CLOTH);
    if (mi < 0) return;
    ClothSettings* c = &s->mods.items[mi].cloth;
    if (panel("cl_main", TR("Tecido"), true, NULL)) {
        // presets: Blender's (cotton, denim, leather, rubber, silk) and the Tlender ones
        const char* names[32];
        int np = cloth_preset_count();
        for (int k = 0; k < np && k < 32; k++) names[k] = TR(cloth_preset_at(k)->name);
        int sel = -1;
        ui_prop_label(TR("Predefinição"));
        igSetNextItemWidth(-1.0f);
        if (igBeginCombo("##cl_preset", TR("Escolher..."), 0)) {
            for (int k = 0; k < np && k < 32; k++) {
                if (igSelectable_Bool(names[k], false, 0, V2(0, 0))) sel = k;
                if (cloth_preset_at(k)->hint && igIsItemHovered(0)) igSetTooltip("%s", TR(cloth_preset_at(k)->hint));
            }
            igEndCombo();
        }
        if (sel >= 0) {
            cloth_apply_preset(c, cloth_preset_at(sel)->id);
            mods_touch(s);
            undo_push(app, N_("Predefinição de tecido"));
        }
        c_int(app, TR("Passos de qualidade"), &c->quality, 0.1f, 1, 80);
        c_float(app, TR("Multiplicador de velocidade"), &c->time_scale, 0.01f, 0.0f, 10.0f, "%.3f");
        c_int(app, TR("Iterações"), &c->iterations, 0.1f, 1, 32);
        c_check(app, TR("Simular na GPU"), &c->use_gpu);
        ui_panel_end();
    }
    if (panel("cl_phys", TR("Propriedades físicas"), true, NULL)) {
        c_float(app, TR("Massa do vértice"), &c->mass, 0.005f, 0.0f, 10000.0f, "%.3f kg");
        c_float(app, TR("Viscosidade do ar"), &c->air_damping, 0.01f, 0.0f, 10.0f, "%.3f");
        c_float(app, TR("Trama / urdume"), &c->weft_scale, 0.01f, 0.01f, 100.0f, "%.3f");
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Rigidez da trama (V do mapa UV) relativa à do urdume (U); 1 = igual"));
        ui_panel_end();
    }
    if (panel("cl_stiff", TR("Rigidez"), true, NULL)) {
        c_float(app, TR("Tensão"), &c->tension_stiffness, 0.1f, 0.0f, 10000.0f, "%.3f");
        c_float(app, TR("Compressão"), &c->compression_stiffness, 0.1f, 0.0f, 10000.0f, "%.3f");
        c_float(app, TR("Cisalhamento"), &c->shear_stiffness, 0.1f, 0.0f, 10000.0f, "%.3f");
        c_float(app, TR("Dobra"), &c->bending_stiffness, 0.01f, 0.0f, 10000.0f, "%.3f");
        ui_panel_end();
    }
    if (panel("cl_damp", TR("Amortecimento"), true, NULL)) {
        c_float(app, TR("Tensão"), &c->tension_damping, 0.1f, 0.0f, 50.0f, "%.3f");
        c_float(app, TR("Compressão"), &c->compression_damping, 0.1f, 0.0f, 50.0f, "%.3f");
        c_float(app, TR("Cisalhamento"), &c->shear_damping, 0.1f, 0.0f, 50.0f, "%.3f");
        c_float(app, TR("Dobra"), &c->bending_damping, 0.01f, 0.0f, 1000.0f, "%.3f");
        ui_panel_end();
    }
    bool pressure = c->use_pressure;
    if (panel("cl_press", TR("Pressão"), false, &pressure)) {
        c_float(app, TR("Pressão"), &c->uniform_pressure_force, 0.1f, -10000.0f, 10000.0f, "%.3f");
        c_check(app, TR("Volume personalizado"), &c->use_pressure_volume);
        if (c->use_pressure_volume) c_float(app, TR("Volume alvo"), &c->target_volume, 0.01f, 0.0f, 10000.0f, "%.3f m³");
        c_float(app, TR("Escala da pressão"), &c->pressure_factor, 0.01f, 0.0f, 10000.0f, "%.3f");
        c_group(app, object, TR("Grupo de vértices"), c->vertex_group_pressure, TL_CLOTH_GROUP_LEN);
        ui_panel_end();
    }
    if (pressure != c->use_pressure) {
        c->use_pressure = pressure;
        mods_touch(s);
        undo_push(app, N_("Ajuste de tecido"));
    }
    cache_panel(app, mi, &c->frame_start, &c->frame_end);
    if (panel("cl_shape", TR("Forma"), true, NULL)) {
        c_group(app, object, TR("Grupo de fixação"), c->vertex_group_mass, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Rigidez da fixação"), &c->pin_stiffness, 0.01f, 0.0f, 50.0f, "%.3f");
        c_check(app, TR("Costura"), &c->use_sewing_springs);
        if (c->use_sewing_springs) c_float(app, TR("Força máxima da costura"), &c->sewing_force_max, 0.1f, 0.0f, 10000.0f, "%.3f");
        if (c->use_sewing_springs && igIsItemHovered(0))
            igSetTooltip("%s", TR("As arestas soltas da malha puxam os seus vértices um para o outro (costuras)"));
        c_group(app, object, TR("Grupo de encolhimento"), c->vertex_group_shrink, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Encolher"), &c->shrink_min, 0.005f, -1.0f, 1.0f, "%.3f");
        c_float(app, TR("Encolhimento máximo"), &c->shrink_max, 0.005f, -1.0f, 1.0f, "%.3f");
        c_check(app, TR("Malha dinâmica"), &c->use_dynamic_mesh);
        c_check(app, TR("Amarras de longo alcance"), &c->use_tethers);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("O tecido pendurado não estica mais do que o material permite"));
        ui_panel_end();
    }
    if (panel("cl_tear", TR("Rasgar e cortar"), false, NULL)) { // S20
        Scene* sc = &app->scene;
        ui_prop_label(TR("Curva do rasgo"));
        igSetNextItemWidth(-1.0f);
        if (igBeginCombo("##cl_tear_curve", c->tear_curve[0] ? c->tear_curve : TR("(nenhum)"), 0)) {
            bool changed = false;
            if (igSelectable_Bool(TR("(nenhum)"), !c->tear_curve[0], 0, V2(0, 0)) && c->tear_curve[0]) {
                c->tear_curve[0] = 0;
                changed = true;
            }
            for (int i = 0; i < sc->object_count; i++) {
                const Object* t = &sc->objects[i];
                if (i == object || (t->type != OBJ_CURVE && t->type != OBJ_MESH) || t->mesh < 0) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(t->name, !strcmp(t->name, c->tear_curve), 0, V2(0, 0)) && strcmp(t->name, c->tear_curve) != 0) {
                    snprintf(c->tear_curve, sizeof c->tear_curve, "%s", t->name);
                    changed = true;
                }
                igPopID();
            }
            igEndCombo();
            if (changed) {
                mods_touch(sc);
                undo_push(app, N_("Ajuste de tecido"));
            }
        }
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("As arestas do tecido que ficam debaixo desta curva (ou das arestas deste objeto) são o caminho por onde ele pode rasgar ou ser cortado. Nada aparece no pano até ele abrir."));
        c_group(app, object, TR("Grupo do rasgo"), c->vertex_group_tear, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Abertura que rasga"), &c->tear_gap, 0.001f, 0.0f, 10.0f, "%.3f m");
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Um ponto do caminho rasga quando os dois lados dele são puxados para mais longe um do outro do que isto. 0: não rasga pela força (só o corte)."));
        c_int(app, TR("Cortar no quadro"), &c->cut_frame, 0.2f, 0, 100000);
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("A partir deste quadro o caminho inteiro é cortado, como com uma faca. 0: sem corte."));
        ClothInfo ti;
        cloth_info(sc, mi, &ti);
        if (ti.tear_welds > 0) igTextDisabled(TR("%d pontos no caminho, %d abertos"), ti.tear_welds, ti.tear_torn);
        else if (c->tear_curve[0] || c->vertex_group_tear[0]) igTextDisabled("%s", TR("O caminho não cruza o tecido."));
        ui_panel_end();
    }
    if (panel("cl_internal", TR("Molas internas"), false, &c->use_internal_springs)) { // S20
        igBeginDisabled(!c->use_internal_springs);
        c_float(app, TR("Comprimento máximo"), &c->internal_spring_max_length, 0.01f, 0.0f, 1000.0f, "%.3f m");
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Só liga vértices até esta distância um do outro. 0: sem limite."));
        float deg = c->internal_spring_max_diversion * 57.29578f;
        if (c_float(app, TR("Desvio máximo"), &deg, 0.5f, 1.0f, 90.0f, "%.1f°")) c->internal_spring_max_diversion = deg / 57.29578f;
        c_float(app, TR("Rigidez interna"), &c->internal_tension_stiffness, 0.1f, 0.0f, 10000.0f, "%.3f");
        igEndDisabled();
        if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            igSetTooltip("%s", TR("Numa malha fechada (almofada, boneco de pano), cada vértice é ligado por uma mola ao vértice do outro lado do volume: a peça mantém o corpo sem pressão."));
        ui_panel_end();
    }
    if (panel("cl_coll", TR("Colisões"), true, NULL)) {
        c_check(app, TR("Colisão com objetos"), &c->use_collision);
        if (c->use_collision) {
            c_float(app, TR("Distância"), &c->distance_min, 0.001f, 0.001f, 1.0f, "%.3f m");
            c_float(app, TR("Atrito"), &c->friction, 0.05f, 0.0f, 80.0f, "%.3f");
            c_float(app, TR("Amortecimento"), &c->collision_damping, 0.01f, 0.0f, 1.0f, "%.3f");
            c_group(app, object, TR("Grupo de colisão"), c->vertex_group_object_collisions, TL_CLOTH_GROUP_LEN);
        }
        c_check(app, TR("Autocolisão"), &c->use_self_collision);
        if (c->use_self_collision) {
            c_float(app, TR("Atrito##self"), &c->self_friction, 0.05f, 0.0f, 80.0f, "%.3f");
            c_float(app, TR("Distância##self"), &c->self_distance_min, 0.001f, 0.001f, 0.1f, "%.3f m");
            c_group(app, object, TR("Grupo da autocolisão"), c->vertex_group_self_collisions, TL_CLOTH_GROUP_LEN);
        }
        ui_panel_end();
    }
    if (panel("cl_propw", TR("Pesos das propriedades"), false, NULL)) {
        c_group(app, object, TR("Grupo estrutural"), c->vertex_group_structural_stiffness, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Tensão máxima"), &c->tension_stiffness_max, 0.1f, 0.0f, 10000.0f, "%.3f");
        c_float(app, TR("Compressão máxima"), &c->compression_stiffness_max, 0.1f, 0.0f, 10000.0f, "%.3f");
        c_group(app, object, TR("Grupo da dobra"), c->vertex_group_bending, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Dobra máxima"), &c->bending_stiffness_max, 0.01f, 0.0f, 10000.0f, "%.3f");
        ui_panel_end();
    }
    if (panel("cl_extra", TR("Vento e memória"), false, NULL)) {
        c_float(app, TR("Vento nas faces"), &c->wind_factor, 0.01f, 0.0f, 10.0f, "%.3f");
        c_float(app, TR("Memória do cache"), &c->cache_budget_mb, 16.0f, 16.0f, 65536.0f, "%.0f MB");
        ui_panel_end();
    }
    weights_panel(app, &c->weights);
}

// --- Soft body ------------------------------------------------------------------------------------------------------
static void draw_softbody(App* app, int object) {
    Scene* s = &app->scene;
    int mi = mods_find(s, object, MOD_SOFTBODY);
    if (mi < 0) return;
    SoftBodySettings* sb = &s->mods.items[mi].softbody;
    if (panel("sb_main", TR("Corpo macio"), true, NULL)) {
        const char* names[16];
        int np = softbody_preset_count();
        for (int k = 0; k < np && k < 16; k++) names[k] = TR(softbody_preset_at(k)->name);
        int sel = -1;
        ui_prop_label(TR("Predefinição"));
        igSetNextItemWidth(-1.0f);
        if (igBeginCombo("##sb_preset", TR("Escolher..."), 0)) {
            for (int k = 0; k < np && k < 16; k++)
                if (igSelectable_Bool(names[k], false, 0, V2(0, 0))) sel = k;
            igEndCombo();
        }
        if (sel >= 0) {
            softbody_apply_preset(sb, softbody_preset_at(sel)->id);
            mods_touch(s);
            undo_push(app, N_("Predefinição de corpo macio"));
        }
        c_float(app, TR("Massa do vértice"), &sb->mass, 0.01f, 0.0f, 10000.0f, "%.3f kg");
        c_float(app, TR("Atrito"), &sb->friction, 0.01f, 0.0f, 50.0f, "%.3f");
        c_float(app, TR("Velocidade"), &sb->speed, 0.01f, 0.01f, 100.0f, "%.3f");
        c_int(app, TR("Passos de qualidade"), &sb->quality, 0.1f, 1, 80);
        c_int(app, TR("Iterações"), &sb->iterations, 0.1f, 1, 32);
        c_check(app, TR("Simular na GPU"), &sb->use_gpu);
        ui_panel_end();
    }
    if (panel("sb_vol", TR("Volume"), true, NULL)) {
        c_slider(app, TR("Manter a forma"), &sb->shape_stiffness, 0.0f, 1.0f, "%.3f");
        c_slider(app, TR("Manter o volume"), &sb->volume_stiffness, 0.0f, 1.0f, "%.3f");
        c_float(app, TR("Tamanho dos grupos"), &sb->cluster_size, 0.01f, 0.02f, 1.0f, "%.3f");
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Raio dos grupos de casamento de forma, relativo ao tamanho do objeto"));
        ui_panel_end();
    }
    bool goal = sb->use_goal;
    if (panel("sb_goal", TR("Meta"), true, &goal)) {
        c_group(app, object, TR("Grupo de vértices"), sb->vertex_group_goal, TL_CLOTH_GROUP_LEN);
        c_float(app, TR("Padrão"), &sb->goal_default, 0.01f, 0.0f, 1.0f, "%.3f");
        c_float(app, TR("Mínimo"), &sb->goal_min, 0.01f, 0.0f, 1.0f, "%.3f");
        c_float(app, TR("Máximo"), &sb->goal_max, 0.01f, 0.0f, 1.0f, "%.3f");
        c_float(app, TR("Rigidez"), &sb->goal_spring, 0.01f, 0.0f, 0.999f, "%.3f");
        c_float(app, TR("Amortecimento"), &sb->goal_friction, 0.01f, 0.0f, 50.0f, "%.3f");
        ui_panel_end();
    }
    if (goal != sb->use_goal) {
        sb->use_goal = goal;
        mods_touch(s);
        undo_push(app, N_("Ajuste de tecido"));
    }
    bool edges = sb->use_edges;
    if (panel("sb_edges", TR("Arestas"), true, &edges)) {
        c_float(app, TR("Puxar"), &sb->pull, 0.01f, 0.0f, 0.999f, "%.3f");
        c_float(app, TR("Empurrar"), &sb->push, 0.01f, 0.0f, 0.999f, "%.3f");
        c_float(app, TR("Amortecimento"), &sb->damping, 0.01f, 0.0f, 50.0f, "%.3f");
        c_float(app, TR("Dobra"), &sb->bend, 0.01f, 0.0f, 10.0f, "%.3f");
        c_float(app, TR("Cisalhamento"), &sb->shear, 0.01f, 0.0f, 1.0f, "%.3f");
        ui_panel_end();
    }
    if (edges != sb->use_edges) {
        sb->use_edges = edges;
        mods_touch(s);
        undo_push(app, N_("Ajuste de tecido"));
    }
    if (panel("sb_coll", TR("Colisões"), true, NULL)) {
        c_float(app, TR("Distância"), &sb->collision_distance, 0.001f, 0.0f, 1.0f, "%.3f m");
        c_check(app, TR("Autocolisão"), &sb->use_self_collision);
        ui_panel_end();
    }
    cache_panel(app, mi, &sb->frame_start, &sb->frame_end);
    weights_panel(app, &sb->weights);
}

// --- Rope -----------------------------------------------------------------------------------------------------------
static void object_name_combo(App* app, const char* label, char* name, int cap, int skip) {
    Scene* s = &app->scene;
    ui_prop_label(label);
    igSetNextItemWidth(-1.0f);
    char id[96];
    snprintf(id, sizeof id, "##robj_%s", label);
    bool changed = false;
    if (igBeginCombo(id, name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0)) && name[0]) {
            name[0] = 0;
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            if (i == skip) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, strcmp(name, s->objects[i].name) == 0, 0, V2(0, 0))) {
                snprintf(name, (size_t)cap, "%s", s->objects[i].name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    if (changed) {
        mods_touch(s);
        undo_push(app, N_("Ajuste de tecido"));
    }
}

static void draw_rope(App* app, int object) {
    Scene* s = &app->scene;
    int mi = mods_find(s, object, MOD_ROPE);
    if (mi < 0) return;
    RopeSettings* r = &s->mods.items[mi].rope;
    if (panel("rp_main", TR("Corda"), true, NULL)) {
        const char* names[16];
        int np = rope_preset_count();
        for (int k = 0; k < np && k < 16; k++) names[k] = TR(rope_preset_at(k)->name);
        int sel = -1;
        ui_prop_label(TR("Predefinição"));
        igSetNextItemWidth(-1.0f);
        if (igBeginCombo("##rp_preset", TR("Escolher..."), 0)) {
            for (int k = 0; k < np && k < 16; k++)
                if (igSelectable_Bool(names[k], false, 0, V2(0, 0))) sel = k;
            igEndCombo();
        }
        if (sel >= 0) {
            rope_apply_preset(r, rope_preset_at(sel)->id);
            mods_touch(s);
            undo_push(app, N_("Predefinição de corda"));
        }
        c_float(app, TR("Raio"), &r->radius, 0.001f, 0.0005f, 10.0f, "%.4f m");
        c_int(app, TR("Lados do tubo"), &r->sides, 0.1f, 0, 64);
        c_float(app, TR("Comprimento do segmento"), &r->segment_length, 0.001f, 0.0f, 10.0f, "%.3f m");
        c_float(app, TR("Massa por metro"), &r->mass_per_meter, 0.01f, 0.0001f, 1000.0f, "%.3f kg/m");
        c_int(app, TR("Passos de qualidade"), &r->quality, 0.1f, 1, 80);
        c_int(app, TR("Iterações"), &r->iterations, 0.1f, 1, 32);
        ui_panel_end();
    }
    if (panel("rp_stiff", TR("Rigidez"), true, NULL)) {
        c_slider(app, TR("Estiramento"), &r->stretch_stiffness, 0.0f, 1.0f, "%.3f");
        c_slider(app, TR("Dobra"), &r->bend_stiffness, 0.0f, 1.0f, "%.3f");
        c_slider(app, TR("Torção"), &r->twist_stiffness, 0.0f, 1.0f, "%.3f");
        c_slider(app, TR("Amortecimento"), &r->damping, 0.0f, 1.0f, "%.3f");
        c_float(app, TR("Viscosidade do ar"), &r->air_damping, 0.01f, 0.0f, 10.0f, "%.3f");
        ui_panel_end();
    }
    if (panel("rp_attach", TR("Fixação"), true, NULL)) {
        c_group(app, object, TR("Grupo de fixação"), r->vertex_group_pin, TL_CLOTH_GROUP_LEN);
        object_name_combo(app, TR("Início preso a"), r->attach_start_object, TL_CLOTH_GROUP_LEN, object);
        object_name_combo(app, TR("Fim preso a"), r->attach_end_object, TL_CLOTH_GROUP_LEN, object);
        ui_panel_end();
    }
    if (panel("rp_coll", TR("Colisões"), true, NULL)) {
        c_check(app, TR("Colisão com objetos"), &r->use_collision);
        c_float(app, TR("Atrito"), &r->friction, 0.01f, 0.0f, 10.0f, "%.3f");
        ui_panel_end();
    }
    cache_panel(app, mi, &r->frame_start, &r->frame_end);
    weights_panel(app, &r->weights);
}

// --- Registration ---------------------------------------------------------------------------------------------------
static bool is_mesh(App* app, int object) { return app->scene.objects[object].type == OBJ_MESH; }
static bool cloth_on(App* app, int object) { return mods_find(&app->scene, object, MOD_CLOTH) >= 0; }
static bool sb_on(App* app, int object) { return mods_find(&app->scene, object, MOD_SOFTBODY) >= 0; }
static bool rope_on(App* app, int object) { return mods_find(&app->scene, object, MOD_ROPE) >= 0; }
static void cloth_toggle(App* app, int object) { app_cloth_toggle(app, object, MOD_CLOTH); }
static void sb_toggle(App* app, int object) { app_cloth_toggle(app, object, MOD_SOFTBODY); }
static void rope_toggle(App* app, int object) { app_cloth_toggle(app, object, MOD_ROPE); }

void ui_cloth_register(void) {
    SimPanel cloth = { "cloth", N_("Tecido"), ICON_CLOTH, 40, is_mesh, cloth_on, cloth_toggle, draw_cloth };
    SimPanel sb = { "softbody", N_("Corpo macio"), ICON_SOFTBODY, 41, is_mesh, sb_on, sb_toggle, draw_softbody };
    SimPanel rope = { "rope", N_("Corda"), ICON_ROPE, 42, is_mesh, rope_on, rope_toggle, draw_rope };
    app_sim_panel_register(&cloth);
    app_sim_panel_register(&sb);
    app_sim_panel_register(&rope);
    app_cloth_register_presets();
}
