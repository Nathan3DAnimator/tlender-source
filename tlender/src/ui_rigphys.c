// The UI of the rig physics (ui_rigphys.h): the Bone tab's Dynamics and Muscle & Fat panels, the Physics tab's
// "Física dos ossos" (armatures) and "Músculos e gordura" (meshes), the modifier's panel and the viewport overlay.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "app.h"
#include "app_sim.h"
#include "modifier_types.h"
#include "rigphys.h"
#include "sim.h"
#include "tasks.h"
#include "ui.h"
#include "ui_rigphys.h"

// --- Helpers --------------------------------------------------------------------------------------------------------------

static void edited(App* app, Armature* a, const char* undo) {
    if (ui_prop_edited()) {
        (void)a;
        undo_push(app, undo);
    }
}

static bool f_prop(App* app, Armature* a, const char* label, float* v, float speed, float lo, float hi, const char* fmt,
                   const char* tip, const char* undo) {
    bool r = ui_prop_float(label, v, speed, lo, hi, fmt);
    if (tip) igSetItemTooltip("%s", tip);
    edited(app, a, undo);
    return r;
}

static bool deg_prop(App* app, Armature* a, const char* label, float* rad, float lo, float hi, const char* tip, const char* undo) {
    float d = TL_RAD2DEG(*rad);
    bool r = ui_prop_float(label, &d, 0.5f, lo, hi, "%.1f°");
    if (r) *rad = TL_DEG2RAD(d);
    if (tip) igSetItemTooltip("%s", tip);
    edited(app, a, undo);
    return r;
}

static bool c_prop(App* app, const char* label, bool* v, const char* tip, const char* undo) {
    bool r = ui_prop_check(label, v);
    if (tip) igSetItemTooltip("%s", tip);
    if (r) undo_push(app, undo);
    return r;
}

static int active_armature_object(App* app) {
    Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE || app->mode == MODE_EDIT ? app->edit_object : s->active;
    return obj >= 0 && obj < s->object_count && s->objects[obj].type == OBJ_ARMATURE ? obj : -1;
}

// The registry instance of an object (the cache bar, Bake), -1.
static int sim_instance_of(const Scene* s, int object, bool fat) {
    const SimType* t = sim_type_find("RIGPHYS");
    if (!t) return -1;
    int n = t->count(s);
    for (int i = 0; i < n; i++) {
        char name[128];
        int obj = -1;
        t->instance(s, i, name, sizeof name, &obj);
        bool is_fat = strstr(name, TR("gordura")) != NULL;
        if (obj == object && is_fat == fat) return i;
    }
    return -1;
}

typedef struct BakeJob {
    int object;
    bool fat;
} BakeJob;
static BakeJob s_bake;

static void bake_job(App* app, void* user) {
    (void)user;
    const SimType* t = sim_type_find("RIGPHYS");
    int i = sim_instance_of(&app->scene, s_bake.object, s_bake.fat);
    char err[256] = "";
    if (t && i >= 0 && t->bake(&app->scene, i, task_busy_id(), err, sizeof err)) app_set_status(app, "%s", TR("Bake concluído"));
    else app_set_status(app, "%s: %s", TR("Bake"), err[0] ? err : TR("falhou"));
}

static void cache_buttons(App* app, int object, bool fat) {
    Scene* s = &app->scene;
    const SimType* t = sim_type_find("RIGPHYS");
    int i = sim_instance_of(s, object, fat);
    float sc = app->ui_scale;
    if (!t || i < 0) {
        igTextDisabled("%s", TR("Toque a linha do tempo para simular"));
        return;
    }
    SimStats st;
    t->stats(s, i, &st);
    igTextDisabled("%s", st.info);
    igTextDisabled(TR("%d quadros no cache, %.2f ms por quadro%s"), st.frames_cached, st.ms_step, st.baked ? TR(" (bake)") : "");
    float w = (igGetContentRegionAvail().x - 4 * sc) * 0.5f;
    if (!st.baked) {
        if (ui_button(TR("Bake"), ICON_REC, w)) {
            s_bake.object = object;
            s_bake.fat = fat;
            app_busy_run(app, N_("Bake da física do rig"), NULL, TASK_CANCELLABLE, bake_job, NULL);
        }
        igSetItemTooltip("%s", TR("Simula todo o intervalo da cena e congela o resultado"));
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Limpar cache"), ICON_TRASH, w)) {
            t->reset(s, i);
            app_set_status(app, "%s", TR("Cache da física do rig limpo"));
        }
    } else if (ui_button(TR("Liberar bake"), ICON_TRASH, -1.0f)) {
        t->free_bake(s, i);
        undo_push(app, N_("Liberar bake"));
    }
}

