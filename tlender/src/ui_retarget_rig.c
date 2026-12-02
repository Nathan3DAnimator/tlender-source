// The "Configurar rig" part of the Retarget window (20/11/2026; PC and Mobile): for a rig no auto-rig made (a studio's
// own), or to choose per limb how the motion goes in. The work is pose_rigout.c (PoseRigSetup, poserig_prepare); the
// setup lives in the job (RetargetJob.rig) and in the retarget profile (.tlrtp), so another character of the same rig
// takes it by itself.
//
//   Each limb (arm left / right, leg left / right): the mode (automatic: as "Usar o IK do rig" says; FK; IK), the FK
//   controls of its three joints (the map's controls), its IK control (the hand / the foot), its pole (the elbow / the
//   knee) and its IK/FK switch (a property and its FK and IK values); and the control that carries the body. An empty
//   field is "found by the rig" (shown greyed: what the rig's system, its IK constraints and its properties give);
//   "Preencher automático" writes what was found into the fields. A bone is picked in the list or by a click in the 3D
//   view (Pose Mode), as the roles. A limb with only an IK (no switch, its bones posed by the IK alone) always goes by it.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charmap.h"
#include "platform.h"
#include "pose_rigout.h"
#include "retarget_job.h"
#include "rig.h"
#include "rig_systems.h"
#include "ui.h"

enum { RRF_NONE = -1, RRF_FK0 = 0, RRF_FK1, RRF_FK2, RRF_IK, RRF_POLE, RRF_BODY, RRF_COUNT };

static struct {
    int limb, field;     // what a picked bone goes to (RRF_NONE: nothing)
    char filter[64];
    int seen_active;     // the target's active bone when the pick began (a new one is the pick in the 3D view)
} g_rr = { -1, RRF_NONE, "", -1 };

static const int LIMB_ROLES[POSERIG_LIMBS][3] = { { CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L },
                                                  { CR_UPPER_ARM_R, CR_FOREARM_R, CR_HAND_R },
                                                  { CR_THIGH_L, CR_SHIN_L, CR_FOOT_L },
                                                  { CR_THIGH_R, CR_SHIN_R, CR_FOOT_R } };

static Armature* target_armature(App* app) {
    RetargetJob* j = ui_retarget_job(app);
    Scene* s = &app->scene;
    return j->dst >= 0 && j->dst < s->object_count ? object_armature(s, &s->objects[j->dst]) : NULL;
}

static void changed(App* app) { ui_retarget_preview_refresh(app, false); }

// --- What the in-app test (and the buttons) call -----------------------------------------------------------------------
void ui_retarget_rig_set_mode(App* app, int limb, int mode) {
    if (limb < 0 || limb >= POSERIG_LIMBS || mode < 0 || mode >= PRL_COUNT) return;
    ui_retarget_job(app)->rig.limb[limb].mode = mode;
    changed(app);
}

// A bone (-1: back to automatic) onto a field of a limb (RRF_*; the body: limb ignored).
bool ui_retarget_rig_pick(App* app, int limb, int field, int bone) {
    RetargetJob* j = ui_retarget_job(app);
    Armature* a = target_armature(app);
    if (!a || field < RRF_FK0 || field >= RRF_COUNT || bone >= a->bone_count || (field != RRF_BODY && (limb < 0 || limb >= POSERIG_LIMBS))) return false;
    const char* name = bone >= 0 ? a->bones[bone].name : "";
    if (field <= RRF_FK2) {
        CharMap* m = armature_charmap_ensure(a);
        if (!m) return false;
        CharRoleMap* rm = &m->roles[LIMB_ROLES[limb][field]];
        snprintf(rm->control, sizeof rm->control, "%s", name);
        undo_push(app, N_("Controle FK do membro"));
    } else if (field == RRF_IK) snprintf(j->rig.limb[limb].ik, sizeof j->rig.limb[limb].ik, "%s", name);
    else if (field == RRF_POLE) snprintf(j->rig.limb[limb].pole, sizeof j->rig.limb[limb].pole, "%s", name);
    else snprintf(j->rig.body, sizeof j->rig.body, "%s", name);
    if (bone >= 0) app_set_status(app, TR("Configurar rig: %s"), name);
    g_rr.seen_active = a->active;
    changed(app);
    return true;
}

