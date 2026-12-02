// The interface of the optional pose and motion tools (plan Part 15, rule 15.0): the switch in Preferences >
// Animation > Pose and motion and, with it on, the Character definition panel in an armature's Data tab (charmap.h:
// analyze the rig, the report, the roles found, save and load a .tlmap). With the switch off nothing here draws.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charmap.h"
#include "joint_limits.h"
#include "platform.h"
#include "pose_ref.h"
#include "retarget_job.h"
#include "rig_systems.h"
#include "skeleton_lib.h"
#include "ui.h"

// (ui.h declares ui_charmap_analyze with the struct tag: charmap.h gives the type its name)

void ui_posemotion_prefs(App* app) {
    Prefs* p = &app->prefs;
    if (ui_panel_begin("posemotion", TR("Pose e movimento"), true, NULL)) {
        if (ui_prop_check(TR("Ferramentas de personagem"), &p->pose_tools)) app_prefs_changed(app);
        igSetItemTooltip("%s", TR("Liga as ferramentas opcionais de pose: a definição de personagem (o que cada osso do rig é), a pose de "
                                  "referência e os limites das juntas, na aba Dados da armature."));
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Opcional. Desligado, nada destas ferramentas aparece nem roda, e a animação de sempre (keyframes, Graph "
                                "Editor, Dope Sheet, NLA, IK e FK do rig) fica exatamente como é. O que elas fazem vira pose e keyframes "
                                "comuns."));
        igPopTextWrapPos();
    }
    ui_panel_end();
}

static void charmap_report(const Armature* a, const CharMap* m) {
    int missing[32], total = charmap_main_total();
    int n = charmap_missing_main(m, missing, 32);
    igText(TR("Classe: %s"), TR(charmap_class_name(m->rig_class)));
    igText(TR("Encontrado por: %s"), TR(charmap_source_name(m->source)));
    int sys = rigsys_from_code(m->convention);
    if (sys != RIGSYS_NONE) {
        igText(TR("Sistema de rig: %s"), rigsys_name(sys));
        igSetItemTooltip("%s", TR(rigsys_origin(sys)));
        if (rigsys_is_control_rig(sys)) igTextDisabled("%s", TR("Posado pelos controles do próprio rig (FK, IK e chaves IK/FK)"));
    } else if (m->convention[0]) igText(TR("Convenção de nomes: %s"), m->convention);
    igText(TR("Papéis principais: %d de %d"), total - n, total);
    igText(TR("Papéis com osso: %d   |   cadeias: %d   |   confiança: %.0f%%"), charmap_mapped_count(m), m->chain_count,
           100.0f * charmap_confidence(m));
    if (n) {
        char list[512] = "", label[64];
        for (int i = 0; i < n && i < 32; i++) {
            charrole_label(missing[i], label, sizeof label);
            size_t len = strlen(list);
            snprintf(list + len, sizeof list - len, "%s%s", i ? ", " : "", label);
        }
        igPushTextWrapPos(0.0f);
        igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, TR("Faltam: %s"), list);
        igPopTextWrapPos();
    }
    (void)a;
}

static void charmap_role_list(const Armature* a, const CharMap* m) {
    if (!igTreeNode_Str(TR("Papéis e ossos"))) return;
    if (igBeginTable("##cmroles", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0.0f)) {
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            const CharRoleMap* rm = &m->roles[r];
            if (!rm->bone[0]) continue;
            char label[64];
            charrole_label(r, label, sizeof label);
            igTableNextRow(0, 0.0f);
            igTableNextColumn();
            igTextUnformatted(label, NULL);
            igTableNextColumn();
            bool gone = armature_find_bone(a, rm->bone) < 0;
            if (gone) igTextColored((ImVec4_c){ 1.0f, 0.4f, 0.4f, 1.0f }, "%s", rm->bone);
            else igTextUnformatted(rm->bone, NULL);
            if (rm->control[0]) igSetItemTooltip(TR("Controle: %s"), rm->control);
            igTableNextColumn();
            igTextDisabled("%.0f%%", 100.0f * rm->confidence);
        }
        igEndTable();
    }
    for (int i = 0; i < m->chain_count; i++) {
        const CharChain* c = &m->chains[i];
        igBulletText("%s (%s): %s ... %s", c->name, TR(charmap_chain_kind_name(c->kind)), c->first, c->last);
    }
    igTreePop();
}