// --- Bone tab ---------------------------------------------------------------------------------------------------------------

// The settings of a bone's simulation by its kind (the Bone Simulation tab, ui_bonesim.c): the motion of the tail, the
// head's spring of a jiggle, the collision.
void ui_bone_dyn_params(App* app, Armature* a, int bone) {
    Bone* b = &a->bones[bone];
    BoneDynamics* d = &b->dyn;
    const char* U = N_("Simulação do osso");
    int kind = bonesim_kind(b);
    if (kind != BSK_NONE && kind != BSK_COLLIDER) {
        if (ui_panel_begin("bonesim_motion", TR("Movimento"), true, NULL)) {
            f_prop(app, a, TR("Rigidez"), &d->stiffness, 0.005f, 0, 1, "%.3f",
                   TR("Quanto o osso volta à pose animada a cada quadro (1: segue a animação, 0: solto como uma corrente)"), U);
            f_prop(app, a, TR("Amortecimento"), &d->damping, 0.005f, 0, 1, "%.3f", TR("Velocidade perdida por quadro"), U);
            f_prop(app, a, TR("Gravidade"), &d->gravity, 0.01f, -10, 10, "%.2f", TR("Fator da gravidade da cena"), U);
            f_prop(app, a, TR("Inércia"), &d->inertia, 0.01f, 0, 1, "%.2f",
                   TR("1: guarda o movimento no mundo (atrasa quando o personagem anda ou gira); 0: segue o pai rígido"), U);
            f_prop(app, a, TR("Resistência do ar"), &d->drag, 0.005f, 0, 1, "%.3f", NULL, U);
            deg_prop(app, a, TR("Limite de ângulo"), &d->angle_limit, 0, 180, TR("O cone em volta da direção animada"), U);
            f_prop(app, a, TR("Vento"), &d->wind, 0.01f, 0, 10, "%.2f", TR("Fator dos campos de força (vento, turbulência)"), U);
        }
        ui_panel_end();
    }
    if (kind == BSK_JIGGLE) {
        if (ui_panel_begin("bonesim_jiggle", TR("Mola da cabeça"), true, NULL)) {
            f_prop(app, a, TR("Frequência"), &d->jiggle_freq, 0.02f, 0.1f, 20, "%.2f Hz", TR("Mais alta: firme; mais baixa: mole"), U);
            f_prop(app, a, TR("Amortecimento da mola"), &d->jiggle_damping, 0.005f, 0, 2, "%.3f",
                   TR("0: balança muito tempo; 1: para sem passar do ponto"), U);
            f_prop(app, a, TR("Alcance"), &d->jiggle_range, 0.005f, 0, 2, "%.3f",
                   TR("O maior afastamento da cabeça animada (em comprimentos do osso)"), U);
            f_prop(app, a, TR("Caimento"), &d->jiggle_gravity, 0.01f, 0, 2, "%.2f", TR("Quanto a gravidade puxa a mola para baixo"), U);
        }
        ui_panel_end();
    }
    if (kind == BSK_NONE) return;
    if (ui_panel_begin("bonesim_collision", TR("Colisão"), true, NULL)) {
        f_prop(app, a, TR("Raio"), &d->radius, 0.002f, 0, 100, "%.3f m", TR("Raio da cápsula do osso"), U);
        if (kind != BSK_COLLIDER) {
            c_prop(app, TR("Colidir com ossos"), &d->collide_bones, TR("A cápsula bate nas cápsulas dos outros ossos"), U);
            c_prop(app, TR("Colidir com malhas"), &d->collide_mesh,
                   TR("Bate no corpo e nas malhas com Colisão; a parte da malha com peso desta cadeia é ignorada"), U);
        } else {
            igTextWrapped("%s", TR("Sem dinâmica, a cápsula deste osso empurra os ossos dinâmicos (corpo, pernas, cabeça)"));
        }
    }
    ui_panel_end();
}