// The IK/FK switch of a limb: a property of the target (index into Scene.rig.props; -1: back to automatic).
bool ui_retarget_rig_set_switch(App* app, int limb, int prop, float fk, float ik) {
    RetargetJob* j = ui_retarget_job(app);
    Scene* s = &app->scene;
    if (limb < 0 || limb >= POSERIG_LIMBS || prop >= s->rig.prop_count) return false;
    PoseRigLimb* k = &j->rig.limb[limb];
    if (prop < 0) k->switch_bone[0] = k->switch_prop[0] = 0, k->switch_fk = 1.0f, k->switch_ik = 0.0f;
    else {
        snprintf(k->switch_bone, sizeof k->switch_bone, "%s", s->rig.props[prop].bone);
        snprintf(k->switch_prop, sizeof k->switch_prop, "%s", s->rig.props[prop].name);
        k->switch_fk = fk, k->switch_ik = ik;
    }
    changed(app);
    return true;
}

// "Preencher automático": what the rig gives, written into the fields (the modes stay). Returns the fields filled.
int ui_retarget_rig_autofill(App* app) {
    RetargetJob* j = ui_retarget_job(app);
    if (j->dst < 0) return 0;
    PoseRigSetup found;
    poserig_setup_detect(&app->scene, j->dst, &found, NULL);
    int n = 0;
    for (int l = 0; l < POSERIG_LIMBS; l++) {
        PoseRigLimb* k = &j->rig.limb[l];
        const PoseRigLimb* f = &found.limb[l];
        if (!k->ik[0] && f->ik[0]) snprintf(k->ik, sizeof k->ik, "%s", f->ik), n++;
        if (!k->pole[0] && f->pole[0]) snprintf(k->pole, sizeof k->pole, "%s", f->pole), n++;
        if (!k->switch_prop[0] && f->switch_prop[0]) {
            snprintf(k->switch_bone, sizeof k->switch_bone, "%s", f->switch_bone);
            snprintf(k->switch_prop, sizeof k->switch_prop, "%s", f->switch_prop);
            k->switch_fk = f->switch_fk, k->switch_ik = f->switch_ik;
            n++;
        }
    }
    if (!j->rig.body[0] && found.body[0]) snprintf(j->rig.body, sizeof j->rig.body, "%s", found.body), n++;
    app_set_status(app, TR("Configurar rig: %d campos preenchidos pelo que o rig tem"), n);
    changed(app);
    return n;
}

void ui_retarget_rig_reset(App* app) {
    RetargetJob* j = ui_retarget_job(app);
    poserig_setup_init(&j->rig);
    app_set_status(app, "%s", TR("Configurar rig: tudo automático"));
    changed(app);
}

// What a limb does with the window's options now: true IK (false FK); *why: the msgid of the reason.
bool ui_retarget_rig_limb_ik(App* app, int limb, const char** why) {
    RetargetJob* j = ui_retarget_job(app);
    Scene* s = &app->scene;
    bool has_fk[POSERIG_LIMBS];
    PoseRigSetup found;
    poserig_setup_detect(s, j->dst, &found, has_fk);
    int mode = j->rig.limb[limb].mode;
    float fk, ik;
    int sw = poserig_limb_switch(s, j->dst, &j->rig, limb, &fk, &ik);
    const char* w = "";
    bool on;
    if (!has_fk[limb]) on = true, w = N_("o membro só tem IK neste rig");
    else if (sw < 0) {
        on = mode == PRL_IK && j->rig.limb[limb].ik[0];
        w = on ? N_("pelo controle de IK escolhido") : N_("sem chave IK/FK: os ossos recebem a pose");
    } else if (mode == PRL_AUTO) on = !j->rig_to_fk, w = on ? N_("\"Usar o IK do rig\" ligado") : N_("\"Usar o IK do rig\" desligado");
    else on = mode == PRL_IK, w = N_("o modo escolhido");
    if (why) *why = w;
    return on;
}

// --- Drawing ---------------------------------------------------------------------------------------------------------------
static void start_pick(App* app, int limb, int field) {
    Armature* a = target_armature(app);
    g_rr.limb = limb, g_rr.field = field;
    g_rr.seen_active = a ? a->active : -1;
}