// What the Analyze Rig button does: the armature gets the map the analyzer finds (the roles picked by hand stay), as
// one undo step. rep may be NULL.
bool ui_charmap_analyze(App* app, Armature* a, CharAnalysis* rep) {
    static CharMap found;
    CharAnalysis local;
    // a rig without a map whose bone names have a remembered map (the correspondence screen's "Remember") takes it
    char dir[1100];
    bool remembered = !a->charmap && ui_charmap_remember_dir(dir, sizeof dir) && charmap_remember_load(dir, a, &found);
    // ... or, when it is one of the known source skeletons (skeleton_lib.h), the ready map of that skeleton
    int known = !remembered && !a->charmap ? skellib_detect(a) : -1;
    if (known >= 0 && !skellib_map(known, a, &found)) known = -1;
    if (remembered || known >= 0) {
        memset(&local, 0, sizeof local);
        local.rig_class = found.rig_class, local.source = found.source;
        snprintf(local.convention, sizeof local.convention, "%s", found.convention);
        local.mapped = charmap_mapped_count(&found);
        local.main_total = charmap_main_total();
        local.main_mapped = local.main_total - charmap_missing_main(&found, NULL, 0);
        local.chains = found.chain_count;
        local.confidence = charmap_confidence(&found);
    } else {
        // what the skin uses, when the file flags every bone as deforming (an FBX exported with its controls)
        int obj = -1;
        for (int i = 0; i < app->scene.object_count && obj < 0; i++)
            if (object_armature(&app->scene, &app->scene.objects[i]) == a) obj = i;
        unsigned char* skin = obj >= 0 ? malloc((size_t)a->bone_count) : NULL;
        bool use_skin = skin && rtjob_skin_bones(&app->scene, obj, skin);
        bool ok = charmap_analyze_ex(a, a->charmap, use_skin ? skin : NULL, &found, &local);
        free(skin);
        if (!ok) return false;
    }
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return false;
    // the limits and the masses of the roles that keep their bone stay
    static CharMap before;
    before = *m;
    *m = found;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const CharRoleMap* old = &before.roles[r];
        CharRoleMap* now = &m->roles[r];
        if (!now->bone[0] || strcmp(now->bone, old->bone) != 0) continue;
        now->has_limit = old->has_limit;
        memcpy(now->lim_min, old->lim_min, sizeof now->lim_min);
        memcpy(now->lim_max, old->lim_max, sizeof now->lim_max);
        now->mass = old->mass;
        now->mass_center = old->mass_center;
    }
    m->mass_source = before.mass_source;
    charpose_update(a, m); // the rest pose and the canonical orientations of the roles found
    undo_push(app, N_("Analisar rig"));
    if (remembered)
        app_set_status(app, TR("Mapa lembrado aplicado: %s, %d de %d papéis principais"), TR(charmap_class_name(local.rig_class)), local.main_mapped,
                       local.main_total);
    else if (known >= 0)
        app_set_status(app, TR("Esqueleto reconhecido: %s; %d de %d papéis principais"), TR(skellib_name(known)), local.main_mapped, local.main_total);
    else
        app_set_status(app, TR("Rig analisado: %s, %d de %d papéis principais, %d cadeias"), TR(charmap_class_name(local.rig_class)), local.main_mapped,
                       local.main_total, local.chains);
    if (rep) *rep = local;
    return true;
}