static int tissue_key_state(const Scene* s, int obj, const Bone* b) {
    const Action* act = scene_action_c(s, s->objects[obj].layer_action[s->layer_active]);
    const FCurve* cu = act ? action_find_curve_c(act, b->name, CH_PROP, "tissue_activation") : NULL;
    if (!cu || cu->count == 0) return 0;
    return fcurve_find_key(cu, (float)s->frame_current) >= 0 ? 2 : 1;
}

void ui_bone_tissue_panel(App* app, Armature* a, int bone) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    BoneTissue* t = &b->tissue;
    bool has = t->muscle > 0 || t->fat > 0;
    if (!ui_panel_begin("bone_tissue", TR("Músculo e gordura"), has, NULL)) {
        ui_panel_end();
        return;
    }
    const char* U = N_("Músculo e gordura");
    if (!b->deform) igTextDisabled("%s", TR("O osso não deforma: ligue Deformar para usar"));
    ui_prop_label(TR("Predefinição"));
    igSetNextItemWidth(-1);
    if (igBeginCombo("##tispreset", TR("Escolher..."), 0)) {
        for (int p = 0; p < TISSUE_PRESET_COUNT; p++)
            if (igSelectable_Bool(TR(bone_tissue_preset_name(p)), false, 0, V2(0, 0))) {
                if (!rigphys_apply_tissue_preset(a, p, true)) bone_tissue_preset(t, p);
                undo_push(app, U);
            }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Aplica aos ossos selecionados (ou só a este). Use o modificador Muscles & Fat na malha"));
    igSeparatorText(TR("Músculo"));
    f_prop(app, a, TR("Volume do músculo"), &t->muscle, 0.005f, 0, 2, "%.3f",
           TR("Quanto o músculo incha contraído (fração da distância ao osso)"), U);
    f_prop(app, a, TR("Flexão"), &t->flex, 0.01f, 0, 4, "%.2f",
           TR("Quanto a dobra do osso filho para o lado do músculo o contrai"), U);
    // activation: keyable
    int ks = app->mode == MODE_POSE ? tissue_key_state(s, s->active, b) : 0;
    int colors = 0;
    if (ks == 2) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f)), colors = 1;
    else if (ks == 1) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f)), colors = 1;
    bool act_edit = ui_prop_float(TR("Ativação"), &t->activation, 0.005f, 0, 1, "%.3f");
    (void)act_edit;
    igSetItemTooltip("%s", TR("Tensão sem dobrar (animável: I com o mouse em cima ou o botão ao lado)"));
    if (colors) igPopStyleColor(colors);
    if (ui_prop_edited()) {
        if (app->autokey && app->mode == MODE_POSE)
            anim_key_prop(s, s->active, b->name, "tissue_activation", t->activation, (float)s->frame_current, s->layer_active);
        undo_push(app, U);
    }
    if (app->mode == MODE_POSE) {
        if (ui_button(TR("Inserir keyframe da ativação"), ICON_KEYFRAME, -1.0f) ||
            (igIsItemHovered(0) && igIsKeyPressed_Bool(ImGuiKey_I, false))) {
            anim_key_prop(s, s->active, b->name, "tissue_activation", t->activation, (float)s->frame_current, s->layer_active);
            undo_push(app, N_("Inserir keyframe"));
        }
    }
    f_prop(app, a, TR("Preservar volume"), &t->volume, 0.01f, 0, 1, "%.2f",
           TR("Esticado o músculo afina; contraído ele encurta ao longo do osso"), U);
    f_prop(app, a, TR("Deslizamento da pele"), &t->slide, 0.01f, 0, 1, "%.2f",
           TR("A pele desliza para o meio do músculo quando ele contrai"), U);
    f_prop(app, a, TR("Centro"), &t->center, 0.005f, -0.5f, 1.5f, "%.3f", TR("Ao longo do osso: 0 cabeça, 1 cauda"), U);
    f_prop(app, a, TR("Comprimento"), &t->length, 0.005f, 0.02f, 2, "%.3f", TR("Fração do osso"), U);
    deg_prop(app, a, TR("Lado"), &t->side, -180, 180, TR("Em volta do eixo Y do osso: 0 é +Z, 90 é +X"), U);
    f_prop(app, a, TR("Abertura"), &t->spread, 0.005f, 0.02f, 1, "%.3f", TR("1: em volta toda"), U);
    igSeparatorText(TR("Gordura"));
    f_prop(app, a, TR("Balanço"), &t->fat, 0.005f, 0, 2, "%.3f", TR("Quanto a gordura balança (jiggle)"), U);
    igBeginDisabled(t->fat <= 0);
    f_prop(app, a, TR("Frequência"), &t->fat_freq, 0.02f, 0.1f, 20, "%.2f Hz", TR("Mais alta: firme; mais baixa: mole"), U);
    f_prop(app, a, TR("Amortecimento da gordura"), &t->fat_damping, 0.005f, 0, 2, "%.3f",
           TR("0: balança muito tempo; 1: para sem passar do ponto"), U);
    f_prop(app, a, TR("Caimento"), &t->fat_gravity, 0.01f, 0, 1, "%.2f",
           TR("Quanto ela cai para o lado da gravidade quando o corpo deita ou vira"), U);
    f_prop(app, a, TR("Deslocamento máximo"), &t->fat_max, 0.01f, 0, 2, "%.2f", TR("Fração do raio"), U);
    f_prop(app, a, TR("Centro da gordura"), &t->fat_center, 0.005f, -0.5f, 1.5f, "%.3f", NULL, U);
    f_prop(app, a, TR("Raio da gordura"), &t->fat_radius, 0.005f, 0.02f, 4, "%.3f", TR("Em comprimentos do osso"), U);
    f_prop(app, a, TR("Afastamento"), &t->fat_offset, 0.005f, -2, 2, "%.3f", TR("O centro empurrado para o lado (comprimentos do osso)"),
           U);
    igEndDisabled();
    ui_panel_end();
}