// A bone field: its name (or what the rig gives, greyed), a button to pick it, one to put it back to automatic.
static void bone_field(App* app, const char* label, int limb, int field, const char* value, const char* found, bool touch) {
    float h = touch ? igGetFrameHeight() * 1.2f : 0.0f;
    igPushID_Int(limb * 16 + field);
    ui_prop_label(label);
    bool picking = g_rr.limb == limb && g_rr.field == field;
    char shown[160];
    if (value && value[0]) snprintf(shown, sizeof shown, "%s", value);
    else snprintf(shown, sizeof shown, "(%s%s%s)", TR("automático"), found && found[0] ? ": " : "", found ? found : "");
    float bw = igCalcTextSize(TR("Escolher"), NULL, false, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x;
    float xw = igGetFrameHeight();
    float tw = igGetContentRegionAvail().x - bw - xw - 2.0f * igGetStyle()->ItemSpacing.x;
    if (picking) igPushStyleColor_U32(ImGuiCol_Button, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f));
    if (!(value && value[0])) igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
    if (igButton(shown, V2(fmaxf(40.0f, tw), h))) start_pick(app, limb, field);
    if (!(value && value[0])) igPopStyleColor(1);
    if (picking) igPopStyleColor(1);
    igSetItemTooltip("%s", TR("Clique e depois escolha o osso na lista abaixo ou na vista 3D."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Escolher"), V2(bw, h))) start_pick(app, limb, field);
    igSameLine(0.0f, -1.0f);
    if (igButton("x", V2(xw, h))) {
        ui_retarget_rig_pick(app, limb, field, -1);
        if (picking) g_rr.field = RRF_NONE;
    }
    igSetItemTooltip("%s", TR("Volta ao automático (o que o rig tem)."));
    igPopID();
}

static void switch_field(App* app, int limb, const PoseRigLimb* k, const PoseRigLimb* f) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    ui_prop_label(TR("Chave IK/FK"));
    char shown[300];
    if (k->switch_prop[0]) snprintf(shown, sizeof shown, "%s%s%s", k->switch_bone, k->switch_bone[0] ? " > " : "", k->switch_prop);
    else if (f->switch_prop[0]) snprintf(shown, sizeof shown, "(%s: %s%s%s)", TR("automático"), f->switch_bone, f->switch_bone[0] ? " > " : "", f->switch_prop);
    else snprintf(shown, sizeof shown, "(%s)", TR("nenhuma"));
    igSetNextItemWidth(-1.0f);
    igPushID_Int(100 + limb);
    if (igBeginCombo("##rrsw", shown, 0)) {
        if (igSelectable_Bool(TR("(automático)"), !k->switch_prop[0], 0, V2(0, 0))) ui_retarget_rig_set_switch(app, limb, -1, 1.0f, 0.0f);
        for (int i = 0; i < s->rig.prop_count; i++) {
            const CustomProp* p = &s->rig.props[i];
            if (p->object != j->dst || p->group[0]) continue;
            char row[300];
            snprintf(row, sizeof row, "%s%s%s  (%.2f)", p->bone, p->bone[0] ? " > " : "", p->name, (double)p->value);
            igPushID_Int(i);
            bool mine = k->switch_prop[0] && !strcmp(p->name, k->switch_prop) && !strcmp(p->bone, k->switch_bone);
            if (igSelectable_Bool(row, mine, 0, V2(0, 0))) {
                // the same property as found: its values; else FK 1 and IK 0 (Rigify's and Auto-Rig Pro's way)
                bool same = !strcmp(p->name, f->switch_prop) && !strcmp(p->bone, f->switch_bone);
                ui_retarget_rig_set_switch(app, limb, i, same ? f->switch_fk : 1.0f, same ? f->switch_ik : 0.0f);
            }
            igPopID();
        }
        igEndCombo();
    }
    igPopID();
    if (k->switch_prop[0]) {
        PoseRigLimb* w = &j->rig.limb[limb];
        bool c = false;
        igPushID_Int(200 + limb);
        c |= ui_prop_float(TR("Valor em FK"), &w->switch_fk, 0.01f, -1000.0f, 1000.0f, "%.2f");
        c |= ui_prop_float(TR("Valor em IK"), &w->switch_ik, 0.01f, -1000.0f, 1000.0f, "%.2f");
        igPopID();
        if (c) changed(app);
    }
}

static void limb_section(App* app, int limb, const PoseRigSetup* found, const bool* has_fk, bool touch) {
    RetargetJob* j = ui_retarget_job(app);
    Armature* a = target_armature(app);
    const CharMap* m = a ? a->charmap : NULL;
    PoseRigLimb* k = &j->rig.limb[limb];
    const PoseRigLimb* f = &found->limb[limb];
    const char* why = "";
    bool ik = ui_retarget_rig_limb_ik(app, limb, &why);
    char head[160];
    snprintf(head, sizeof head, "%s: %s###rrlimb%d", TR(poserig_limb_name(limb)), ik ? "IK" : "FK", limb);
    if (!igCollapsingHeader_TreeNodeFlags(head, ImGuiTreeNodeFlags_DefaultOpen)) return;
    igPushID_Int(limb);
    static const char* modes[PRL_COUNT];
    for (int i = 0; i < PRL_COUNT; i++) modes[i] = TR(poserig_limb_mode_name(i));
    if (ui_prop_combo(TR("Modo"), &k->mode, modes, PRL_COUNT)) changed(app);
    igSetItemTooltip("%s", TR("Automático: como \"Usar o IK do rig\" diz. FK: a chave do membro em FK e os controles FK recebem a pose. IK: a chave em IK, a mão ou o pé "
                              "no controle de IK e o cotovelo ou o joelho pelo polo."));
    ui_prop_label("");
    igTextDisabled("%s %s (%s)", TR("Vai por"), ik ? "IK" : "FK", TR(why));
    if (!has_fk[limb]) {
        ui_prop_label("");
        igTextColored((ImVec4_c){ 0.92f, 0.76f, 0.27f, 1.0f }, "%s", TR("Sem cadeia FK: vai sempre pelo IK."));
    }
    static const char* const fk_label[2][3] = { { N_("FK do braço"), N_("FK do antebraço"), N_("FK da mão") }, { N_("FK da coxa"), N_("FK da canela"), N_("FK do pé") } };
    for (int r = 0; r < 3; r++) {
        int role = LIMB_ROLES[limb][r];
        int bone = m ? charmap_bone(a, m, role) : -1;
        const char* ctrl = m ? m->roles[role].control : "";
        char found_fk[TL_BONE_NAME_LEN + 8] = "";
        int fc = m && bone >= 0 ? poserig_control(a, m, role) : -1;
        if (fc >= 0) snprintf(found_fk, sizeof found_fk, "%s", a->bones[fc].name);
        else if (bone < 0) snprintf(found_fk, sizeof found_fk, "%s", TR("sem papel"));
        bone_field(app, TR(fk_label[limb >= 2][r]), limb, RRF_FK0 + r, ctrl, found_fk, touch);
    }
    bone_field(app, limb < 2 ? TR("Controle de IK da mão") : TR("Controle de IK do pé"), limb, RRF_IK, k->ik, f->ik, touch);
    bone_field(app, limb < 2 ? TR("Polo do cotovelo") : TR("Polo do joelho"), limb, RRF_POLE, k->pole, f->pole, touch);
    switch_field(app, limb, k, f);
    igPopID();
}

// The bones of the target to pick from, with a search (the pick in the 3D view also goes to the field)
static void bone_list(App* app, bool touch) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    Armature* a = target_armature(app);
    if (!a || g_rr.field == RRF_NONE) return;
    if (a->active >= 0 && a->active != g_rr.seen_active) {
        ui_retarget_rig_pick(app, g_rr.limb, g_rr.field, a->active); // a bone clicked in the 3D view
        return;
    }
    static const char* const what[RRF_COUNT] = { N_("FK de cima"), N_("FK do meio"), N_("FK da ponta"), N_("controle de IK"), N_("polo"), N_("controle do corpo") };
    igSeparatorText(TR("Escolher o osso"));
    if (g_rr.field == RRF_BODY) igText("%s", TR(what[g_rr.field]));
    else igText("%s: %s", TR(poserig_limb_name(g_rr.limb)), TR(what[g_rr.field]));
    float w = igGetContentRegionAvail().x, bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
    if (igButton(TR("Escolher na vista 3D"), V2(bw, h))) {
        if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
        scene_select_only(s, j->dst);
        app_set_mode(app, MODE_POSE);
        g_rr.seen_active = a->active;
        app_set_status(app, "%s", TR("Clique no osso na vista 3D"));
    }
    igSetItemTooltip("%s", TR("Põe o personagem em Modo Pose: o osso em que você clicar na vista 3D vai para o campo escolhido."));
    igSameLine(0.0f, -1.0f);
    if (igButton(TR("Cancelar"), V2(bw, h))) {
        g_rr.field = RRF_NONE;
        return;
    }
    igSetNextItemWidth(-1.0f);
    igInputTextWithHint("##rrfilter", TR("Buscar osso"), g_rr.filter, sizeof g_rr.filter, 0, NULL, NULL);
    float list_h = touch ? 220.0f * ui_s() : 180.0f * ui_s();
    if (igBeginChild_Str("##rrbones", V2(0, list_h), ImGuiChildFlags_Borders, 0)) {
        for (int b = 0; b < a->bone_count; b++) {
            const char* name = a->bones[b].name;
            if (g_rr.filter[0]) {
                bool hit = false;
                size_t fl = strlen(g_rr.filter);
                for (const char* p = name; *p && !hit; p++) {
                    size_t k = 0;
                    while (k < fl && p[k] && ((p[k] | 32) == (g_rr.filter[k] | 32))) k++;
                    hit = k == fl;
                }
                if (!hit) continue;
            }
            igPushID_Int(b);
            if (igSelectable_Bool(name, false, 0, V2(0, touch ? igGetFrameHeight() : 0.0f))) {
                ui_retarget_rig_pick(app, g_rr.limb, g_rr.field, b);
                g_rr.field = RRF_NONE;
            }
            igPopID();
        }
    }
    igEndChild();
}