// What the Put in T pose / A pose buttons do: every mapped bone goes to its orientation of the reference pose, the
// arms arm_down_deg below the horizontal, as one undo step. false when the rig has no map or no mapped bone.
bool ui_charmap_pose(App* app, Armature* a, float arm_down_deg) {
    if (!a->charmap) return false;
    int n = charpose_apply(a, a->charmap, arm_down_deg);
    if (!n) return false;
    app_evaluate(app);
    undo_push(app, arm_down_deg > 0.0f ? N_("Pôr em A-pose") : N_("Pôr em T-pose"));
    app_set_status(app, TR("%d ossos postos na pose de referência"), n);
    return true;
}

// What the Limit the Pose button does: every joint outside its range comes back inside, as one undo step. Returns
// how many joints changed.
int ui_charmap_clamp(App* app, Armature* a) {
    if (!a->charmap) return 0;
    int n = charlimit_clamp(a, a->charmap);
    if (n) {
        app_evaluate(app);
        undo_push(app, N_("Limitar a pose"));
    }
    app_set_status(app, TR("%d juntas trazidas para dentro do limite"), n);
    return n;
}

// What the Masses from the Mesh button does: the masses of the roles from the volume of the meshes the armature
// object deforms. false when no such mesh has volume.
bool ui_charmap_mesh_masses(App* app, int object, Armature* a) {
    if (!a->charmap) return false;
    Scene* s = &app->scene;
    double vol[CR_COUNT];
    memset(vol, 0, sizeof vol);
    int meshes = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0 || object_deform_armature(s, o) != object) continue;
        charmass_mesh_volumes(a, a->charmap, &s->meshes[o->mesh], vol);
        meshes++;
    }
    if (!meshes || !charmass_from_volumes(a->charmap, vol)) {
        app_set_status(app, "%s", TR("Nenhuma malha deformada por esta armature tem volume para medir"));
        return false;
    }
    undo_push(app, N_("Massas pela malha"));
    app_set_status(app, TR("Massas medidas pelo volume de %d malha(s)"), meshes);
    return true;
}