// The Bone tab only says what the bone simulates: the settings are in the Bone Simulation tab (ui_bonesim.c).
void ui_bone_physics_panels(App* app, Armature* a, int bone, bool edit) {
    (void)app, (void)edit;
    if (!a || bone < 0 || bone >= a->bone_count) return;
    const Bone* b = &a->bones[bone];
    int kind = bonesim_kind(b);
    bool tissue = b->tissue.muscle > 0 || b->tissue.fat > 0;
    if (kind == BSK_NONE && !tissue) return;
    igSeparatorText(TR("Simulação do osso"));
    ui_icon(ICON_BONE_SIM, g_theme.icon_data);
    igSameLine(0, 6 * app->ui_scale);
    if (tissue && kind != BSK_NONE) igTextDisabled("%s + %s", TR(bonesim_kind_name(kind)), TR("Músculo e gordura"));
    else igTextDisabled("%s", tissue ? TR("Músculo e gordura") : TR(bonesim_kind_name(kind)));
    igTextDisabled("%s", TR("Os ajustes ficam na aba Simulação do osso"));
}

// --- Physics tab: armature ------------------------------------------------------------------------------------------------

static bool arm_available(App* app, int object) { return app->scene.objects[object].type == OBJ_ARMATURE; }

static bool arm_enabled(App* app, int object) {
    const Armature* a = object_armature_c(&app->scene, &app->scene.objects[object]);
    if (!a) return false;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].dyn.enabled) return true;
    return false;
}