void ui_retarget_rig_draw(App* app, bool touch, float body_h) {
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    Armature* a = target_armature(app);
    if (igBeginChild_Str("##rrall", V2(0, body_h > 0.0f ? body_h : 0.0f), ImGuiChildFlags_None, 0)) {
        if (!a) {
            igTextDisabled("%s", TR("Escolha o personagem (o destino) na parte Corpo."));
            igEndChild();
            return;
        }
        int sys = rigsys_detect(a);
        igText("%s: %s", s->objects[j->dst].name, sys != RIGSYS_NONE && sys != RIGSYS_CONTROL ? rigsys_name(sys) : TR("rig próprio"));
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Como o movimento entra em cada membro: FK ou IK, os controles, o polo e a chave IK/FK. Vazio é o que o rig tem. Fica no perfil do rig."));
        igPopTextWrapPos();
        float w = igGetContentRegionAvail().x, bw = (w - igGetStyle()->ItemSpacing.x) * 0.5f, h = touch ? igGetFrameHeight() * 1.4f : 0.0f;
        if (igButton(TR("Preencher automático"), V2(bw, h))) ui_retarget_rig_autofill(app);
        igSetItemTooltip("%s", TR("Escreve nos campos o que o rig tem: as restrições IK e os alvos delas, os polos, as propriedades com ik/fk no nome, o controle do corpo."));
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Tudo automático"), V2(bw, h))) ui_retarget_rig_reset(app);
        bool use_ik = !j->rig_to_fk;
        if (ui_prop_check(TR("Usar o IK do rig"), &use_ik)) {
            j->rig_to_fk = !use_ik;
            changed(app);
        }
        igSetItemTooltip("%s", TR("O que os membros em Automático fazem: ligado, vão pelo IK do rig; desligado, passam para FK (os que só têm IK vão pelo IK)."));
        PoseRigSetup found;
        bool has_fk[POSERIG_LIMBS];
        poserig_setup_detect(s, j->dst, &found, has_fk);
        bool wide = !touch && w > 760.0f * ui_s();
        if (wide) {
            // two columns: the arms on the left, the legs on the right
            float half = (w - igGetStyle()->ItemSpacing.x) * 0.5f;
            for (int c = 0; c < 2; c++) {
                if (c) igSameLine(0.0f, -1.0f);
                igPushID_Int(c);
                if (igBeginChild_Str("##rrcol", V2(half, fmaxf(200.0f, igGetContentRegionAvail().y - (g_rr.field != RRF_NONE ? 290.0f * ui_s() : 70.0f * ui_s()))),
                                     ImGuiChildFlags_None, 0)) {
                    limb_section(app, 2 * c, &found, has_fk, touch);
                    limb_section(app, 2 * c + 1, &found, has_fk, touch);
                }
                igEndChild();
                igPopID();
            }
        } else
            for (int l = 0; l < POSERIG_LIMBS; l++) limb_section(app, l, &found, has_fk, touch);
        igSeparatorText(TR("Corpo"));
        bone_field(app, TR("Controle do quadril (raiz)"), 0, RRF_BODY, j->rig.body, found.body, touch);
        bone_list(app, touch);
    }
    igEndChild();
}