static void charmap_limits_and_masses(App* app, int object, Armature* a, CharMap* m, float bw) {
    igSeparatorText(TR("Limites das juntas e massas"));
    if (igButton(TR("Limites humanos"), V2(bw, 0))) {
        int n = charlimit_preset_human(m);
        undo_push(app, N_("Limites humanos"));
        app_set_status(app, TR("%d juntas com os limites humanos"), n);
    }
    igSetItemTooltip("%s", TR("Dá a cada papel a faixa de movimento de uma pessoa: joelho e cotovelo só dobram para um lado (0 a 150 graus), "
                              "ombro, quadril, coluna, pescoço, punho e tornozelo com as suas faixas. Dá para editar a faixa do osso ativo abaixo."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Limitar a pose"), V2(bw, 0))) ui_charmap_clamp(app, a);
    igSetItemTooltip("%s", TR("Traz para dentro do limite as juntas que passaram dele na pose atual. O resto da pose não muda."));
    int limited = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) limited += m->roles[r].has_limit;
    if (limited) igText(TR("Juntas com limite: %d   |   fora do limite agora: %d"), limited, charlimit_check(a, m, NULL, NULL, 0));
    // the range of the active bone's joint, in degrees
    int role = a->active >= 0 && a->active < a->bone_count ? charmap_role_of_bone(m, a->bones[a->active].name) : CR_NONE;
    if (role != CR_NONE && m->roles[role].has_limit) {
        CharRoleMap* rm = &m->roles[role];
        char label[64];
        charrole_label(role, label, sizeof label);
        igTextDisabled("%s", label);
        static const char* const names[3] = { N_("Flexão"), N_("Abdução"), N_("Torção") };
        float ang[3];
        bool measured = charlimit_angles(a, m, role, ang);
        for (int k = 0; k < 3; k++) {
            igPushID_Int(k);
            float lo = rm->lim_min[k] * 180.0f / TL_PI, hi = rm->lim_max[k] * 180.0f / TL_PI;
            char text[96];
            if (measured) snprintf(text, sizeof text, "%s (%.0f°)", TR(names[k]), ang[k] * 180.0f / TL_PI);
            else snprintf(text, sizeof text, "%s", TR(names[k]));
            ui_prop_label(text);
            float w = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
            igSetNextItemWidth(w);
            if (igDragFloat("##lo", &lo, 1.0f, -180.0f, hi, "%.0f°", 0)) rm->lim_min[k] = lo * TL_PI / 180.0f;
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Limite da junta"));
            igSameLine(0.0f, -1.0f);
            igSetNextItemWidth(w);
            if (igDragFloat("##hi", &hi, 1.0f, lo, 180.0f, "%.0f°", 0)) rm->lim_max[k] = hi * TL_PI / 180.0f;
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Limite da junta"));
            igPopID();
        }
    } else if (limited) igTextDisabled("%s", TR("Selecione um osso com papel para editar o limite da sua junta."));
    if (igButton(TR("Massas padrão"), V2(bw, 0))) {
        int n = charmass_preset_human(m);
        undo_push(app, N_("Massas padrão"));
        app_set_status(app, TR("%d partes do corpo com massa"), n);
    }
    igSetItemTooltip("%s", TR("A fração da massa do corpo de cada parte, pelas tabelas de medidas do corpo humano."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Massas pela malha"), V2(bw, 0))) ui_charmap_mesh_masses(app, object, a);
    igSetItemTooltip("%s", TR("Mede a massa de cada parte pelo volume da malha que os seus ossos deformam (densidade igual no corpo todo)."));
    vec3 com;
    float total = 0.0f;
    if (m->mass_source != CMS_NONE && charmap_center_of_mass(a, m, &com, &total)) {
        igText(TR("Centro de massa: %.3f  %.3f  %.3f m"), com.x, com.y, com.z);
        igTextDisabled("%s", m->mass_source == CMS_MESH ? TR("Massas medidas pela malha, no espaço da armature") : TR("Massas padrão, no espaço da armature"));
    }
    igSeparator();
}

// --- The report with Check Rig (plan item AM10) ----------------------------------------------------------------------------------

#define CHARCHECK_MAX 64
static CharCheckItem s_check[CHARCHECK_MAX];
static int s_check_count;

// The report of the armature's character definition, kept for the list. Returns how many items (0 without a map).
int ui_charmap_check(Armature* a, const CharCheckItem** items) {
    s_check_count = a && a->charmap ? charmap_check(a, a->charmap, s_check, CHARCHECK_MAX) : 0;
    if (s_check_count > CHARCHECK_MAX) s_check_count = CHARCHECK_MAX;
    if (items) *items = s_check;
    return s_check_count;
}

// A click on an item of the report: its bone becomes the active bone. false when the item has no bone.
bool ui_charmap_check_select(App* app, int object, int i) {
    if (i < 0 || i >= s_check_count || s_check[i].bone < 0) return false;
    app_pose_select_bone(app, object, s_check[i].bone);
    return true;
}

// The report's fix: the roles and chains that name bones the armature no longer has leave the map (one undo step).
int ui_charmap_check_fix(App* app, Armature* a) {
    if (!a || !a->charmap) return 0;
    int n = charmap_validate(a->charmap, a);
    if (n) {
        charmap_classify(a, a->charmap, NULL);
        undo_push(app, N_("Corrigir definição de personagem"));
    }
    app_set_status(app, TR("%d papéis ou cadeias sem osso tirados do mapa"), n);
    return n;
}

static int s_check_draws, s_check_open;
void ui_charmap_check_force_open(int frames) { s_check_open = frames; }
bool ui_charmap_check_wants_open(void) {
    if (s_check_open <= 0) return false;
    s_check_open--;
    return true;
}
int ui_charmap_check_draw_count(void) { return s_check_draws; }

// Drawn inside the Check Rig panel (ui_rigperf.c) when the pose tools are on.
void ui_charmap_check_section(App* app, int object) {
    if (!posemotion_enabled() || object < 0 || object >= app->scene.object_count) return;
    Armature* a = object_armature(&app->scene, &app->scene.objects[object]);
    if (!a) return;
    s_check_draws++;
    igSeparatorText(TR("Definição de personagem"));
    if (!a->charmap) {
        igTextDisabled("%s", TR("Este rig ainda não tem definição de personagem."));
        if (igSmallButton(TR("Analisar rig"))) ui_charmap_analyze(app, a, NULL);
        igSeparator();
        return;
    }
    CharMap* m = a->charmap;
    CharClassInfo ci;
    static CharMap probe; // the class is recomputed on a copy: drawing never changes the map
    probe = *m;
    charmap_classify(a, &probe, &ci);
    igPushTextWrapPos(0.0f);
    igText(TR("Classe: %s"), TR(charmap_class_name(ci.rig_class)));
    igTextDisabled("%s", TR(charmap_class_reason_name(ci.reason)));
    igTextDisabled("%s", TR(charmap_class_path(ci.rig_class)));
    int total = charmap_main_total();
    igText(TR("Papéis principais: %d de %d"), total - charmap_missing_main(m, NULL, 0), total);
    igPopTextWrapPos();
    int n = ui_charmap_check(a, NULL), fixable = 0;
    for (int i = 0; i < n; i++) fixable += s_check[i].fixable;
    if (n == 0) igTextColored((ImVec4_c){ 0.5f, 0.85f, 0.5f, 1.0f }, "%s", TR("Nada a corrigir na definição de personagem."));
    for (int i = 0; i < n; i++) {
        char text[320];
        charmap_check_text(a, m, &s_check[i], text, sizeof text);
        igPushID_Int(1000 + i);
        ImVec4_c col = s_check[i].error ? (ImVec4_c){ 1.0f, 0.4f, 0.4f, 1.0f } : (ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f };
        igPushStyleColor_Vec4(ImGuiCol_Text, col);
        bool clicked = igSelectable_Bool(text, false, 0, V2(0, 0));
        igPopStyleColor(1);
        if (s_check[i].bone >= 0) igSetItemTooltip("%s", TR("Clique para selecionar"));
        if (clicked) ui_charmap_check_select(app, object, i);
        igPopID();
    }
    if (fixable && igSmallButton(TR("Tirar do mapa os ossos que não existem"))) ui_charmap_check_fix(app, a);
    igSeparator();
}

static void charmap_panel_body(App* app, int object, Armature* a);

// The watched in-app test brings the panel into view: the Data tab scrolls to it for a few frames.
static int s_focus_frames;
void ui_charmap_focus_panel(void) { s_focus_frames = 4; }

void ui_charmap_armature_panel(App* app, int object, Armature* a) {
    if (!posemotion_enabled() || !a) return;
    if (s_focus_frames > 0) {
        igSetScrollHereY(0.0f);
        s_focus_frames--;
    }
    if (ui_panel_begin("charmap", TR("Definição de personagem"), true, NULL)) charmap_panel_body(app, object, a);
    ui_panel_end();
    ui_retarget_armature_panel(app, object, a); // plan item AM11
    ui_motion_check_armature_panel(app, object, a); // plan item AM8
}

static void charmap_panel_body(App* app, int object, Armature* a) {
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    if (igButton(TR("Analisar rig"), V2(a->charmap ? bw : -1.0f, 0))) ui_charmap_analyze(app, a, NULL);
    igSetItemTooltip("%s", TR("Descobre o que cada osso é (quadril, coluna, braço, perna...) pelos nomes, pela forma do esqueleto e "
                              "pela pose de descanso. Os papéis escolhidos à mão ficam."));
    if (!a->charmap) {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Este rig ainda não tem definição de personagem."));
        igPopTextWrapPos();
        if (igButton(TR("Carregar mapa (.tlmap)..."), V2(-1.0f, 0))) {
            char path[TL_PATH_MAX] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Mapa de personagem"), "tlmap", path, sizeof path)) {
                CharMap* m = armature_charmap_ensure(a);
                char err[256] = "";
                if (m && charmap_load_file(m, path, err, sizeof err)) {
                    int dropped = charmap_validate(m, a);
                    undo_push(app, N_("Carregar mapa de personagem"));
                    app_set_status(app, TR("Mapa carregado: %d papéis (%d sem osso neste rig)"), charmap_mapped_count(m), dropped);
                } else {
                    armature_charmap_remove(a);
                    app_set_status(app, "%s", err);
                }
            }
        }
        return;
    }
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Remover definição"), V2(bw, 0))) {
        armature_charmap_remove(a);
        undo_push(app, N_("Remover definição de personagem"));
        return;
    }
    CharMap* m = a->charmap;
    charmap_report(a, m);
    if (igButton(TR("Tela de correspondência..."), V2(-1.0f, 0))) ui_charmap_screen_open(app, object);
    igSetItemTooltip("%s", TR("Abre a tela com a silhueta do personagem: cada papel na cor da confiança, arrastar um osso para um papel, espelhar "
                              "um lado, salvar o mapa e lembrar o mapa para rigs com os mesmos nomes."));
    charmap_role_list(a, m);
    // the reference pose (AM2)
    igSeparatorText(TR("Pose de referência"));
    if (m->rest_pose == CRP_UNKNOWN) igTextDisabled("%s", TR("Pose de descanso: desconhecida (sem braços no mapa)"));
    else
        igText(TR("Pose de descanso: %s (braços %.0f° e %.0f° abaixo da horizontal)"), TR(charpose_name(m->rest_pose)), m->rest_arm_angle[0],
               m->rest_arm_angle[1]);
    if (igButton(TR("Pôr em T-pose"), V2(bw, 0))) ui_charmap_pose(app, a, 0.0f);
    igSetItemTooltip("%s", TR("Posa os ossos do mapa na pose de referência: braços retos na horizontal, pernas retas para baixo, o resto como no "
                              "descanso. Num rig de controle posa os controles FK. Os ossos sem papel ficam como estão."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Pôr em A-pose"), V2(bw, 0))) ui_charmap_pose(app, a, 45.0f);
    igSetItemTooltip("%s", TR("A mesma pose de referência com os braços 45 graus abaixo da horizontal."));
    charmap_limits_and_masses(app, object, a, m, bw);
    if (igButton(TR("Salvar mapa (.tlmap)..."), V2(bw, 0))) {
        char path[TL_PATH_MAX] = "";
        char err[256] = "";
        if (platform_file_dialog_ext(app->window, true, TR("Mapa de personagem"), "tlmap", path, sizeof path)) {
            if (charmap_save_file(m, path, err, sizeof err)) app_set_status(app, TR("Mapa de personagem salvo em %s"), path);
            else app_set_status(app, "%s", err);
        }
    }
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Carregar mapa (.tlmap)..."), V2(bw, 0))) {
        char path[TL_PATH_MAX] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Mapa de personagem"), "tlmap", path, sizeof path)) {
            CharMap loaded;
            char err[256] = "";
            if (charmap_load_file(&loaded, path, err, sizeof err)) {
                int dropped = charmap_validate(&loaded, a);
                *m = loaded;
                undo_push(app, N_("Carregar mapa de personagem"));
                app_set_status(app, TR("Mapa carregado: %d papéis (%d sem osso neste rig)"), charmap_mapped_count(m), dropped);
            } else app_set_status(app, "%s", err);
        }
    }
}