static void arm_toggle(App* app, int object) {
    Armature* a = object_armature(&app->scene, &app->scene.objects[object]);
    if (!a) return;
    if (arm_enabled(app, object)) {
        for (int b = 0; b < a->bone_count; b++) a->bones[b].dyn.enabled = false;
    } else {
        // the selected bones (Pose Mode), or the active one, with the soft preset
        int n = rigphys_apply_dyn_preset(a, DYN_PRESET_SOFT, true);
        if (!n && a->active >= 0) {
            Bone* b = &a->bones[a->active];
            bone_dynamics_preset(&b->dyn, DYN_PRESET_SOFT, b->length);
            b->dyn.enabled = true;
        }
        a->dyn.enabled = true;
        if (!arm_enabled(app, object)) app_set_status(app, "%s", TR("Selecione os ossos que vão balançar (Modo Pose)"));
    }
    undo_push(app, N_("Física dos ossos"));
}

static void arm_draw(App* app, int object) {
    Scene* s = &app->scene;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a) return;
    if (ui_panel_begin("rigphys_arm", TR("Física dos ossos"), true, &a->dyn.enabled)) ui_rigphys_arm_settings(app, object);
    ui_panel_end();
}

// The solver of an armature's bone dynamics (the Physics tab's panel and the Bone Simulation tab).
void ui_rigphys_arm_settings(App* app, int object) {
    Scene* s = &app->scene;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a) return;
    ArmDynamics* d = &a->dyn;
    const char* U = N_("Física dos ossos");
    RigPhysInfo info;
    rigphys_info(s, object, &info);
    igTextDisabled(TR("%d ossos dinâmicos, %d cadeias, %d cápsulas"), info.dyn_bones, info.chains, info.obstacles);
    if (info.collider_meshes) igTextDisabled(TR("%d malhas de colisão, %d triângulos"), info.collider_meshes, info.collider_tris);
    ui_prop_int(TR("Subpassos"), &d->substeps, 0.1f, 1, 64, "%d");
    igSetItemTooltip("%s", TR("Passos por quadro: mais = mais estável e preciso"));
    edited(app, a, U);
    ui_prop_int(TR("Iterações de colisão"), &d->iterations, 0.1f, 1, 16, "%d");
    edited(app, a, U);
    f_prop(app, a, TR("Gravidade"), &d->gravity, 0.01f, -10, 10, "%.2f", NULL, U);
    f_prop(app, a, TR("Vento"), &d->wind, 0.01f, 0, 10, "%.2f", TR("Fator dos campos de força da cena"), U);
    f_prop(app, a, TR("Escala de tempo"), &d->time_scale, 0.01f, 0.01f, 10, "%.2f", NULL, U);
    igSeparatorText(TR("Colisão"));
    c_prop(app, TR("Com o próprio corpo"), &d->collide_own,
           TR("As malhas que esta armature deforma; cada cadeia ignora os triângulos com peso dos ossos dela"), U);
    c_prop(app, TR("Com objetos de colisão"), &d->collide_others, TR("Os objetos com Colisão ligada (aba Física)"), U);
    f_prop(app, a, TR("Margem"), &d->margin, 0.001f, 0, 1, "%.3f m", NULL, U);
    f_prop(app, a, TR("Peso ignorado"), &d->exclude_weight, 0.005f, 0, 1, "%.3f",
           TR("Um vértice com pelo menos este peso de um osso da cadeia faz a cadeia ignorar os triângulos dele"), U);
    c_prop(app, TR("Mostrar cápsulas"), &d->show_capsules, TR("Desenha as cápsulas de colisão na viewport"), U);
    igSeparatorText(TR("Ossos selecionados"));
    ui_prop_label(TR("Predefinição"));
    igSetNextItemWidth(-1);
    if (igBeginCombo("##armdynpreset", TR("Aplicar..."), 0)) {
        for (int p = 0; p < DYN_PRESET_COUNT; p++)
            if (igSelectable_Bool(TR(bone_dynamics_preset_name(p)), false, 0, V2(0, 0))) {
                int n = rigphys_apply_dyn_preset(a, p, true);
                app_set_status(app, TR("Predefinição em %d ossos"), n);
                undo_push(app, U);
            }
        igEndCombo();
    }
    // the simulated bones
    if (igTreeNodeEx_Str(TR("Ossos dinâmicos"), 0)) {
        for (int b = 0; b < a->bone_count; b++) {
            if (!a->bones[b].dyn.enabled) continue;
            igPushID_Int(b);
            if (igSelectable_Bool(a->bones[b].name, b == a->active, 0, V2(0, 0))) {
                a->active = b;
                armature_select_all(a, 1, false);
                a->bones[b].select = true;
            }
            igPopID();
        }
        igTreePop();
    }
    igSeparatorText(TR("Cache"));
    cache_buttons(app, object, false);
}

// --- Physics tab and modifier: Muscles & Fat -------------------------------------------------------------------------------

static bool tis_available(App* app, int object) {
    const Object* o = &app->scene.objects[object];
    return o->type == OBJ_MESH && object_deform_armature(&app->scene, o) >= 0;
}
static bool tis_enabled(App* app, int object) { return mods_find(&app->scene, object, MOD_TISSUE) >= 0; }
static void tis_toggle(App* app, int object) {
    Scene* s = &app->scene;
    int mi = mods_find(s, object, MOD_TISSUE);
    if (mi >= 0) mods_remove(s, mi);
    else mods_add(s, object, MOD_TISSUE);
    undo_push(app, N_("Músculos e gordura"));
}

void ui_tissue_settings(App* app, int object, TissueSettings* t) {
    Scene* s = &app->scene;
    const char* U = N_("Músculos e gordura");
    int ai = object >= 0 && object < s->object_count ? object_deform_armature(s, &s->objects[object]) : -1;
    Armature* a = ai >= 0 ? object_armature(s, &s->objects[ai]) : NULL;
    if (!a) {
        igTextDisabled("%s", TR("Precisa de um modificador Armature antes"));
        return;
    }
    RigPhysInfo info;
    rigphys_info(s, object, &info);
    igTextDisabled(TR("%d regiões, %d influências"), info.regions, info.tissue_verts);
    if (!info.regions) igTextWrapped("%s", TR("Nenhum osso tem músculo ou gordura: escolha uma predefinição abaixo ou ajuste na aba Osso."));
    ui_prop_float(TR("Músculos"), &t->muscle, 0.01f, 0, 4, "%.2f");
    if (ui_prop_edited()) mods_touch(s), undo_push(app, U);
    ui_prop_float(TR("Gordura"), &t->fat, 0.01f, 0, 4, "%.2f");
    if (ui_prop_edited()) mods_touch(s), undo_push(app, U);
    ui_prop_float(TR("Deslizamento da pele"), &t->slide, 0.01f, 0, 4, "%.2f");
    if (ui_prop_edited()) mods_touch(s), undo_push(app, U);
    ui_prop_int(TR("Subpassos"), &t->substeps, 0.1f, 1, 64, "%d");
    if (ui_prop_edited()) mods_touch(s), undo_push(app, U);
    ui_prop_float(TR("Escala de tempo"), &t->time_scale, 0.01f, 0.01f, 10, "%.2f");
    if (ui_prop_edited()) mods_touch(s), undo_push(app, U);
    if (ui_prop_check(TR("Mostrar regiões"), &t->show_regions)) undo_push(app, U);
    igSeparatorText(TR("Predefinições nos ossos"));
    igTextDisabled("%s", TR("Nos ossos selecionados da armature (ou em todos os que deformam)"));
    float sc = app->ui_scale, w = (igGetContentRegionAvail().x - 8 * sc) / 3.0f;
    for (int p = 1; p < TISSUE_PRESET_COUNT; p++) {
        if ((p - 1) % 3) igSameLine(0, 4 * sc);
        if (ui_button(TR(bone_tissue_preset_name(p)), ICON_NONE, w)) {
            int n = rigphys_apply_tissue_preset(a, p, true);
            app_set_status(app, TR("%s em %d ossos"), TR(bone_tissue_preset_name(p)), n);
            mods_touch(s);
            undo_push(app, U);
        }
    }
    if (ui_button(TR("Limpar músculos e gordura"), ICON_TRASH, -1.0f)) {
        rigphys_apply_tissue_preset(a, TISSUE_PRESET_NONE, true);
        undo_push(app, U);
    }
    igSeparatorText(TR("Cache da gordura"));
    cache_buttons(app, object, true);
}

static void tis_draw(App* app, int object) {
    int mi = mods_find(&app->scene, object, MOD_TISSUE);
    if (mi < 0) return;
    if (ui_panel_begin("rigphys_tissue", TR("Músculos e gordura"), true, NULL)) ui_tissue_settings(app, object, &app->scene.mods.items[mi].tissue);
    ui_panel_end();
}

void ui_rigphys_register(void) {
    SimPanel arm = { "rigphys", N_("Física dos ossos"), ICON_BONE, 45, arm_available, arm_enabled, arm_toggle, arm_draw };
    SimPanel tis = { "tissue", N_("Músculos e gordura"), ICON_ARMATURE, 46, tis_available, tis_enabled, tis_toggle, tis_draw };
    app_sim_panel_register(&arm);
    app_sim_panel_register(&tis);
}

// --- Viewport overlay -------------------------------------------------------------------------------------------------------

static void draw_capsule(App* app, ImDrawList* dl, vec3 h, vec3 t, float r, ImU32 col) {
    View3D* v = &app->view;
    float hx, hy, tx, ty;
    if (!view3d_project(v, h, &hx, &hy) || !view3d_project(v, t, &tx, &ty)) return;
    // the radius on screen: a point r away across the view
    vec3 side = v3_cross(v3_sub(t, h), v3(0, 0, 1));
    if (v3_len(side) < 1e-6f) side = v3(1, 0, 0);
    side = v3_scale(v3_norm(side), r);
    float sx, sy, ex, ey;
    float rh = 4, rt = 4;
    if (view3d_project(v, v3_add(h, side), &sx, &sy)) rh = sqrtf((sx - hx) * (sx - hx) + (sy - hy) * (sy - hy));
    if (view3d_project(v, v3_add(t, side), &ex, &ey)) rt = sqrtf((ex - tx) * (ex - tx) + (ey - ty) * (ey - ty));
    float sc = app->ui_scale;
    ImDrawList_AddCircle(dl, V2(hx, hy), rh, col, 20, 1.2f * sc);
    ImDrawList_AddCircle(dl, V2(tx, ty), rt, col, 20, 1.2f * sc);
    float dx = tx - hx, dy = ty - hy, l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-3f) return;
    float nx = -dy / l, ny = dx / l;
    ImDrawList_AddLine(dl, V2(hx + nx * rh, hy + ny * rh), V2(tx + nx * rt, ty + ny * rt), col, 1.2f * sc);
    ImDrawList_AddLine(dl, V2(hx - nx * rh, hy - ny * rh), V2(tx - nx * rt, ty - ny * rt), col, 1.2f * sc);
}

void ui_rigphys_overlays(App* app, ImDrawList* dl) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible) continue;
        if (o->type == OBJ_ARMATURE) {
            const Armature* a = object_armature_c(s, o);
            if (!a || !a->dyn.show_capsules) continue;
            for (int b = 0; b < a->bone_count; b++) {
                vec3 h, t;
                float r;
                if (!rigphys_bone_capsule(s, i, b, &h, &t, &r)) continue;
                ImU32 col = a->bones[b].dyn.enabled ? COL32(255, 170, 60, 200) : COL32(120, 190, 255, 170);
                draw_capsule(app, dl, h, t, r, col);
            }
        } else if (o->type == OBJ_MESH) {
            int mi = mods_find(s, i, MOD_TISSUE);
            if (mi < 0 || !s->mods.items[mi].tissue.show_regions) continue;
            vec3 c[128];
            float r[128];
            int k[128];
            int n = rigphys_tissue_regions(s, i, c, r, k, 128);
            for (int j = 0; j < n; j++) {
                float x, y, ex, ey;
                if (!view3d_project(&app->view, c[j], &x, &y) || !view3d_project(&app->view, v3_add(c[j], v3(0, 0, r[j])), &ex, &ey)) continue;
                float rr = sqrtf((ex - x) * (ex - x) + (ey - y) * (ey - y));
                ImU32 col = k[j] ? COL32(255, 210, 120, 170) : COL32(255, 90, 90, 170);
                ImDrawList_AddCircle(dl, V2(x, y), rr, col, 24, 1.2f * app->ui_scale);
            }
        }
    }
}
